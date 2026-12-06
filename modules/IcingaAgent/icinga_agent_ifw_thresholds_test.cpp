// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "icinga_agent_ifw_thresholds.hpp"

#include <gtest/gtest.h>

using namespace icinga_agent;

// The shapes of Compare-IcingaPluginValueToThreshold, on a plain number.
TEST(IfwThresholds, Shapes) {
  EXPECT_EQ(ifw_range("20", ifw_measure::count), "~:20");
  EXPECT_EQ(ifw_range("20:", ifw_measure::count), "20:");
  EXPECT_EQ(ifw_range("~:20", ifw_measure::count), "~:20");
  EXPECT_EQ(ifw_range("10:20", ifw_measure::count), "10:20");
  EXPECT_EQ(ifw_range("@10:20", ifw_measure::count), "@10:20");
  EXPECT_EQ(ifw_range("@20", ifw_measure::count), "@20");

  // ...and what each one alerts on.
  EXPECT_EQ(ifw_expression("20", ifw_measure::count, "v"), "v > 20");
  EXPECT_EQ(ifw_expression("20:", ifw_measure::count, "v"), "v < 20");
  EXPECT_EQ(ifw_expression("~:20", ifw_measure::count, "v"), "v > 20");
  EXPECT_EQ(ifw_expression("10:20", ifw_measure::count, "v"), "v < 10 or v > 20");
  EXPECT_EQ(ifw_expression("@10:20", ifw_measure::count, "v"), "v >= 10 and v <= 20");
  EXPECT_EQ(ifw_expression("@20", ifw_measure::count, "v"), "v >= 0 and v <= 20");
}

TEST(IfwThresholds, Tidying) {
  // Quoted for PowerShell, padded, a decimal comma, a negative number.
  EXPECT_EQ(ifw_range("'80'", ifw_measure::count), "~:80");
  EXPECT_EQ(ifw_range("  20:  ", ifw_measure::count), "20:");
  EXPECT_EQ(ifw_range("1,5", ifw_measure::count), "~:1.5");
  EXPECT_EQ(ifw_range("-5:5", ifw_measure::count), "-5:5");
  EXPECT_EQ(ifw_range("2.50", ifw_measure::count), "~:2.5");
}

// CPU load: a percentage held as a number.
TEST(IfwThresholds, Percent) {
  EXPECT_EQ(ifw_range("80", ifw_measure::percent), "~:80");
  EXPECT_EQ(ifw_range("80%", ifw_measure::percent), "~:80");
  EXPECT_EQ(ifw_range("10%:90%", ifw_measure::percent), "10:90");
  EXPECT_THROW(ifw_range("80MB", ifw_measure::percent), threshold_error);
}

// Sizes become bytes: KB is 1000 and KiB 1024 in the framework, a filter's
// "g" is 1024^3, and a bare number on a size keyword is not read as bytes at
// all - hence whole bytes with the "b" suffix. A percentage stays one.
TEST(IfwThresholds, Sizes) {
  EXPECT_EQ(ifw_range("5GB", ifw_measure::size), "~:5000000000b");
  EXPECT_EQ(ifw_range("5GiB", ifw_measure::size), "~:5368709120b");
  EXPECT_EQ(ifw_range("1.5MB:", ifw_measure::size), "1500000b:");
  EXPECT_EQ(ifw_range("10KiB:20KiB", ifw_measure::size), "10240b:20480b");
  EXPECT_EQ(ifw_range("1TB", ifw_measure::size), "~:1000000000000b");
  EXPECT_EQ(ifw_range("2PT", ifw_measure::size), "~:2000000000000000b");
  EXPECT_EQ(ifw_range("512B", ifw_measure::size), "~:512b");
  // No unit: the plugin compares the number with a count of bytes.
  EXPECT_EQ(ifw_range("1000", ifw_measure::size), "~:1000b");
  EXPECT_EQ(ifw_range("20%:", ifw_measure::size), "20%:");
  EXPECT_EQ(ifw_range("@30%:90%", ifw_measure::size), "@30%:90%");

  EXPECT_EQ(ifw_expression("90%", ifw_measure::size, "used"), "used > 90%");
  EXPECT_EQ(ifw_expression("20GB:", ifw_measure::size, "free"), "free < 20000000000b");
  EXPECT_EQ(ifw_expression("10%:90%", ifw_measure::size, "used"), "used < 10% or used > 90%");

  // The units are case sensitive in the framework: "gb" is not a size.
  EXPECT_THROW(ifw_range("5gb", ifw_measure::size), threshold_error);
  EXPECT_THROW(ifw_range("5d", ifw_measure::size), threshold_error);
}

// Durations become seconds; m is a minute and M a month of 30 days.
TEST(IfwThresholds, Durations) {
  EXPECT_EQ(ifw_range("20d", ifw_measure::duration), "~:1728000");
  EXPECT_EQ(ifw_range("10m:1h", ifw_measure::duration), "600:3600");
  EXPECT_EQ(ifw_range("@10m:1h", ifw_measure::duration), "@600:3600");
  EXPECT_EQ(ifw_range("~:1M", ifw_measure::duration), "~:2592000");
  EXPECT_EQ(ifw_range("1y", ifw_measure::duration), "~:31536000");
  EXPECT_EQ(ifw_range("2w:", ifw_measure::duration), "1209600:");
  EXPECT_EQ(ifw_range("500ms", ifw_measure::duration), "~:0.5");
  EXPECT_EQ(ifw_range("300", ifw_measure::duration), "~:300");
  EXPECT_EQ(ifw_expression("15m:", ifw_measure::duration, "uptime"), "uptime < 900");
  EXPECT_THROW(ifw_range("5GB", ifw_measure::duration), threshold_error);
}

TEST(IfwThresholds, RefusesWhatHasNoCounterpart) {
  for (const char *bad : {"", "''", ":", "~:", "~", "@", "abc", "10:20:30", "Running", "5Mbit"}) {
    EXPECT_THROW(ifw_range(bad, ifw_measure::count), threshold_error) << bad;
  }
  // A date, with its colons escaped the framework's way.
  EXPECT_THROW(ifw_range("2024/08/19 12`:42`:00", ifw_measure::duration), threshold_error);
  // A unit on a plain number.
  EXPECT_THROW(ifw_range("20%", ifw_measure::count), threshold_error);
  try {
    ifw_range("5 apples", ifw_measure::count);
    FAIL();
  } catch (const threshold_error &e) {
    EXPECT_NE(std::string(e.what()).find("'5 apples'"), std::string::npos) << e.what();
  }
}
