// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "task_duration.hpp"

#include <gtest/gtest.h>

using tasksched_filter::parse_task_duration;

TEST(task_duration, reads_the_limits_task_scheduler_writes) {
  EXPECT_EQ(parse_task_duration("PT72H"), 72 * 3600);
  EXPECT_EQ(parse_task_duration("PT2H30M"), 2 * 3600 + 30 * 60);
  EXPECT_EQ(parse_task_duration("P3D"), 3 * 86400);
  EXPECT_EQ(parse_task_duration("P1DT1H1M1S"), 86400 + 3600 + 60 + 1);
  EXPECT_EQ(parse_task_duration("P2W"), 14 * 86400);
  EXPECT_EQ(parse_task_duration("PT0S"), 0);
  EXPECT_EQ(parse_task_duration("PT1.5S"), 1);
}

TEST(task_duration, minutes_and_months_are_told_apart_by_the_t) {
  EXPECT_EQ(parse_task_duration("P1M"), 30 * 86400);
  EXPECT_EQ(parse_task_duration("PT1M"), 60);
  EXPECT_EQ(parse_task_duration("P1Y"), 365 * 86400);
}

TEST(task_duration, anything_else_is_not_a_duration) {
  for (const char *bad : {"", "P", "PT", "72H", "PT72", "PTH", "P1H", "PT1D", "P1DT", "PT1H1", "PTT1H", "P-1D", "INFINITE", "P1.5D"}) {
    EXPECT_EQ(parse_task_duration(bad), -1) << bad;
  }
}
