/**
 * @file tests/unit/test_stream.cpp
 * @brief Test src/stream.*
 */

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace stream {
  std::vector<uint8_t> concat_and_insert(uint64_t insert_size, uint64_t slice_size, const std::string_view &data1, const std::string_view &data2);
  bool control_auth_failure_should_stop(std::uint32_t &consecutive_failures);
  void control_auth_success(std::uint32_t &consecutive_failures);
}

#include "../tests_common.h"

TEST(ConcatAndInsertTests, ConcatNoInsertionTest) {
  char b1[] = {'a', 'b'};
  char b2[] = {'c', 'd', 'e'};
  auto res = stream::concat_and_insert(0, 2, std::string_view {b1, sizeof(b1)}, std::string_view {b2, sizeof(b2)});
  auto expected = std::vector<uint8_t> {'a', 'b', 'c', 'd', 'e'};
  ASSERT_EQ(res, expected);
}

TEST(ConcatAndInsertTests, ConcatLargeStrideTest) {
  char b1[] = {'a', 'b'};
  char b2[] = {'c', 'd', 'e'};
  auto res = stream::concat_and_insert(1, sizeof(b1) + sizeof(b2) + 1, std::string_view {b1, sizeof(b1)}, std::string_view {b2, sizeof(b2)});
  auto expected = std::vector<uint8_t> {0, 'a', 'b', 'c', 'd', 'e'};
  ASSERT_EQ(res, expected);
}

TEST(ConcatAndInsertTests, ConcatSmallStrideTest) {
  char b1[] = {'a', 'b'};
  char b2[] = {'c', 'd', 'e'};
  auto res = stream::concat_and_insert(1, 1, std::string_view {b1, sizeof(b1)}, std::string_view {b2, sizeof(b2)});
  auto expected = std::vector<uint8_t> {0, 'a', 0, 'b', 0, 'c', 0, 'd', 0, 'e'};
  ASSERT_EQ(res, expected);
}

TEST(ControlAuthFailureTests, SingleBadPacketDoesNotStopSession) {
  std::uint32_t failures = 0;
  ASSERT_FALSE(stream::control_auth_failure_should_stop(failures));
  ASSERT_EQ(failures, 1u);
}

TEST(ControlAuthFailureTests, GoodPacketResetsTheCount) {
  std::uint32_t failures = 0;
  for (int i = 0; i < 4; ++i) {
    ASSERT_FALSE(stream::control_auth_failure_should_stop(failures));
  }
  stream::control_auth_success(failures);
  ASSERT_EQ(failures, 0u);
  ASSERT_FALSE(stream::control_auth_failure_should_stop(failures));
}

TEST(ControlAuthFailureTests, SustainedBadPacketsStillStopSession) {
  std::uint32_t failures = 0;
  bool stopped = false;
  for (int i = 0; i < 5 && !stopped; ++i) {
    stopped = stream::control_auth_failure_should_stop(failures);
  }
  ASSERT_TRUE(stopped);
  ASSERT_EQ(failures, 5u);
}

TEST(ControlAuthFailureTests, FailureCounterSaturatesAtLimit) {
  std::uint32_t failures = 0;
  for (int i = 0; i < 10; ++i) {
    const bool stopped = stream::control_auth_failure_should_stop(failures);
    ASSERT_EQ(stopped, i >= 4);
  }
  ASSERT_EQ(failures, 5u);
}
