/**
 * @file tests/unit/test_rtsp.cpp
 * @brief Test src/rtsp.*
 */

#include <tuple>

#include <src/rtsp.h>

#include "../tests_common.h"

struct ShouldApplySessionDisplayRequestTest:
    testing::TestWithParam<std::tuple<bool, bool, bool, bool>> {};

TEST_P(ShouldApplySessionDisplayRequestTest, EvaluatesAllCombinations) {
  const auto [allow_display_changes, recreated_on_demand, virtual_display, has_device_id] = GetParam();

  rtsp_stream::launch_session_t session {};
  session.virtual_display_recreated_on_demand = recreated_on_demand;
  session.virtual_display = virtual_display;
  if (has_device_id) {
    session.virtual_display_device_id = R"(\\.\DISPLAY9)";
  }

  const bool expected_ready = recreated_on_demand && virtual_display && has_device_id;
  const bool expected_apply = allow_display_changes || expected_ready;

  EXPECT_EQ(rtsp_stream::recreated_virtual_display_ready(session), expected_ready);
  EXPECT_EQ(rtsp_stream::should_apply_session_display_request(allow_display_changes, session), expected_apply);
}

INSTANTIATE_TEST_SUITE_P(
  ResumeDisplayApplyPredicateTests,
  ShouldApplySessionDisplayRequestTest,
  testing::Combine(
    testing::Bool(),
    testing::Bool(),
    testing::Bool(),
    testing::Bool()
  )
);
