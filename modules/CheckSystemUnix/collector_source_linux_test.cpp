// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The memory views read from /proc/meminfo.

#include <gtest/gtest.h>

#include <sstream>

#include "collector_source.h"

namespace {

const unsigned long long KiB = 1024;

collector_source::memory_sample parse(const std::string &text) {
  std::istringstream in(text);
  return collector_source::parse_meminfo(in);
}

}  // namespace

TEST(parse_meminfo, available_is_memavailable) {
  const collector_source::memory_sample m = parse(
      "MemTotal:        1048576 kB\n"
      "MemFree:          483328 kB\n"
      "MemAvailable:     943718 kB\n"
      "Buffers:               0 kB\n"
      "Cached:           524288 kB\n"
      "SwapCached:         1024 kB\n"
      "SwapTotal:        524288 kB\n"
      "SwapFree:         503316 kB\n");
  EXPECT_EQ(m.physical_total, 1048576 * KiB);
  EXPECT_EQ(m.physical_free, 483328 * KiB);
  EXPECT_EQ(m.available_free, 943718 * KiB);
  // SwapCached is not Cached.
  EXPECT_EQ(m.cached_free, (483328 + 524288) * KiB);
  EXPECT_EQ(m.swap_total, 524288 * KiB);
  EXPECT_EQ(m.swap_free, 503316 * KiB);
}

TEST(parse_meminfo, available_falls_back_to_cached_before_linux_3_14) {
  const collector_source::memory_sample m = parse(
      "MemTotal:        1000 kB\n"
      "MemFree:          100 kB\n"
      "Buffers:           50 kB\n"
      "Cached:           250 kB\n");
  EXPECT_EQ(m.cached_free, 400 * KiB);
  EXPECT_EQ(m.available_free, 400 * KiB);
}

TEST(parse_meminfo, real_proc_meminfo_is_consistent) {
  const collector_source::memory_sample m = collector_source::read_memory();
  ASSERT_GT(m.physical_total, 0u);
  EXPECT_LE(m.physical_free, m.physical_total);
  EXPECT_LE(m.available_free, m.physical_total);
}
