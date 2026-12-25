// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Unit tests for the CheckDisk module class itself - the settings it parses in
// loadModuleEx() and the dispatch wrappers it puts in front of the individual
// checks. The checks themselves are covered by their own *_test.cpp files;
// what is tested here is only what the plugin shell adds on top of them:
//
//   * the collector settings: parsing, the 1s floor, the int ceiling, and the
//     fallback-to-default on anything unparseable;
//   * the "Collector not started" guard every collector-backed check opens
//     with, and the catch-all each of them wraps its check in;
//   * the deprecation responses the legacy shims return off Windows.
//
// None of those branches is reachable from the integration suite (a running
// daemon has a collector and valid settings by construction), which is exactly
// why they belong here.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/test_helpers.hpp>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "CheckDisk.h"
#include "check_disk_io.hpp"
#include "test_support.hpp"

namespace {

using check_disk_test_support::join_lines;
using ScratchDir = check_disk_test_support::ScratchDir;

// The stub core (include/nscapi/test_helpers.hpp) answers the settings queries
// loadModuleEx makes; its state is process-wide, so it is reset per test.
class CheckDiskModule : public ::testing::Test {
 protected:
  nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }

  void SetUp() override {
    core().reset();
    module_.set_id(42);
  }
  void TearDown() override { core().reset(); }

  // dontStart, never normalStart: the collector settings are parsed either
  // way, but no collector thread is spawned and no host tag is published.
  bool load() { return module_.loadModuleEx("test_disk", NSCAPI::dontStart); }

  // Hold the shared_ptr for the caller's expression rather than taking a raw
  // pointer out of a temporary: the module hands out ownership precisely so
  // nobody ends up with a pointer it can free.
  std::shared_ptr<collector_thread> collector_ptr() const { return module_.get_collector_ptr(); }
  const collector_thread &collector() const { return *module_.get_collector_ptr(); }

  CheckDisk module_;
};

PB::Commands::QueryRequestMessage::Request make_request(const std::string &command, const std::vector<std::string> &args = {}) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command(command);
  for (const std::string &a : args) request.add_arguments(a);
  return request;
}

}  // namespace

// ============================================================================
// Collector settings: the defaults
// ============================================================================

TEST_F(CheckDiskModule, LoadModuleCreatesCollectorWithDefaults) {
  ASSERT_TRUE(load());
  ASSERT_NE(collector_ptr(), nullptr);
  EXPECT_EQ(collector().collection_interval, 10);
  EXPECT_EQ(collector().trend_interval, 300);
  EXPECT_EQ(collector().trend_retention, 7 * 24 * 3600);
  EXPECT_EQ(collector().max_collection_errors, 10);
  EXPECT_TRUE(collector().disable_.empty());
}

TEST_F(CheckDiskModule, NoCollectorBeforeLoadModule) { EXPECT_EQ(collector_ptr(), nullptr); }

// ============================================================================
// Collector settings: values that parse
// ============================================================================

TEST_F(CheckDiskModule, ConfiguredIntervalsAreApplied) {
  core().set_setting("collection interval", "30s");
  core().set_setting("trend interval", "10m");
  core().set_setting("trend retention", "1d");
  core().set_setting("max collection errors", "3");
  core().set_setting("disable", "disk_io,trend");

  ASSERT_TRUE(load());
  EXPECT_EQ(collector().collection_interval, 30);
  EXPECT_EQ(collector().trend_interval, 600);
  EXPECT_EQ(collector().trend_retention, 24 * 3600);
  EXPECT_EQ(collector().max_collection_errors, 3);
  EXPECT_EQ(collector().disable_, "disk_io,trend");
}

TEST_F(CheckDiskModule, BareNumberIsSeconds) {
  core().set_setting("collection interval", "45");

  ASSERT_TRUE(load());
  EXPECT_EQ(collector().collection_interval, 45);
}

// ============================================================================
// Collector settings: values that do not - each must fall back, not propagate
// ============================================================================

TEST_F(CheckDiskModule, CollectionIntervalBelowOneSecondFallsBackToDefault) {
  core().set_setting("collection interval", "0s");

  ASSERT_TRUE(load());
  EXPECT_EQ(collector().collection_interval, 10);
}

TEST_F(CheckDiskModule, CollectionIntervalPastIntMaxFallsBackToDefault) {
  // Would wrap to a negative wait in the collector, which then spins.
  core().set_setting("collection interval", "999999999999s");

  ASSERT_TRUE(load());
  EXPECT_EQ(collector().collection_interval, 10);
}

TEST_F(CheckDiskModule, UnparseableCollectionIntervalFallsBackToDefault) {
  core().set_setting("collection interval", "banana");

  ASSERT_TRUE(load());
  EXPECT_EQ(collector().collection_interval, 10);
}

TEST_F(CheckDiskModule, NonPositiveTrendIntervalFallsBackToDefaults) {
  core().set_setting("trend interval", "0");
  core().set_setting("trend retention", "1d");

  ASSERT_TRUE(load());
  // Interval and retention are validated together, so both go back to their
  // defaults - a 1d retention with a bad interval is not carried over.
  EXPECT_EQ(collector().trend_interval, 300);
  EXPECT_EQ(collector().trend_retention, 7 * 24 * 3600);
}

TEST_F(CheckDiskModule, UnparseableTrendRetentionFallsBackToDefaults) {
  core().set_setting("trend retention", "banana");

  ASSERT_TRUE(load());
  EXPECT_EQ(collector().trend_interval, 300);
  EXPECT_EQ(collector().trend_retention, 7 * 24 * 3600);
}

TEST_F(CheckDiskModule, NegativeMaxCollectionErrorsIsClampedToNeverGiveUp) {
  core().set_setting("max collection errors", "-1");

  ASSERT_TRUE(load());
  EXPECT_EQ(collector().max_collection_errors, 0);
}

// A bad collection interval must not take the trend settings down with it, nor
// the other way around: they are parsed in separate try blocks.
TEST_F(CheckDiskModule, BadCollectionIntervalLeavesTrendSettingsIntact) {
  core().set_setting("collection interval", "banana");
  core().set_setting("trend interval", "10m");
  core().set_setting("trend retention", "2d");

  ASSERT_TRUE(load());
  EXPECT_EQ(collector().collection_interval, 10);
  EXPECT_EQ(collector().trend_interval, 600);
  EXPECT_EQ(collector().trend_retention, 2 * 24 * 3600);
}

// ============================================================================
// unloadModule
// ============================================================================

TEST_F(CheckDiskModule, UnloadWithoutLoadIsSafe) { EXPECT_TRUE(module_.unloadModule()); }

TEST_F(CheckDiskModule, UnloadStopsANeverStartedCollector) {
  ASSERT_TRUE(load());
  EXPECT_TRUE(module_.unloadModule());
  // Idempotent: the module is unloaded twice on a reload race.
  EXPECT_TRUE(module_.unloadModule());
}

// ============================================================================
// The collector-backed checks refuse to run without a collector
// ============================================================================

TEST_F(CheckDiskModule, CheckDiskIoWithoutCollectorIsUnknown) {
  PB::Commands::QueryResponseMessage::Response response;
  module_.check_disk_io(make_request("check_disk_io"), &response);

  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(join_lines(response).find("Collector not started"), std::string::npos) << join_lines(response);
}

TEST_F(CheckDiskModule, CheckDiskHealthWithoutCollectorIsUnknown) {
  PB::Commands::QueryResponseMessage::Response response;
  module_.check_disk_health(make_request("check_disk_health"), &response);

  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(join_lines(response).find("Collector not started"), std::string::npos) << join_lines(response);
}

// With a collector present (but never started, so its data is empty) the same
// checks go down the real path instead.
TEST_F(CheckDiskModule, CheckDiskIoWithIdleCollectorRuns) {
  ASSERT_TRUE(load());
  PB::Commands::QueryResponseMessage::Response response;
  module_.check_disk_io(make_request("check_disk_io", {"empty-state=ok"}), &response);

  EXPECT_EQ(join_lines(response).find("Collector not started"), std::string::npos);
  // A platform without a disk statistics reader says so instead of taking the
  // empty state: there, an empty set is not a host with no disks.
  const std::string unavailable = disk_io_check::unavailable_reason();
  if (!unavailable.empty()) {
    EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
    EXPECT_NE(join_lines(response).find(unavailable), std::string::npos) << join_lines(response);
    return;
  }
  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
}

TEST_F(CheckDiskModule, CheckDiskHealthWithIdleCollectorRuns) {
  ASSERT_TRUE(load());
  PB::Commands::QueryResponseMessage::Response response;
  module_.check_disk_health(make_request("check_disk_health", {"empty-state=ok"}), &response);

  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
}

// ============================================================================
// Dispatch wrappers that only delegate: the response must come back from the
// check, not from the wrapper's catch block.
// ============================================================================

TEST_F(CheckDiskModule, CheckSingleFileDelegates) {
  const ScratchDir dir;
  const std::string file = dir.make_file("hello.txt", "hello world");

  PB::Commands::QueryResponseMessage::Response response;
  module_.check_single_file(make_request("check_single_file", {"file=" + file}), &response);

  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
}

TEST_F(CheckDiskModule, CheckFilesDelegates) {
  const ScratchDir dir;
  dir.touch("a.txt");

  PB::Commands::QueryResponseMessage::Response response;
  // top-syntax=${list} so the scanned file names reach the rendered message -
  // the default top syntax only reports a count.
  module_.check_files(make_request("check_files", {"path=" + dir.string(), "pattern=*.txt", "detail-syntax=${filename}", "top-syntax=${list}"}), &response);

  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_NE(join_lines(response).find("a.txt"), std::string::npos) << join_lines(response);
}

TEST_F(CheckDiskModule, CheckDiskWriteDelegates) {
  // The only check here that needs no collector and writes for real; a 2k
  // round trip inside the scratch directory keeps it hermetic.
  const ScratchDir dir;

  PB::Commands::QueryResponseMessage::Response response;
  module_.check_disk_write(make_request("check_disk_write", {"file=" + dir.string() + "/probe.dat", "size=2k"}), &response);

  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
}

TEST_F(CheckDiskModule, CheckMountDelegates) {
  PB::Commands::QueryResponseMessage::Response response;
  module_.check_mount(make_request("check_mount", {"mount=/"}), &response);

  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
}

TEST_F(CheckDiskModule, CheckDrivesizeDelegatesWithoutTrends) {
  // No collector, so the trend map handed to the check is the empty static
  // one - the check must still run and render.
  PB::Commands::QueryResponseMessage::Response response;
  module_.check_drivesize(make_request("check_drivesize", {"drive=/", "warning=none", "critical=none", "empty-state=ok"}), &response);

  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
}

TEST_F(CheckDiskModule, TrendSpanTakesDurations) {
  // The documented `trend_span < 1h` "is there enough history yet". Without a
  // collector the span is 0, so it fires; as a plain int the unit was refused,
  // the threshold compared against 0 and `0 < 0` never fired.
  PB::Commands::QueryResponseMessage::Response short_history, long_threshold;
  module_.check_drivesize(make_request("check_drivesize", {"drive=/", "warning=none", "critical=trend_span < 1h", "empty-state=ok"}), &short_history);
  EXPECT_EQ(short_history.result(), PB::Common::ResultCode::CRITICAL) << join_lines(short_history);
  module_.check_drivesize(make_request("check_drivesize", {"drive=/", "warning=none", "critical=trend_span > 1h", "empty-state=ok"}), &long_threshold);
  EXPECT_EQ(long_threshold.result(), PB::Common::ResultCode::OK) << join_lines(long_threshold);
}

// ============================================================================
// The Windows-only checks: off Windows their data acquisition is compiled out,
// so what the module contributes is the wrapper. Each must return a response
// rather than propagating an exception out of the plugin.
// ============================================================================

TEST_F(CheckDiskModule, WindowsOnlyChecksReturnAResponse) {
  {
    PB::Commands::QueryResponseMessage::Response response;
    module_.check_uncpath(make_request("check_uncpath", {"path=\\\\host\\share"}), &response);
    EXPECT_FALSE(join_lines(response).empty());
  }
  {
    PB::Commands::QueryResponseMessage::Response response;
    module_.check_storagepool(make_request("check_storagepool", {"empty-state=ok"}), &response);
    EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
  }
  {
    PB::Commands::QueryResponseMessage::Response response;
    module_.check_shadowcopy(make_request("check_shadowcopy", {"empty-state=ok"}), &response);
    EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
  }
  {
    PB::Commands::QueryResponseMessage::Response response;
    module_.check_fsrm_quota(make_request("check_fsrm_quota", {"empty-state=ok"}), &response);
    EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
  }
  {
    PB::Commands::QueryResponseMessage::Response response;
    module_.check_share(make_request("check_share", {"empty-state=ok"}), &response);
    EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << join_lines(response);
  }
}

// ============================================================================
// Legacy shims - deprecated and unsupported off Windows
// ============================================================================

TEST_F(CheckDiskModule, LegacyCheckDriveSizeIsUnsupportedHere) {
  PB::Commands::QueryRequestMessage::Request request = make_request("CheckDriveSize", {"CheckAll=true"});
  PB::Commands::QueryResponseMessage::Response response;
  module_.checkDriveSize(request, &response);

  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN);
  const std::string out = join_lines(response);
  EXPECT_NE(out.find("deprecated legacy command"), std::string::npos) << out;
  EXPECT_NE(out.find("check_drivesize"), std::string::npos) << out;
}

TEST_F(CheckDiskModule, LegacyCheckFilesIsUnsupportedHere) {
  PB::Commands::QueryRequestMessage::Request request = make_request("CheckFiles", {"path=/tmp"});
  PB::Commands::QueryResponseMessage::Response response;
  module_.checkFiles(request, &response);

  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN);
  const std::string out = join_lines(response);
  EXPECT_NE(out.find("deprecated legacy command"), std::string::npos) << out;
  EXPECT_NE(out.find("check_files"), std::string::npos) << out;
}

// ============================================================================
// Metrics
// ============================================================================

TEST_F(CheckDiskModule, FetchMetricsWithoutCollectorProducesNothing) {
  PB::Metrics::MetricsMessage::Response response;
  module_.fetchMetrics(&response);

  EXPECT_EQ(response.bundles_size(), 0);
}

TEST_F(CheckDiskModule, FetchMetricsWithIdleCollectorProducesTheDiskBundle) {
  ASSERT_TRUE(load());
  PB::Metrics::MetricsMessage::Response response;
  module_.fetchMetrics(&response);

  ASSERT_EQ(response.bundles_size(), 1);
  EXPECT_EQ(response.bundles(0).key(), "disk");
  // Nothing has been collected, so the bundle carries no io/free sections.
  EXPECT_EQ(response.bundles(0).children_size(), 0);
}

// ============================================================================
// Metrics levels ([/settings/disk/metrics])
// ============================================================================

namespace {

const char *const kMetrics = "/settings/disk/metrics";

disk_free_check::disk_free volume(const std::string &name, const std::string &source, const long long total, const long long free) {
  disk_free_check::disk_free d;
  d.name = name;
  d.source = source;
  d.total = total;
  d.free = free;
  d.user_free = free / 2;
  return d;
}

disk_io_check::disk_io disk(const std::string &name, const long long reads) {
  disk_io_check::disk_io d;
  d.name = name;
  d.reads_per_sec = reads;
  return d;
}

std::vector<std::string> keys_of(const PB::Metrics::MetricsBundle &bundle) {
  std::vector<std::string> out;
  for (const PB::Metrics::Metric &m : bundle.value()) out.push_back(m.key());
  return out;
}

// The two sections the way fetchMetrics builds them, for a host with two
// disks and two volumes.
PB::Metrics::MetricsBundle sample_disk_bundle() {
  PB::Metrics::MetricsBundle top;
  top.set_key("disk");
  PB::Metrics::MetricsBundle *io = top.add_children();
  io->set_key("io");
  for (const disk_io_check::disk_io &d : {disk("sda", 10), disk("sdb", 20), disk("_Total", 30)}) d.build_metrics(io);
  PB::Metrics::MetricsBundle *free = top.add_children();
  free->set_key("free");
  const disk_free_check::drives_type drives = {volume("/", "/dev/sda1", 1000, 400), volume("/data", "/dev/sdb1", 3000, 1000)};
  for (const disk_free_check::disk_free &d : drives) d.build_metrics(free);
  disk_free_check::disk_free total;
  if (disk_free_check::metrics_total(drives, total)) total.build_metrics(free);
  return top;
}

const std::set<std::string> kSummarisable = {"io", "free"};

}  // namespace

TEST_F(CheckDiskModule, MetricsLevelsDefaultToFullWithEverySectionInheriting) {
  ASSERT_TRUE(load());
  EXPECT_EQ(core().default_for(kMetrics, "default"), "full");
  EXPECT_EQ(core().default_for(kMetrics, "io"), "");
  EXPECT_EQ(core().default_for(kMetrics, "free"), "");
}

TEST_F(CheckDiskModule, MetricsOffPublishesNoBundle) {
  core().set_setting(kMetrics, "default", "off");
  ASSERT_TRUE(load());
  PB::Metrics::MetricsMessage::Response response;
  module_.fetchMetrics(&response);
  EXPECT_EQ(response.bundles_size(), 0);
}

TEST_F(CheckDiskModule, MetricsOffWithASectionBackOnStillPublishesTheBundle) {
  core().set_setting(kMetrics, "default", "off");
  core().set_setting(kMetrics, "free", "summary");
  ASSERT_TRUE(load());
  PB::Metrics::MetricsMessage::Response response;
  module_.fetchMetrics(&response);
  ASSERT_EQ(response.bundles_size(), 1);
  EXPECT_EQ(response.bundles(0).key(), "disk");
}

TEST_F(CheckDiskModule, AnUnknownMetricsLevelIsLoggedAndIgnored) {
  nscapi::test_helpers::stdout_capture out;
  core().set_setting(kMetrics, "default", "nope");
  ASSERT_TRUE(load());
  EXPECT_TRUE(out.contains("'nope'")) << out.str();
  PB::Metrics::MetricsMessage::Response response;
  module_.fetchMetrics(&response);
  EXPECT_EQ(response.bundles_size(), 1);
}

// Against the live collector: the disk-free section of a real host, at the
// default level and as a summary. The collector fetches once as it starts,
// so the first snapshot arrives without waiting for an interval.
TEST_F(CheckDiskModule, LiveMetricsKeepEveryKeyAtFullAndOnlyTotalsInASummary) {
  ASSERT_TRUE(load());
  const std::shared_ptr<collector_thread> collector = collector_ptr();
  collector->start();
  for (int i = 0; i < 100 && (collector->get_disk_free().empty() || collector->get_disk_io().empty()); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  PB::Metrics::MetricsMessage::Response full;
  module_.fetchMetrics(&full);
  collector->stop();
  ASSERT_EQ(full.bundles_size(), 1);

  PB::Metrics::MetricsBundle summary = full.bundles(0);
  nscapi::metrics_level::apply(nscapi::metrics_level::policy(nscapi::metrics_level::level::summary), &summary, kSummarisable);
  ASSERT_EQ(summary.children_size(), full.bundles(0).children_size());
  for (int i = 0; i < summary.children_size(); ++i) {
    const std::vector<std::string> all = keys_of(full.bundles(0).children(i));
    for (const std::string &k : keys_of(summary.children(i))) {
      EXPECT_NE(std::find(all.begin(), all.end(), k), all.end()) << k;
      EXPECT_TRUE(k.compare(0, 6, "total.") == 0 || k.compare(0, 7, "_Total.") == 0) << k;
    }
  }
  // Every volume of the section is still there at full, next to the total.
  for (const PB::Metrics::MetricsBundle &section : full.bundles(0).children()) {
    if (section.key() != "free") continue;
    const std::vector<std::string> keys = keys_of(section);
    for (const disk_free_check::disk_free &d : collector->get_disk_free()) {
      EXPECT_NE(std::find(keys.begin(), keys.end(), d.name + ".total"), keys.end()) << d.name;
    }
  }
}

TEST(CheckDiskMetricsTotal, AddsUpEveryVolumeAndRecomputesTheShares) {
  disk_free_check::disk_free total;
  ASSERT_TRUE(disk_free_check::metrics_total({volume("/", "/dev/sda1", 1000, 400), volume("/data", "/dev/sdb1", 3000, 1000)}, total));
  EXPECT_EQ(total.name, "total");
  EXPECT_EQ(total.total, 4000);
  EXPECT_EQ(total.free, 1400);
  EXPECT_EQ(total.get_used(), 2600);
  EXPECT_EQ(total.user_free, 700);
  EXPECT_EQ(total.get_used_pct(), 65);
  EXPECT_EQ(total.get_free_pct(), 35);
}

// A bind mount lists the same source again: the filesystem is counted once.
TEST(CheckDiskMetricsTotal, CountsAFilesystemMountedTwiceOnce) {
  disk_free_check::disk_free total;
  ASSERT_TRUE(disk_free_check::metrics_total(
      {volume("/", "/dev/sda1", 1000, 400), volume("/srv/bind", "/dev/sda1", 1000, 400), volume("C:", "", 500, 100), volume("D:", "", 500, 100)}, total));
  EXPECT_EQ(total.total, 2000);
  EXPECT_EQ(total.free, 600);
}

namespace {
disk_free_check::disk_free mounted(disk_free_check::disk_free d, const unsigned long long fs_id) {
  d.fs_id = fs_id;
  return d;
}
}  // namespace

// Device-less mounts list a label for a source, and unrelated filesystems
// share it: two s3fs buckets are two filesystems, told apart by their id.
TEST(CheckDiskMetricsTotal, CountsEveryFilesystemBehindASharedSourceLabel) {
  disk_free_check::disk_free total;
  ASSERT_TRUE(disk_free_check::metrics_total({mounted(volume("/mnt/a", "s3fs", 1000, 400), 50), mounted(volume("/mnt/b", "s3fs", 3000, 1000), 51)}, total));
  EXPECT_EQ(total.total, 4000);
  // ... and with no id to go by, a label still does not merge them.
  ASSERT_TRUE(disk_free_check::metrics_total({volume("/mnt/a", "s3fs", 1000, 400), volume("/mnt/b", "s3fs", 3000, 1000)}, total));
  EXPECT_EQ(total.total, 4000);
}

// One filesystem mounted again is one filesystem: by its id (an NFS export or
// a tmpfs bound elsewhere) or by its block device (a btrfs subvolume, which
// has an id of its own).
TEST(CheckDiskMetricsTotal, CountsAFilesystemOnceByIdOrByBlockDevice) {
  disk_free_check::disk_free total;
  ASSERT_TRUE(
      disk_free_check::metrics_total({mounted(volume("/export", "nas:/export", 1000, 400), 60), mounted(volume("/srv/export", "nas:/export", 1000, 400), 60),
                                      mounted(volume("/", "/dev/sda2", 500, 100), 70), mounted(volume("/home", "/dev/sda2", 500, 100), 71)},
                                     total));
  EXPECT_EQ(total.total, 1500);
  EXPECT_EQ(total.free, 500);
}

// Every dataset of a ZFS pool reports the pool's free space as its own and a
// size of what it has used plus that. Ten datasets are not ten pools: what
// they have used adds up, the free space counts once.
TEST(CheckDiskMetricsTotal, AddsAPoolsDatasetsAsThePoolTheyShare) {
  auto dataset = [](const std::string &name, const std::string &source, const long long used, const long long pool_free, const unsigned long long fs_id) {
    disk_free_check::disk_free d = mounted(volume(name, source, used + pool_free, pool_free), fs_id);
    d.pool = source.substr(0, source.find('/'));
    return d;
  };
  disk_free_check::disk_free total;
  ASSERT_TRUE(disk_free_check::metrics_total(
      {dataset("/", "rpool/ROOT/pve-1", 100, 700, 1), dataset("/rpool/data", "rpool/data", 200, 700, 2),
       // A quota: this dataset sees less free space than the pool has.
       dataset("/rpool/quota", "rpool/quota", 0, 50, 3), dataset("/tank", "tank", 40, 60, 4), mounted(volume("/boot", "/dev/sda1", 10, 5), 5)},
      total));
  // rpool: 300 used + 700 free; tank: 40 + 60; /boot: 10.
  EXPECT_EQ(total.total, 1000 + 100 + 10);
  EXPECT_EQ(total.free, 700 + 60 + 5);
  EXPECT_EQ(total.get_used(), 300 + 40 + 5);
}

TEST(CheckDiskMetricsTotal, NoTotalOfNothingOrOverAVolumeNamedTotal) {
  disk_free_check::disk_free total;
  EXPECT_FALSE(disk_free_check::metrics_total({}, total));
  EXPECT_FALSE(disk_free_check::metrics_total({volume("/empty", "x", 0, 0)}, total));
  EXPECT_FALSE(disk_free_check::metrics_total({volume("/", "/dev/sda1", 1000, 400), volume("total", "/dev/sdb1", 1, 1)}, total));
}

TEST(CheckDiskMetricsTotal, TheTotalIsOneMoreSampleOfEachFamily) {
  const PB::Metrics::MetricsBundle top = sample_disk_bundle();
  const PB::Metrics::MetricsBundle &free = top.children(1);
  const std::vector<std::string> keys = keys_of(free);
  // After both volumes, and without the change windows a sum cannot have.
  EXPECT_EQ(std::vector<std::string>(keys.end() - 6, keys.end()),
            (std::vector<std::string>{"total.total", "total.free", "total.used", "total.user_free", "total.free_pct", "total.used_pct"}));
  const PB::Metrics::Metric &m = free.value(free.value_size() - 6);
  EXPECT_EQ(m.unit(), "bytes");
  ASSERT_EQ(m.dims_size(), 1);
  EXPECT_EQ(m.dims(0).key(), "drive");
  EXPECT_EQ(m.dims(0).value(), "total");
  EXPECT_DOUBLE_EQ(m.gauge_value().value(), 4000);
}

TEST(CheckDiskMetricsLevels, SummaryKeepsTheTotalsAndIsASubsetOfFull) {
  const PB::Metrics::MetricsBundle full = sample_disk_bundle();
  PB::Metrics::MetricsBundle summary = full;
  nscapi::metrics_level::apply(nscapi::metrics_level::policy(nscapi::metrics_level::level::summary), &summary, kSummarisable);
  ASSERT_EQ(summary.children_size(), 2);
  const std::vector<std::string> io = keys_of(summary.children(0));
  EXPECT_EQ(io.size(), 12u);
  for (const std::string &k : io) EXPECT_EQ(k.compare(0, 7, "_Total."), 0) << k;
  EXPECT_EQ(keys_of(summary.children(1)),
            (std::vector<std::string>{"total.total", "total.free", "total.used", "total.user_free", "total.free_pct", "total.used_pct"}));
  for (int i = 0; i < 2; ++i) {
    const std::vector<std::string> all = keys_of(full.children(i));
    for (const std::string &k : keys_of(summary.children(i))) EXPECT_NE(std::find(all.begin(), all.end(), k), all.end()) << k;
  }
}

TEST(CheckDiskMetricsLevels, OffDropsOneSectionAndFullChangesNothing) {
  const PB::Metrics::MetricsBundle full = sample_disk_bundle();
  PB::Metrics::MetricsBundle untouched = full;
  nscapi::metrics_level::apply(nscapi::metrics_level::policy(), &untouched, kSummarisable);
  EXPECT_EQ(untouched.SerializeAsString(), full.SerializeAsString());

  PB::Metrics::MetricsBundle no_io = full;
  nscapi::metrics_level::apply(nscapi::metrics_level::policy(nscapi::metrics_level::level::full, {{"io", nscapi::metrics_level::level::off}}), &no_io,
                               kSummarisable);
  ASSERT_EQ(no_io.children_size(), 1);
  EXPECT_EQ(no_io.children(0).key(), "free");
}

// ============================================================================
// Facts
// ============================================================================

namespace {
const PB::Facts::FactSet *find_fact_set(const PB::Facts::FactsMessage &message, const std::string &id) {
  if (message.payload_size() == 0) return nullptr;
  for (const PB::Facts::FactSet &set : message.payload(0).sets()) {
    if (set.id() == id) return &set;
  }
  return nullptr;
}

std::string string_field(const PB::Facts::Object &object, const std::string &key) {
  for (const PB::Facts::Field &field : object.fields()) {
    if (field.key() == key && field.value().kind_case() == PB::Facts::Value::kStringValue) return field.value().string_value();
  }
  return "";
}
}  // namespace

TEST_F(CheckDiskModule, FetchFactsProducesNothingUntilEnabled) {
  // The default: an inventory is opt-in, so a module that was merely loaded
  // returns no set - and the core reads that as "not produced here".
  ASSERT_TRUE(load());
  nscapi::facts::response response;
  module_.fetchFacts(nscapi::facts::request(""), response);
  EXPECT_EQ(response.to_message().payload(0).sets_size(), 0);
}

TEST_F(CheckDiskModule, FetchFactsNamesEveryVolumeTheWayCheckDrivesizeDoes) {
  core().set_setting("storage.volumes", "true");
  ASSERT_TRUE(load());
  nscapi::facts::response response;
  module_.fetchFacts(nscapi::facts::request(""), response);

  const PB::Facts::FactsMessage message = response.to_message();
  const PB::Facts::FactSet *storage = find_fact_set(message, "storage");
  ASSERT_NE(storage, nullptr);
  EXPECT_TRUE(storage->error().empty()) << storage->error();
  ASSERT_EQ(storage->facts().fields_size(), 1);
  const PB::Facts::Field &volumes = storage->facts().fields(0);
  EXPECT_EQ(volumes.key(), "volumes");
  ASSERT_TRUE(volumes.value().has_list_value());

  std::vector<std::string> ids;
  for (const PB::Facts::Value &record : volumes.value().list_value().values()) {
    ASSERT_TRUE(record.has_object_value());
    const std::string id = string_field(record.object_value(), "id");
    EXPECT_FALSE(id.empty());
    EXPECT_FALSE(string_field(record.object_value(), "type").empty()) << id;
    ids.push_back(id);
  }

  // The convention "context on failure" will hang on: a record's id is the
  // `drive` keyword check_drivesize reports for the same volume, so a failing
  // check can find its record without a lookup table.
  PB::Commands::QueryResponseMessage::Response check;
  module_.check_drivesize(make_request("check_drivesize", {"drive=*", "warning=none", "critical=none", "empty-state=ok", "filter=none", "top-syntax=${list}",
                                                           "detail-syntax=%(drive)", "perf-config=*(ignored:true)"}),
                          &check);
  std::string expected;
  for (const std::string &id : ids) {
    if (!expected.empty()) expected += ", ";
    expected += id;
  }
  // A container build may see only overlay and pseudo filesystems, which both
  // sides skip; check_drivesize then answers with its empty-state message.
  EXPECT_EQ(join_lines(check), ids.empty() ? std::string("OK: No drives found") : expected);
}
