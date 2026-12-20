// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_fsrm_quota.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

// nscapi::plugin_singleton is defined once per test binary: in
// check_disk_io_test.cpp (check_disk_test) and check_disk_unix_test.cpp
// (check_disk_unix_test).

using fsrm_quota_check::fsrm_quota;
using fsrm_quota_check::quotas_type;

namespace {

const long long GB = 1024LL * 1024 * 1024;

fsrm_quota make_quota(const std::string &path, long long size, long long used, std::vector<long long> thresholds = {}) {
  fsrm_quota q;
  q.path = path;
  q.size = size;
  q.used = used;
  q.peak_used = used;
  q.threshold_percentages = thresholds;
  return q;
}

std::string join_lines(const PB::Commands::QueryResponseMessage::Response &r) {
  std::string out;
  for (int i = 0; i < r.lines_size(); ++i) {
    if (!out.empty()) out += "\n";
    out += r.lines(i).message();
  }
  return out;
}

std::vector<std::string> perf_labels(const PB::Commands::QueryResponseMessage::Response &r) {
  std::vector<std::string> out;
  for (int i = 0; i < r.lines_size(); ++i) {
    for (const auto &p : r.lines(i).perf()) out.push_back(p.alias());
  }
  return out;
}

PB::Commands::QueryResponseMessage::Response run(const quotas_type &quotas, const std::vector<std::string> &args = {}) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_fsrm_quota");
  for (const std::string &a : args) request.add_arguments(a);
  PB::Commands::QueryResponseMessage::Response response;
  fsrm_quota_check::check::check_fsrm_quota_from(request, &response, quotas);
  return response;
}

}  // namespace

// ---------------------------------------------------------------------------
// The row: derived values.
// ---------------------------------------------------------------------------

TEST(FsrmQuota, DerivedValues) {
  const fsrm_quota q = make_quota("D:\\Shares\\Finance", 10 * GB, 4 * GB);
  EXPECT_EQ(q.get_size(), 10 * GB);
  EXPECT_EQ(q.get_used(), 4 * GB);
  EXPECT_EQ(q.get_free(), 6 * GB);
  EXPECT_EQ(q.get_used_pct(), 40);
  EXPECT_EQ(q.get_free_pct(), 60);
}

TEST(FsrmQuota, ZeroSizeDoesNotDivideByZero) {
  const fsrm_quota q = make_quota("D:\\x", 0, 100);
  EXPECT_EQ(q.get_used_pct(), 0);
  EXPECT_EQ(q.get_free_pct(), 0);
  EXPECT_EQ(q.get_free(), 0);
  EXPECT_EQ(q.get_threshold_reached(), 0);
  // No limit to have reached.
  EXPECT_EQ(q.get_quota_state(), "ok");
}

TEST(FsrmQuota, OverTheLimitIsReportedNotClamped) {
  // A soft quota does not block writes, so usage can pass the limit.
  fsrm_quota q = make_quota("D:\\x", 10 * GB, 12 * GB);
  q.soft_limit = true;
  EXPECT_EQ(q.get_used_pct(), 120);
  EXPECT_EQ(q.get_free(), 0);
  EXPECT_EQ(q.get_free_pct(), 0);
  EXPECT_EQ(q.get_soft_limit(), 1);
  EXPECT_EQ(q.get_quota_state(), "exceeded");
}

TEST(FsrmQuota, AFullHardQuotaIsExceeded) {
  EXPECT_EQ(make_quota("D:\\x", 10 * GB, 10 * GB).get_quota_state(), "exceeded");
  EXPECT_EQ(make_quota("D:\\x", 10 * GB, 10 * GB - 1).get_quota_state(), "ok");
}

TEST(FsrmQuota, ThresholdsAreListedAscending) {
  const fsrm_quota q = make_quota("D:\\x", 100, 10, {95, 85, 100, 85});
  EXPECT_EQ(q.get_thresholds(), "85, 95, 100");
  EXPECT_EQ(make_quota("D:\\x", 100, 10).get_thresholds(), "");
}

TEST(FsrmQuota, ThresholdReachedIsTheHighestReached) {
  EXPECT_EQ(make_quota("D:\\x", 100, 84, {85, 95}).get_threshold_reached(), 0);
  EXPECT_EQ(make_quota("D:\\x", 100, 85, {85, 95}).get_threshold_reached(), 85);
  EXPECT_EQ(make_quota("D:\\x", 100, 96, {95, 85}).get_threshold_reached(), 95);
  EXPECT_EQ(make_quota("D:\\x", 100, 96, {85, 95}).get_quota_state(), "threshold");
  EXPECT_EQ(make_quota("D:\\x", 100, 50, {85, 95}).get_quota_state(), "ok");
}

TEST(FsrmQuota, ThresholdReachedUsesExactMathsNotTheRoundedPercentage) {
  // 849/1000 is 84.9%: used_pct rounds down to 84, and the 85% threshold has
  // not been reached; 850/1000 has.
  EXPECT_EQ(make_quota("D:\\x", 1000, 849, {85}).get_threshold_reached(), 0);
  EXPECT_EQ(make_quota("D:\\x", 1000, 850, {85}).get_threshold_reached(), 85);
  // FSRM allows thresholds above 100% (soft quotas).
  EXPECT_EQ(make_quota("D:\\x", 100, 130, {85, 120}).get_threshold_reached(), 120);
}

// ---------------------------------------------------------------------------
// The check over synthetic rows.
// ---------------------------------------------------------------------------

TEST(FsrmQuotaCheck, NoQuotasIsOkAndSaysSo) {
  const auto response = run({});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_NE(join_lines(response).find("No FSRM quotas found"), std::string::npos) << join_lines(response);
}

TEST(FsrmQuotaCheck, EmptyStateIsUserConfigurable) {
  const auto response = run({}, {"empty-state=critical"});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::CRITICAL) << join_lines(response);
}

TEST(FsrmQuotaCheck, QuotasBelowTheDefaultsAreOk) {
  const auto response = run({make_quota("D:\\Shares\\A", 10 * GB, 1 * GB), make_quota("D:\\Shares\\B", 10 * GB, 8 * GB)});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_NE(join_lines(response).find("All 2 quota(s) are ok"), std::string::npos) << join_lines(response);
}

TEST(FsrmQuotaCheck, DefaultWarningIsAbove85Percent) {
  const auto response = run({make_quota("D:\\Shares\\A", 10 * GB, 1 * GB), make_quota("D:\\Shares\\Full", 100, 90)});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::WARNING) << join_lines(response);
  const std::string message = join_lines(response);
  EXPECT_NE(message.find("D:\\Shares\\Full"), std::string::npos) << message;
  // Only the problem is listed.
  EXPECT_EQ(message.find("D:\\Shares\\A"), std::string::npos) << message;
}

TEST(FsrmQuotaCheck, DefaultCriticalIsAbove95Percent) {
  const auto response = run({make_quota("D:\\Shares\\Full", 100, 96)});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::CRITICAL) << join_lines(response);
}

TEST(FsrmQuotaCheck, DetailLineRendersHumanSizesAndPercentage) {
  const auto response = run({make_quota("D:\\Shares\\Full", 10 * GB, 9 * GB + GB / 2)});
  const std::string message = join_lines(response);
  // Exactly 95% is not above the default critical (used_pct > 95).
  EXPECT_EQ(response.result(), PB::Common::ResultCode::WARNING) << message;
  EXPECT_NE(message.find("D:\\Shares\\Full: 9.5GB/10GB used (95%)"), std::string::npos) << message;
  EXPECT_NE(message.find("(95%)"), std::string::npos) << message;
  // Human-readable, not the raw byte count.
  EXPECT_EQ(message.find(std::to_string(10 * GB)), std::string::npos) << message;
  EXPECT_NE(message.find("GB"), std::string::npos) << message;
}

TEST(FsrmQuotaCheck, DisabledQuotasAreFilteredOutByDefault) {
  fsrm_quota disabled = make_quota("D:\\Shares\\Old", 100, 100);
  disabled.disabled = true;
  const auto only_disabled = run({disabled});
  EXPECT_EQ(only_disabled.result(), PB::Common::ResultCode::OK) << join_lines(only_disabled);
  EXPECT_NE(join_lines(only_disabled).find("No FSRM quotas found"), std::string::npos) << join_lines(only_disabled);

  // An explicit filter brings them back.
  const auto all = run({disabled}, {"filter=disabled = 1"});
  EXPECT_EQ(all.result(), PB::Common::ResultCode::CRITICAL) << join_lines(all);
}

TEST(FsrmQuotaCheck, QuotaStateCanBeThresholdedOn) {
  // Alert on the thresholds the FSRM administrator configured on each quota
  // rather than one percentage for all of them.
  const auto response =
      run({make_quota("D:\\Shares\\A", 100, 70, {60, 80}), make_quota("D:\\Shares\\B", 100, 70, {80})},
          {"warning=quota_state = 'threshold'", "critical=quota_state = 'exceeded'", "detail-syntax=${path} ${threshold_reached}/${thresholds}"});
  const std::string message = join_lines(response);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::WARNING) << message;
  EXPECT_NE(message.find("D:\\Shares\\A 60/60, 80"), std::string::npos) << message;
  EXPECT_EQ(message.find("D:\\Shares\\B"), std::string::npos) << message;
}

TEST(FsrmQuotaCheck, SizeKeywordsTakeUnits) {
  const auto response = run({make_quota("D:\\Shares\\A", 10 * GB, 1 * GB)}, {"warning=none", "critical=free < 10G"});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::CRITICAL) << join_lines(response);
}

TEST(FsrmQuotaCheck, PerfSeriesAreDistinctPerKeyword) {
  const auto response = run({make_quota("D:\\Shares\\A", 100, 10)}, {"warning=used_pct > 85", "critical=used > 1000"});
  const std::vector<std::string> labels = perf_labels(response);
  ASSERT_EQ(labels.size(), 2u) << join_lines(response);
  EXPECT_NE(labels[0], labels[1]);
  bool used = false, used_pct = false;
  for (const std::string &l : labels) {
    if (l == "D:\\Shares\\A_used") used = true;
    if (l == "D:\\Shares\\A_used_pct") used_pct = true;
  }
  EXPECT_TRUE(used) << join_lines(response);
  EXPECT_TRUE(used_pct) << join_lines(response);
}

TEST(FsrmQuotaCheck, ABadFilterIsRejectedRatherThanIgnored) {
  const auto response = run({make_quota("D:\\Shares\\A", 100, 10)}, {"filter=no such keyword > 1"});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
}
