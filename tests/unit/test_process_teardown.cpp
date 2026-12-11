/**
 * @file tests/unit/test_process_teardown.cpp
 * @brief Regression tests for repeated proc_t teardown.
 */

#include "src/process.h"

#include "../tests_common.h"

TEST(ProcessTeardownTests, DefaultInstanceCanTerminateRepeatedly) {
  // At shutdown, deinit_t calls terminate() after the stream teardown already did.
  // The second call must not walk a cleared/invalid preparation cursor.
  proc::proc_t instance;
  instance.terminate(false, false);
  instance.terminate(false, false);
}
