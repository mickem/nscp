// SPDX-FileCopyrightText: 2026 Fabio Fantoni <fantonifabio@tiscali.it>
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Percentage thresholds on the space available to the user (user_free,
// user_used and their _pct forms), run through the real check against the
// system drive. How full it is depends on the machine, so the thresholds are
// placed just above and below the value the check itself reports.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "check_drive.hpp"
#include "test_support.hpp"

namespace {

#ifdef WIN32
const char *const kDrive = "C:";
#else
const char *const kDrive = "/";
#endif

// Room for the drive to fill up or be cleaned while the test runs.
constexpr double kMargin = 3.0;

PB::Commands::QueryResponseMessage::Response run(const std::vector<std::string> &args) {
  PB::Commands::QueryRequestMessage::Request request;
  PB::Commands::QueryResponseMessage::Response response;
  request.set_command("check_drivesize");
  request.add_arguments(std::string("drive=") + kDrive);
  for (const std::string &a : args) request.add_arguments(a);
  check_drive::check(request, &response, check_drive::trend_map(), check_drive::change_map());
  return response;
}

double read_percent(const std::string &keyword) {
  const auto r = run({"warning=none", "critical=none", "detail-syntax=${" + keyword + "}", "top-syntax=${list}"});
  return std::stod(check_disk_test_support::join_lines(r));
}

void expect_result(const std::string &warning, const PB::Common::ResultCode expected) {
  const auto r = run({"warning=" + warning, "critical=none"});
  EXPECT_EQ(r.result(), expected) << warning << ": " << check_disk_test_support::join_lines(r);
}

std::string number(const double value) { return std::to_string(static_cast<int>(value)); }

}  // namespace

TEST(CheckDriveUserSpace, UserFreePercentIsOfTheDriveSize) {
  const double free = read_percent("user_free_pct");
  expect_result("user_free < " + number(free + kMargin) + "%", PB::Common::ResultCode::WARNING);
  expect_result("user_free > " + number(free + kMargin) + "%", PB::Common::ResultCode::OK);
  if (free > kMargin) {
    expect_result("user_free < " + number(free - kMargin) + "%", PB::Common::ResultCode::OK);
    expect_result("user_free > " + number(free - kMargin) + "%", PB::Common::ResultCode::WARNING);
  }
}

TEST(CheckDriveUserSpace, UserUsedPercentIsOfTheDriveSize) {
  const double used = read_percent("user_used_pct");
  expect_result("user_used < " + number(used + kMargin) + "%", PB::Common::ResultCode::WARNING);
  expect_result("user_used > " + number(used + kMargin) + "%", PB::Common::ResultCode::OK);
  if (used > kMargin) {
    expect_result("user_used < " + number(used - kMargin) + "%", PB::Common::ResultCode::OK);
    expect_result("user_used > " + number(used - kMargin) + "%", PB::Common::ResultCode::WARNING);
  }
}

TEST(CheckDriveUserSpace, PctKeywordsCompareAsPlainNumbers) {
  for (const std::string keyword : {"user_free_pct", "user_used_pct"}) {
    const double value = read_percent(keyword);
    expect_result(keyword + " < " + number(value + kMargin), PB::Common::ResultCode::WARNING);
    expect_result(keyword + " > " + number(value + kMargin), PB::Common::ResultCode::OK);
    if (value > kMargin) {
      expect_result(keyword + " < " + number(value - kMargin), PB::Common::ResultCode::OK);
      expect_result(keyword + " > " + number(value - kMargin), PB::Common::ResultCode::WARNING);
    }
  }
}
