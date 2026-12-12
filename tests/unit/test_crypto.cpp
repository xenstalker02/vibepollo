/**
 * @file tests/unit/test_crypto.cpp
 * @brief Test src/crypto.*
 */

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <src/crypto.h>

#include "../tests_common.h"

namespace {
  crypto::aes_t make_control_iv(std::uint32_t seq) {
    crypto::aes_t iv(12, 0);
    std::memcpy(iv.data(), &seq, sizeof(seq));
    iv[10] = 'C';
    iv[11] = 'C';
    return iv;
  }
}  // namespace

TEST(GcmDecryptTests, RecoversOnGoodPacketAfterFourFailedTags) {
  const crypto::aes_t key(16, 0x42);
  crypto::cipher::gcm_t enc {key, false};
  crypto::cipher::gcm_t dec {key, false};

  for (std::uint32_t seq = 1; seq <= 4; ++seq) {
    auto iv = make_control_iv(seq);
    const std::string_view msg = "corrupted-control-packet";
    std::vector<std::uint8_t> tagged(crypto::cipher::tag_size + crypto::cipher::round_to_pkcs7_padded(msg.size()));

    const int written = enc.encrypt(msg, tagged.data(), &iv);
    ASSERT_EQ(written, static_cast<int>(msg.size()));

    // Flip a byte in the GCM authentication tag so verification fails.
    tagged[0] ^= 0xFF;

    std::vector<std::uint8_t> plaintext;
    const std::string_view tagged_view {
      reinterpret_cast<const char *>(tagged.data()),
      crypto::cipher::tag_size + static_cast<std::size_t>(written)
    };
    EXPECT_EQ(dec.decrypt(tagged_view, plaintext, &iv), -1);
  }

  auto good_iv = make_control_iv(5);
  const std::string_view good_msg = "valid-control-packet-after-errors";
  std::vector<std::uint8_t> good_tagged(crypto::cipher::tag_size + crypto::cipher::round_to_pkcs7_padded(good_msg.size()));

  const int good_written = enc.encrypt(good_msg, good_tagged.data(), &good_iv);
  ASSERT_EQ(good_written, static_cast<int>(good_msg.size()));

  std::vector<std::uint8_t> plaintext;
  const std::string_view good_view {
    reinterpret_cast<const char *>(good_tagged.data()),
    crypto::cipher::tag_size + static_cast<std::size_t>(good_written)
  };
  ASSERT_EQ(dec.decrypt(good_view, plaintext, &good_iv), 0);

  const std::string recovered(reinterpret_cast<const char *>(plaintext.data()), plaintext.size());
  EXPECT_EQ(recovered, good_msg);
}

TEST(GcmDecryptTests, RejectsShortInputBelowTagSize) {
  const crypto::aes_t key(16, 0x42);
  crypto::cipher::gcm_t enc {key, false};
  crypto::cipher::gcm_t dec {key, false};
  auto iv = make_control_iv(1);

  for (std::size_t len = 0; len < crypto::cipher::tag_size; ++len) {
    const std::string short_input(len, '\xAB');
    std::vector<std::uint8_t> plaintext;
    EXPECT_EQ(dec.decrypt(short_input, plaintext, &iv), -1) << "len=" << len;
  }

  // Subsequent valid packet must still decrypt cleanly.
  const std::string_view good_msg = "ok";
  std::vector<std::uint8_t> good_tagged(crypto::cipher::tag_size + crypto::cipher::round_to_pkcs7_padded(good_msg.size()));
  const int written = enc.encrypt(good_msg, good_tagged.data(), &iv);
  ASSERT_EQ(written, static_cast<int>(good_msg.size()));

  std::vector<std::uint8_t> plaintext;
  const std::string_view good_view {
    reinterpret_cast<const char *>(good_tagged.data()),
    crypto::cipher::tag_size + static_cast<std::size_t>(written)
  };
  ASSERT_EQ(dec.decrypt(good_view, plaintext, &iv), 0);
  EXPECT_EQ(std::string(reinterpret_cast<const char *>(plaintext.data()), plaintext.size()), good_msg);
}
