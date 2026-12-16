// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "icinga_agent_retry_log.hpp"

#include <gtest/gtest.h>

#include <vector>

using namespace icinga_agent;
using std::chrono::minutes;
using std::chrono::seconds;

namespace {
// Fails every 10 seconds for `span` and returns the minute of each reminder.
std::vector<long> reminders_over(retry_log &log, retry_log::clock::time_point start, minutes span) {
  std::vector<long> out;
  for (auto t = start + seconds(10); t <= start + span; t += seconds(10)) {
    if (log.failed(t) == retry_log::level::reminder) out.push_back(std::chrono::duration_cast<minutes>(t - start).count());
  }
  return out;
}
}  // namespace

TEST(IcingaAgentRetryLog, OnlyTheFirstFailureIsAnError) {
  retry_log log;
  const auto t0 = retry_log::clock::time_point{} + minutes(100);
  EXPECT_FALSE(log.failing());
  EXPECT_EQ(log.failed(t0), retry_log::level::error);
  EXPECT_TRUE(log.failing());
  // A two-minute outage logs that one error and nothing else above debug.
  for (int i = 1; i <= 12; ++i) EXPECT_EQ(log.failed(t0 + seconds(10 * i)), retry_log::level::quiet);
  EXPECT_EQ(log.attempts(), 13);
}

TEST(IcingaAgentRetryLog, RemindsWithAWideningInterval) {
  retry_log log;
  const auto t0 = retry_log::clock::time_point{} + minutes(100);
  ASSERT_EQ(log.failed(t0), retry_log::level::error);
  EXPECT_EQ(reminders_over(log, t0, minutes(200)), (std::vector<long>{5, 15, 35, 75, 135, 195}));
}

TEST(IcingaAgentRetryLog, ASuccessStartsOver) {
  retry_log log;
  const auto t0 = retry_log::clock::time_point{} + minutes(100);
  log.failed(t0);
  log.failed(t0 + minutes(1));
  EXPECT_EQ(retry_log::format(log.down_for(t0 + minutes(2) + seconds(10))), "2m 10s");
  log.succeeded();
  EXPECT_FALSE(log.failing());
  EXPECT_EQ(log.attempts(), 0);
  EXPECT_EQ(log.failed(t0 + minutes(3)), retry_log::level::error);
}

TEST(IcingaAgentRetryLog, FormatsTheOutage) {
  EXPECT_EQ(retry_log::format(seconds(45)), "45s");
  EXPECT_EQ(retry_log::format(seconds(130)), "2m 10s");
  EXPECT_EQ(retry_log::format(minutes(185)), "3h 5m");
}
