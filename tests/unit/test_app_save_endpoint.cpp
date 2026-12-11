#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <thread>
#include <openssl/x509v3.h>
#include <Simple-Web-Server/client_https.hpp>
#include <Simple-Web-Server/crypto.hpp>

#include "src/confighttp.h"
#include "src/crypto.h"
#include "src/httpcommon.h"
#include "src/http_auth.h"
#include "src/process.h"
#ifdef _WIN32
#include "src/platform/windows/playnite_sync.h"
#endif

namespace confighttp {
  void saveApp(resp_https_t response, req_https_t request);
  void purgeAutoSyncedApps(resp_https_t response, req_https_t request);
}

namespace {
  namespace fs = std::filesystem;
  using json = nlohmann::json;
  constexpr const char *uuid_a = "11111111-2222-4333-8444-555555555555";
  constexpr const char *uuid_b = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";

  // Real TLS transport + authenticate + saveApp + writer + parser. Only reload's
  // platform/runtime step is replaced: no driver, launch, installed config or
  // confighttp::start is used. The test certificate is trusted by this client only.
  class AppSaveEndpointIntegration: public testing::Test {
  protected:
    std::string old_apps = config::stream.file_apps;
    std::string old_username = config::sunshine.username;
    std::string old_password = config::sunshine.password;
    std::string old_salt = config::sunshine.salt;
    auto static constexpr fixture_password = "synthetic-endpoint-password";
    decltype(http::origin_web_ui_allowed) old_origin = http::origin_web_ui_allowed;
    decltype(config::sunshine.prep_cmds) old_prep = config::sunshine.prep_cmds;
    decltype(config::sunshine.state_cmds) old_state = config::sunshine.state_cmds;
    bool old_input = config::input.enable_input_only_mode;
    int old_input_id = proc::input_only_app_id, old_terminate_id = proc::terminate_app_id;
    std::string old_input_str = proc::input_only_app_id_str, old_terminate_str = proc::terminate_app_id_str;
#ifdef _WIN32
    auto static constexpr no_driver = VDISPLAY::DRIVER_STATUS::UNKNOWN;
    VDISPLAY::DRIVER_STATUS old_driver = proc::vDisplayDriverStatus;
#endif
    fs::path directory, file, certificate;
    std::unique_ptr<SimpleWeb::Server<SimpleWeb::HTTPS>> server;
    std::thread worker;
    unsigned short port = 0;
    std::atomic<int> reload_count {0};

    static void write_file(const fs::path &path, const std::string &bytes) {
      std::ofstream output(path, std::ios::binary | std::ios::trunc);
      if (!output) throw std::runtime_error("Could not open synthetic fixture");
      output << bytes;
      output.close();
      if (output.fail()) throw std::runtime_error("Could not write synthetic fixture");
    }
    std::string read() const {
      std::ifstream input(file, std::ios::binary);
      return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }
    json app(const char *uuid, const char *name) const {
      return {{"uuid", uuid}, {"name", name}, {"cmd", ""}};
    }
    json payload() const {
      auto value = app(uuid_a, "Edited fixture");
      value["index"] = 0;
      return value;
    }
    void SetUp() override {
      static std::atomic<unsigned long> sequence {0};
      const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      for (int i = 0; i < 100; ++i) {
        auto candidate = fs::temp_directory_path() / ("vibepollo-save-endpoint-" + std::to_string(stamp) + "-" + std::to_string(sequence++));
        if (fs::create_directory(candidate)) { directory = candidate; break; }
      }
      ASSERT_FALSE(directory.empty());
      file = directory / "apps.json";
      certificate = directory / "test-cert.pem";
      const auto key_file = directory / "test-key.pem";
      auto credentials = crypto::gen_creds("localhost", 2048);
      auto cert = crypto::x509(credentials.x509);
      auto key = crypto::pkey(credentials.pkey);
      ASSERT_TRUE(cert);
      ASSERT_TRUE(key);
      auto *san = X509V3_EXT_conf_nid(nullptr, nullptr, NID_subject_alt_name, const_cast<char *>("DNS:localhost,IP:127.0.0.1"));
      ASSERT_NE(san, nullptr);
      const int added = X509_add_ext(cert.get(), san, -1);
      X509_EXTENSION_free(san);
      ASSERT_EQ(added, 1);
      ASSERT_GT(X509_sign(cert.get(), key.get(), EVP_sha256()), 0);
      write_file(certificate, crypto::pem(cert));
      write_file(key_file, credentials.pkey);
      write_file(file, json({{"version", 2}, {"apps", json::array({app(uuid_a, "Original fixture")})}}).dump());

      config::stream.file_apps = file.string();
      config::sunshine.username = "synthetic-endpoint-user";
      config::sunshine.salt = "synthetic-endpoint-salt";
      config::sunshine.password = util::hex(crypto::hash(std::string(fixture_password) + config::sunshine.salt)).to_string();
      http::origin_web_ui_allowed = net::PC;
      config::sunshine.prep_cmds.clear();
      config::sunshine.state_cmds.clear();
      config::input.enable_input_only_mode = false;
#ifdef _WIN32
      proc::vDisplayDriverStatus = no_driver;
#endif
      confighttp::set_app_reload_for_tests([this](const std::string &path) {
        ++reload_count;
        bool loaded = false;
        auto parsed = proc::parse(path, &loaded);
        return parsed.has_value() && loaded;
      });
      server = std::make_unique<SimpleWeb::Server<SimpleWeb::HTTPS>>(certificate.string(), key_file.string());
      server->config.address = "127.0.0.1";
      server->config.port = 0;
      server->config.thread_pool_size = 1;
      server->config.timeout_request = 5;
      server->config.timeout_content = 5;
      server->resource["^/api/apps$"]["POST"] = confighttp::saveApp;
      server->resource["^/api/apps/purge_autosync$"]["POST"] = confighttp::purgeAutoSyncedApps;
      auto ready = std::make_shared<std::promise<unsigned short>>();
      auto future = ready->get_future();
      worker = std::thread([this, ready] {
        try { server->start([ready](unsigned short bound) { ready->set_value(bound); }); }
        catch (...) { try { ready->set_exception(std::current_exception()); } catch (...) {} }
      });
      ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready);
      port = future.get();
      ASSERT_NE(port, 0);
    }
    void TearDown() override {
      if (server) server->stop();
      if (worker.joinable()) worker.join();
      server.reset();
      confighttp::set_app_reload_for_tests({});
      config::stream.file_apps = old_apps;
      config::sunshine.username = old_username;
      config::sunshine.password = old_password;
      config::sunshine.salt = old_salt;
      http::origin_web_ui_allowed = old_origin;
      config::sunshine.prep_cmds = old_prep;
      config::sunshine.state_cmds = old_state;
      config::input.enable_input_only_mode = old_input;
      proc::input_only_app_id = old_input_id;
      proc::terminate_app_id = old_terminate_id;
      proc::input_only_app_id_str = old_input_str;
      proc::terminate_app_id_str = old_terminate_str;
#ifdef _WIN32
      proc::vDisplayDriverStatus = old_driver;
#endif
      if (!directory.empty()) {
        std::error_code error;
        fs::remove_all(directory, error);
        EXPECT_FALSE(error) << error.message();
      }
    }
    struct Reply { std::string status; json body; };
    Reply post(const std::string &body, int authentication = 1, const std::string &path = "/api/apps") {
      SimpleWeb::Client<SimpleWeb::HTTPS> client("127.0.0.1:" + std::to_string(port), true, "", "", certificate.string());
      client.config.timeout = 5;
      client.config.timeout_connect = 5;
      SimpleWeb::CaseInsensitiveMultimap headers {{"Content-Type", "application/json"}};
      if (authentication != 0) {
        auto password = authentication == 1 ? fixture_password : "wrong-synthetic-password";
        headers.emplace("Authorization", "Basic " + SimpleWeb::Crypto::Base64::encode("synthetic-endpoint-user:" + std::string(password)));
      }
      auto response = client.request("POST", path, body, headers);
      return {response->status_code, json::parse(response->content.string())};
    }
  };

  TEST_F(AppSaveEndpointIntegration, MissingAuthenticationDoesNotWrite) {
    const auto before = read();
    auto reply = post(payload().dump(), 0);
    EXPECT_EQ(reply.status.substr(0, 3), "401");
    EXPECT_EQ(read(), before);
    EXPECT_EQ(reload_count.load(), 0);
  }
  TEST_F(AppSaveEndpointIntegration, InvalidAuthenticationDoesNotWrite) {
    const auto before = read();
    auto reply = post(payload().dump(), -1);
    EXPECT_EQ(reply.status.substr(0, 3), "401");
    EXPECT_EQ(read(), before);
    EXPECT_EQ(reload_count.load(), 0);
  }
  TEST_F(AppSaveEndpointIntegration, AuthenticatedSaveWritesAndReallyParses) {
    auto reply = post(payload().dump());
    EXPECT_EQ(reply.status.substr(0, 3), "200");
    EXPECT_EQ(reply.body["status"], true);
    EXPECT_EQ(reload_count.load(), 1);
    const auto tree = json::parse(read());
    ASSERT_EQ(tree["apps"].size(), 1u);
    EXPECT_EQ(tree["apps"][0]["uuid"], uuid_a);
    EXPECT_EQ(tree["apps"][0]["name"], "Edited fixture");
  }
  TEST_F(AppSaveEndpointIntegration, MalformedPayloadDoesNotWrite) {
    const auto before = read();
    auto reply = post("{invalid");
    EXPECT_EQ(reply.status.substr(0, 3), "400");
    EXPECT_EQ(read(), before);
    EXPECT_EQ(reload_count.load(), 0);
  }
  TEST_F(AppSaveEndpointIntegration, ParserFailureReturnsServerError) {
    auto value = payload();
    value["name"] = json::array({"invalid type"});
    auto reply = post(value.dump());
    EXPECT_EQ(reply.status.substr(0, 3), "500");
    EXPECT_EQ(reply.body["status"], false);
    EXPECT_EQ(reload_count.load(), 1);
    EXPECT_EQ(reply.body["error"], app_save::error_message(app_save::result::refresh_failed));
  }
#ifdef _WIN32
  TEST_F(AppSaveEndpointIntegration, DeniedWriteReturnsServerErrorWithoutReload) {
    const auto before = read();
    struct ReadLock {
      HANDLE handle;
      ~ReadLock() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    } lock {CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    ASSERT_NE(lock.handle, INVALID_HANDLE_VALUE);
    auto reply = post(payload().dump());
    EXPECT_EQ(reply.status.substr(0, 3), "500");
    EXPECT_EQ(reply.body["status"], false);
    EXPECT_EQ(reply.body["error"], app_save::error_message(app_save::result::write_failed));
    EXPECT_EQ(reload_count.load(), 0);
    EXPECT_EQ(read(), before);
  }
#endif
  TEST_F(AppSaveEndpointIntegration, UuidWinsOverStaleIndexWithoutOverwritingOtherApp) {
    const auto other = app(uuid_b, "Other fixture");
    write_file(file, json({{"version", 2}, {"apps", json::array({app(uuid_a, "Original fixture"), other})}}).dump());
    auto value = payload();
    value["index"] = 1;
    auto reply = post(value.dump());
    EXPECT_EQ(reply.status.substr(0, 3), "200");
    const auto apps = json::parse(read())["apps"];
    ASSERT_EQ(apps.size(), 2u);
    int target_count = 0, other_count = 0;
    for (const auto &entry : apps) {
      if (entry["uuid"] == uuid_a) { ++target_count; EXPECT_EQ(entry["name"], "Edited fixture"); }
      if (entry["uuid"] == uuid_b) { ++other_count; EXPECT_EQ(entry, other); }
    }
    EXPECT_EQ(target_count, 1);
    EXPECT_EQ(other_count, 1);
  }
  TEST_F(AppSaveEndpointIntegration, OmittedUuidEditPreservesIdentityWithoutDuplicate) {
    auto value = payload();
    value.erase("uuid");
    auto reply = post(value.dump());
    EXPECT_EQ(reply.status.substr(0, 3), "200");
    const auto apps = json::parse(read())["apps"];
    ASSERT_EQ(apps.size(), 1u);
    EXPECT_EQ(apps[0]["uuid"], uuid_a);
    EXPECT_EQ(apps[0]["name"], "Edited fixture");
  }
  TEST_F(AppSaveEndpointIntegration, NewApplicationIsInsertedWithoutReplacingExistingApp) {
    const auto original = json::parse(read())["apps"][0];
    auto value = app(uuid_b, "New fixture");
    value["index"] = -1;
    auto reply = post(value.dump());
    EXPECT_EQ(reply.status.substr(0, 3), "200");
    EXPECT_EQ(reply.body["status"], true);
    EXPECT_EQ(reload_count.load(), 1);
    const auto apps = json::parse(read())["apps"];
    ASSERT_EQ(apps.size(), 2u);
    int old_count = 0, new_count = 0;
    for (const auto &entry : apps) {
      if (entry["uuid"] == uuid_a) { ++old_count; EXPECT_EQ(entry, original); }
      if (entry["uuid"] == uuid_b) { ++new_count; EXPECT_EQ(entry["name"], "New fixture"); }
    }
    EXPECT_EQ(old_count, 1);
    EXPECT_EQ(new_count, 1);
  }

  TEST_F(AppSaveEndpointIntegration, UnknownUuidEditIsRejectedWithoutWriting) {
    const auto before = read();
    auto value = payload();
    value["uuid"] = uuid_b;
    auto reply = post(value.dump());
    EXPECT_EQ(reply.status.substr(0, 3), "400");
    EXPECT_EQ(read(), before);
    EXPECT_EQ(reload_count.load(), 0);
  }

  TEST_F(AppSaveEndpointIntegration, OutOfRangeLegacyIndexIsRejectedWithoutWriting) {
    const auto before = read();
    auto value = payload();
    value.erase("uuid");
    value["index"] = 50;
    auto reply = post(value.dump());
    EXPECT_EQ(reply.status.substr(0, 3), "400");
    EXPECT_EQ(read(), before);
    EXPECT_EQ(reload_count.load(), 0);
  }

#ifdef _WIN32
  TEST_F(AppSaveEndpointIntegration, PlayniteIdentityTransformationReplacesOnlyTarget) {
    const std::string playnite_id = "abcdefab-1234-4567-8abc-123456789abc";
    const auto canonical = platf::playnite::sync::canonical_playnite_app_uuid(playnite_id);
    ASSERT_NE(canonical, uuid_a);
    const auto other = app(uuid_b, "Other fixture");
    write_file(file, json({{"version", 2}, {"apps", json::array({app(uuid_a, "Original fixture"), other})}}).dump());
    auto value = payload();
    value["playnite-id"] = playnite_id;
    // Non-empty explicit cover prevents the production helper from using Playnite IPC.
    value["image-path"] = (directory / "synthetic-cover.png").string();
    auto reply = post(value.dump());
    EXPECT_EQ(reply.status.substr(0, 3), "200");
    EXPECT_EQ(reply.body["status"], true);
    EXPECT_EQ(reload_count.load(), 1);
    const auto apps = json::parse(read())["apps"];
    ASSERT_EQ(apps.size(), 2u);
    int transformed_count = 0, other_count = 0;
    for (const auto &entry : apps) {
      EXPECT_NE(entry["uuid"], uuid_a);
      if (entry["uuid"] == canonical) { ++transformed_count; EXPECT_EQ(entry["name"], "Edited fixture"); }
      if (entry["uuid"] == uuid_b) { ++other_count; EXPECT_EQ(entry, other); }
    }
    EXPECT_EQ(transformed_count, 1);
    EXPECT_EQ(other_count, 1);
  }

  TEST_F(AppSaveEndpointIntegration, PlayniteIdentityCollisionIsRejectedWithoutWriting) {
    const std::string playnite_id = "abcdefab-1234-4567-8abc-123456789abc";
    const auto canonical = platf::playnite::sync::canonical_playnite_app_uuid(playnite_id);
    ASSERT_NE(canonical, uuid_a);
    write_file(file, json({{"version", 2}, {"apps", json::array({app(uuid_a, "Original fixture"), app(canonical.c_str(), "Existing identity")})}}).dump());
    const auto before = read();
    auto value = payload();
    value["playnite-id"] = playnite_id;
    // Bypass cover discovery even though collision rejection happens afterwards.
    value["image-path"] = (directory / "synthetic-cover.png").string();
    auto reply = post(value.dump());
    EXPECT_EQ(reply.status.substr(0, 3), "400");
    EXPECT_EQ(read(), before);
    EXPECT_EQ(reload_count.load(), 0);
  }
#endif
  TEST_F(AppSaveEndpointIntegration, PurgeWithoutAuthenticationDoesNotWrite) {
    const auto before = read();
    auto reply = post("{}", 0, "/api/apps/purge_autosync");
    EXPECT_EQ(reply.status.substr(0, 3), "401");
    EXPECT_EQ(read(), before);
    EXPECT_EQ(reload_count.load(), 0);
  }

  TEST_F(AppSaveEndpointIntegration, AuthenticatedPurgeRemovesOnlyAutoManagedAppsAndParses) {
    const auto original = app(uuid_a, "Original fixture");
    auto automatic = app(uuid_b, "Automatic fixture");
    automatic["playnite-managed"] = "auto";
    write_file(file, json({{"version", 2}, {"apps", json::array({original, automatic})}}).dump());
    auto reply = post("{}", 1, "/api/apps/purge_autosync");
    EXPECT_EQ(reply.status.substr(0, 3), "200");
    EXPECT_EQ(reply.body["status"], true);
    EXPECT_EQ(reload_count.load(), 1);
    const auto apps = json::parse(read())["apps"];
    ASSERT_EQ(apps.size(), 1u);
    EXPECT_EQ(apps[0], original);
  }

  TEST_F(AppSaveEndpointIntegration, PurgeParserFailureReturnsServerError) {
    auto invalid = app(uuid_a, "Invalid fixture");
    invalid["name"] = json::array({"wrong type"});
    write_file(file, json({{"version", 2}, {"apps", json::array({invalid})}}).dump());
    auto reply = post("{}", 1, "/api/apps/purge_autosync");
    EXPECT_EQ(reply.status.substr(0, 3), "500");
    EXPECT_EQ(reply.body["status"], false);
    EXPECT_EQ(reply.body["error"], app_save::error_message(app_save::result::refresh_failed));
    EXPECT_EQ(reload_count.load(), 1);
  }

#ifdef _WIN32
  TEST_F(AppSaveEndpointIntegration, PurgeDeniedWriteReturnsServerErrorWithoutReload) {
    auto automatic = app(uuid_a, "Automatic fixture");
    automatic["playnite-managed"] = "auto";
    write_file(file, json({{"version", 2}, {"apps", json::array({automatic})}}).dump());
    const auto before = read();
    struct ReadLock {
      HANDLE handle;
      ~ReadLock() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    } lock {CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    ASSERT_NE(lock.handle, INVALID_HANDLE_VALUE);
    auto reply = post("{}", 1, "/api/apps/purge_autosync");
    EXPECT_EQ(reply.status.substr(0, 3), "500");
    EXPECT_EQ(reply.body["status"], false);
    EXPECT_EQ(reply.body["error"], app_save::error_message(app_save::result::write_failed));
    EXPECT_EQ(read(), before);
    EXPECT_EQ(reload_count.load(), 0);
  }
#endif
  // Run this suite in an isolated process: the global manager must start empty.
  // Both state paths are redirected before its first operation, so the one-time
  // migration sees identical synthetic paths and cannot touch installed state.
  class AppSaveCookieIntegration: public AppSaveEndpointIntegration {
  protected:
    std::string old_nv_state = config::nvhttp.file_state;
    std::string old_vibe_state = config::nvhttp.vibeshine_file_state;
    std::string token;
    bool state_redirected = false;

    void SetUp() override {
      AppSaveEndpointIntegration::SetUp();
      if (HasFatalFailure()) return;
      const auto state = (directory / "synthetic-session-state.json").string();
      config::nvhttp.file_state = state;
      config::nvhttp.vibeshine_file_state = state;
      state_redirected = true;
      ASSERT_EQ(confighttp::session_token_manager.session_count(), 0u);
      token = confighttp::session_token_manager.generate_session_token(
        "synthetic-endpoint-user", std::chrono::seconds(600), "Synthetic fixture", "127.0.0.1");
      ASSERT_FALSE(token.empty());
      ASSERT_TRUE(fs::exists(state));
    }

    void TearDown() override {
      if (server) server->stop();
      if (worker.joinable()) worker.join();
      if (state_redirected) {
        if (!token.empty()) confighttp::session_token_manager.revoke_session_token(token);
        EXPECT_EQ(confighttp::session_token_manager.session_count(), 0u);
        config::nvhttp.file_state = old_nv_state;
        config::nvhttp.vibeshine_file_state = old_vibe_state;
      }
      AppSaveEndpointIntegration::TearDown();
    }

    Reply cookie_post(const std::string &body, const std::string &origin,
                      const std::string &cookie_token) {
      SimpleWeb::Client<SimpleWeb::HTTPS> client("127.0.0.1:" + std::to_string(port), true, "", "", certificate.string());
      client.config.timeout = 5;
      client.config.timeout_connect = 5;
      SimpleWeb::CaseInsensitiveMultimap headers {
        {"Content-Type", "application/json"},
        {"Cookie", "__Host-vibepollo_session=" + cookie_token}
      };
      if (!origin.empty()) headers.emplace("Origin", origin);
      auto response = client.request("POST", "/api/apps", body, headers);
      return {response->status_code, json::parse(response->content.string())};
    }
    std::string same_origin() const { return "https://127.0.0.1:" + std::to_string(port); }
  };

  // Catches losing persisted sessions, bypassing cookie auth, or failing to save
  // a valid cookie-authenticated edit after a process-style token-store reload.
  TEST_F(AppSaveCookieIntegration, PersistedCookieCanSaveAfterStoreReload) {
    confighttp::session_token_manager.load_session_tokens();
    ASSERT_EQ(confighttp::session_token_manager.session_count(), 1u);
    auto reply = cookie_post(payload().dump(), same_origin(), token);
    EXPECT_EQ(reply.status.substr(0, 3), "200");
    EXPECT_EQ(reply.body["status"], true);
    EXPECT_EQ(json::parse(read())["apps"][0]["name"], "Edited fixture");
    EXPECT_EQ(reload_count.load(), 1);
  }

  TEST_F(AppSaveCookieIntegration, CrossOriginAndMissingOriginCannotWriteWithValidCookie) {
    const auto before = read();
    for (const auto &origin : {std::string("https://untrusted.example"), std::string()}) {
      auto reply = cookie_post(payload().dump(), origin, token);
      EXPECT_EQ(reply.status.substr(0, 3), "403");
      EXPECT_EQ(read(), before);
      EXPECT_EQ(reload_count.load(), 0);
    }
  }

  TEST_F(AppSaveCookieIntegration, InvalidAndRevokedCookiesCannotWrite) {
    const auto before = read();
    auto invalid = cookie_post(payload().dump(), same_origin(), "synthetic-invalid-token");
    EXPECT_EQ(invalid.status.substr(0, 3), "401");
    confighttp::session_token_manager.revoke_session_token(token);
    confighttp::session_token_manager.load_session_tokens();
    auto revoked = cookie_post(payload().dump(), same_origin(), token);
    EXPECT_EQ(revoked.status.substr(0, 3), "401");
    EXPECT_EQ(read(), before);
    EXPECT_EQ(reload_count.load(), 0);
  }

#ifdef _WIN32
  TEST_F(AppSaveCookieIntegration, FailedApplicationWritePreservesPersistedSession) {
    const auto before = read();
    {
      struct ReadLock {
        HANDLE handle;
        ~ReadLock() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
      } lock {CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
      ASSERT_NE(lock.handle, INVALID_HANDLE_VALUE);
      auto failed = cookie_post(payload().dump(), same_origin(), token);
      EXPECT_EQ(failed.status.substr(0, 3), "500");
      EXPECT_EQ(failed.body["status"], false);
      EXPECT_EQ(read(), before);
      EXPECT_EQ(reload_count.load(), 0);
    }
    confighttp::session_token_manager.load_session_tokens();
    auto retry = cookie_post(payload().dump(), same_origin(), token);
    EXPECT_EQ(retry.status.substr(0, 3), "200");
    EXPECT_EQ(json::parse(read())["apps"][0]["name"], "Edited fixture");
    EXPECT_EQ(reload_count.load(), 1);
  }
#endif
}  // namespace
