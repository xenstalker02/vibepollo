#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "src/config.h"
#include "src/process.h"

namespace {
  namespace fs = std::filesystem;
  using json = nlohmann::json;
  constexpr const char *fixture_uuid = "11111111-2222-4333-8444-555555555555";

  // Calls the actual parser, never refresh/execute or the application startup.
  // All migration writes stay in a uniquely created temporary fixture directory.
  class AppParseIntegration: public testing::Test {
  protected:
    decltype(config::sunshine.prep_cmds) saved_prep = config::sunshine.prep_cmds;
    decltype(config::sunshine.state_cmds) saved_state = config::sunshine.state_cmds;
    bool saved_input_only = config::input.enable_input_only_mode;
    int saved_input_id = proc::input_only_app_id;
    int saved_terminate_id = proc::terminate_app_id;
    std::string saved_input_id_str = proc::input_only_app_id_str;
    std::string saved_terminate_id_str = proc::terminate_app_id_str;
#ifdef _WIN32
    VDISPLAY::DRIVER_STATUS saved_driver_status = proc::vDisplayDriverStatus;
#endif
    fs::path directory;
    fs::path file;

    void SetUp() override {
      static std::atomic<unsigned long> sequence {0};
      const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      for (int attempt = 0; attempt < 100; ++attempt) {
        auto candidate = fs::temp_directory_path() /
                         ("vibepollo-app-parser-" + std::to_string(stamp) + "-" + std::to_string(sequence++));
        if (fs::create_directory(candidate)) {
          directory = candidate;
          break;
        }
      }
      ASSERT_FALSE(directory.empty());
      file = directory / "apps.json";
      config::sunshine.prep_cmds.clear();
      config::sunshine.state_cmds.clear();
      config::input.enable_input_only_mode = false;
#ifdef _WIN32
      // This is only a process-local enum: no driver function is invoked.
      proc::vDisplayDriverStatus = VDISPLAY::DRIVER_STATUS::UNKNOWN;
#endif
    }

    void TearDown() override {
      config::sunshine.prep_cmds = saved_prep;
      config::sunshine.state_cmds = saved_state;
      config::input.enable_input_only_mode = saved_input_only;
      proc::input_only_app_id = saved_input_id;
      proc::input_only_app_id_str = saved_input_id_str;
      proc::terminate_app_id = saved_terminate_id;
      proc::terminate_app_id_str = saved_terminate_id_str;
#ifdef _WIN32
      proc::vDisplayDriverStatus = saved_driver_status;
#endif
      if (!directory.empty()) {
        std::error_code error;
        fs::remove_all(directory, error);
        EXPECT_FALSE(error) << error.message();
      }
    }

    json valid_tree() const {
      return {{"version", 2}, {"env", json::object()},
              {"apps", json::array({{{"uuid", fixture_uuid}, {"name", "Parser fixture"}, {"cmd", ""}}})}};
    }

    void write(const std::string &contents) {
      std::ofstream output(file, std::ios::binary | std::ios::trunc);
      ASSERT_TRUE(output.is_open());
      output << contents;
      output.close();
      ASSERT_FALSE(output.fail());
    }

    std::string read() const {
      std::ifstream input(file, std::ios::binary);
      return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    static bool contains_uuid(const std::vector<proc::ctx_t> &apps, const std::string &uuid) {
      return std::any_of(apps.begin(), apps.end(), [&](const auto &app) { return app.uuid == uuid; });
    }
  };

  TEST_F(AppParseIntegration, ValidVersionTwoLoadsWithoutRewriting) {
    const auto bytes = valid_tree().dump(2);
    write(bytes);
    bool loaded = false;
    auto result = proc::parse(file.string(), &loaded);
    ASSERT_TRUE(result);
    EXPECT_TRUE(loaded);
    const auto apps = result->get_apps();
    ASSERT_EQ(apps.size(), 2u);  // Fixture and synthetic Terminate entry.
    EXPECT_EQ(apps.front().uuid, fixture_uuid);
    EXPECT_EQ(apps.front().name, "Parser fixture");
    EXPECT_TRUE(apps.front().cmd.empty());
    EXPECT_TRUE(contains_uuid(apps, TERMINATE_APP_UUID));
    EXPECT_EQ(read(), bytes);
  }

  TEST_F(AppParseIntegration, MissingFileIsNotSuccessfulLoading) {
    bool loaded = true;
    auto result = proc::parse(file.string(), &loaded);
    ASSERT_TRUE(result);  // Synthetic entries do not constitute a successful load.
    EXPECT_FALSE(loaded);
    EXPECT_FALSE(contains_uuid(result->get_apps(), fixture_uuid));
    EXPECT_FALSE(fs::exists(file));
  }

  TEST_F(AppParseIntegration, MalformedJsonIsNotSuccessfulLoadingOrRewritten) {
    const std::string bytes = "{not valid json";
    write(bytes);
    bool loaded = true;
    auto result = proc::parse(file.string(), &loaded);
    ASSERT_TRUE(result);
    EXPECT_FALSE(loaded);
    EXPECT_FALSE(contains_uuid(result->get_apps(), fixture_uuid));
    EXPECT_EQ(read(), bytes);
  }

  TEST_F(AppParseIntegration, EmptyAppsArrayIsAValidConfiguration) {
    auto tree = valid_tree();
    tree["apps"] = json::array();
    write(tree.dump());
    bool loaded = false;
    auto result = proc::parse(file.string(), &loaded);
    ASSERT_TRUE(result);
    EXPECT_TRUE(loaded);
    const auto apps = result->get_apps();
    ASSERT_EQ(apps.size(), 1u);
    EXPECT_EQ(apps.front().uuid, TERMINATE_APP_UUID);
  }

  TEST_F(AppParseIntegration, MissingAppsArrayIsNotSuccessfulLoading) {
    write(json({{"version", 2}}).dump());
    bool loaded = true;
    auto result = proc::parse(file.string(), &loaded);
    ASSERT_TRUE(result);
    EXPECT_FALSE(loaded);
  }

  TEST_F(AppParseIntegration, LegacyValuesAreMigratedAndPersisted) {
    auto tree = valid_tree();
    tree["version"] = 1;
    tree["apps"][0]["auto-detach"] = "false";
    tree["apps"][0]["exit-timeout"] = "7";
    write(tree.dump());
    bool loaded = false;
    auto result = proc::parse(file.string(), &loaded);
    ASSERT_TRUE(result);
    EXPECT_TRUE(loaded);
    const auto apps = result->get_apps();
    ASSERT_FALSE(apps.empty());
    EXPECT_FALSE(apps.front().auto_detach);
    EXPECT_EQ(apps.front().exit_timeout, std::chrono::seconds(7));
    const auto persisted = json::parse(read());
    EXPECT_EQ(persisted["version"], 2);
    EXPECT_EQ(persisted["apps"][0]["auto-detach"], false);
    EXPECT_EQ(persisted["apps"][0]["exit-timeout"], 7);
    EXPECT_EQ(persisted["apps"][0]["uuid"], fixture_uuid);
  }

  TEST_F(AppParseIntegration, UnrecoverableFieldReturnsFallbackButNotSuccess) {
    auto tree = valid_tree();
    tree["apps"][0]["name"] = json::array({"wrong type"});
    write(tree.dump());
    bool loaded = true;
    auto result = proc::parse(file.string(), &loaded);
    ASSERT_TRUE(result);
    EXPECT_FALSE(loaded);
    const auto apps = result->get_apps();
    EXPECT_TRUE(contains_uuid(apps, FALLBACK_DESKTOP_UUID));
    EXPECT_FALSE(contains_uuid(apps, fixture_uuid));
  }

#ifdef _WIN32
  TEST_F(AppParseIntegration, MigrationWriteDeniedDoesNotReportSuccess) {
    auto tree = valid_tree();
    tree["version"] = 1;
    const auto bytes = tree.dump();
    write(bytes);
    // Allow parser reads while denying concurrent writes to this fixture only.
    // No ACL, global permissions, real config, or device handle is modified.
    struct ReadLock {
      HANDLE handle;
      ~ReadLock() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    } lock {CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    ASSERT_NE(lock.handle, INVALID_HANDLE_VALUE);
    bool loaded = true;
    auto result = proc::parse(file.string(), &loaded);
    ASSERT_TRUE(result);
    EXPECT_FALSE(loaded);
    EXPECT_TRUE(contains_uuid(result->get_apps(), fixture_uuid));
    EXPECT_EQ(read(), bytes);
  }
#endif
}  // namespace
