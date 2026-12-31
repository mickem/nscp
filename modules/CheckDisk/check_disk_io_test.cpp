// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <boost/thread/thread.hpp>
#include <cstdio>
#include <cstdlib>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <vector>

#ifdef WIN32
#include <io.h>
#include <objbase.h>
#endif

#include "check_disk_io.hpp"

// Provide the NSCAPI singleton so modern_filter.cpp can link.
// The core_wrapper is constructed with null function pointers, which means
// all log calls are harmless no-ops.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

// ============================================================================
// Shutdown contract: a stop that is already pending makes fetch() bail out
// before touching WMI, storing nothing and surfacing the portable stop marker
// rather than an error (#1504).
// ============================================================================

TEST(DiskIo, FetchWithSignalledStopThrowsStopRequestedAndStoresNothing) {
  threads::stop_signal stop;
  std::string error;
  ASSERT_TRUE(stop.create(error)) << error;
  stop.signal();

  disk_io_check::disk_io_data data;
  EXPECT_THROW(data.fetch(&stop), threads::stop_requested);
  EXPECT_FALSE(data.stored_data());
  EXPECT_TRUE(data.get().empty());
}

TEST(DiskIo, FetchWithUnsignalledStopIsNotAnAbort) {
  threads::stop_signal stop;
  std::string error;
  ASSERT_TRUE(stop.create(error)) << error;

  disk_io_check::disk_io_data data;
  // Live WMI: on a host where the PerfDisk classes exist this collects, and
  // where they do not it reports the failure the usual way. Either way the
  // one thing it must not do is claim a stop was requested.
  try {
    data.fetch(&stop);
  } catch (const threads::stop_requested &) {
    FAIL() << "fetch reported an abort with the stop signal unsignalled";
  } catch (const std::exception &) {
    // provider failure: acceptable here
  }
}

// ============================================================================
// disk_io struct tests
// ============================================================================

TEST(DiskIo, DefaultConstruction) {
  disk_io_check::disk_io d;
  EXPECT_EQ(d.name, "");
  EXPECT_EQ(d.read_bytes_per_sec, 0);
  EXPECT_EQ(d.write_bytes_per_sec, 0);
  EXPECT_EQ(d.reads_per_sec, 0);
  EXPECT_EQ(d.writes_per_sec, 0);
  EXPECT_EQ(d.queue_length, 0);
  EXPECT_EQ(d.percent_disk_time, 0);
  EXPECT_EQ(d.percent_idle_time, 0);
  EXPECT_EQ(d.split_io_per_sec, 0);
  EXPECT_EQ(d.read_latency, 0.0);
  EXPECT_EQ(d.write_latency, 0.0);
  EXPECT_EQ(d.total_latency, 0.0);
  EXPECT_EQ(d.avg_queue_length, 0.0);
}

TEST(DiskIo, AverageQueueLengthIsQueueTimeOverWallTime) {
  // 100 ns ticks (Windows): 0.7 requests outstanding on average over 1 s.
  EXPECT_DOUBLE_EQ(0.7, disk_io_check::average_queue_length(7000000ull, 10000000ull));
  // Milliseconds (Linux weighted I/O time): 3 requests waiting for 2 s.
  EXPECT_DOUBLE_EQ(3.0, disk_io_check::average_queue_length(6000ull, 2000ull));
  EXPECT_DOUBLE_EQ(0.0, disk_io_check::average_queue_length(0ull, 1000ull));
  // No time passed: nothing to average over.
  EXPECT_DOUBLE_EQ(0.0, disk_io_check::average_queue_length(500ull, 0ull));
}

TEST(DiskIo, BuildMetricsPublishesTheAverageQueueLengthUnitless) {
  disk_io_check::disk_io d;
  d.name = "C:";
  d.avg_queue_length = 0.7;
  PB::Metrics::MetricsBundle bundle;
  d.build_metrics(&bundle);
  const PB::Metrics::Metric *avg = nullptr;
  for (const PB::Metrics::Metric &m : bundle.value()) {
    if (m.key() == "C:.avg_queue_length") avg = &m;
  }
  ASSERT_NE(avg, nullptr);
  EXPECT_TRUE(avg->has_gauge_value());
  EXPECT_DOUBLE_EQ(0.7, avg->gauge_value().value());
  EXPECT_EQ("", avg->unit());
  EXPECT_FALSE(avg->desc().empty());
}

TEST(DiskIo, Accessors) {
  disk_io_check::disk_io d;
  d.name = "C:";
  d.read_bytes_per_sec = 1000;
  d.write_bytes_per_sec = 2000;
  d.reads_per_sec = 10;
  d.writes_per_sec = 20;
  d.queue_length = 3;
  d.percent_disk_time = 45;
  d.percent_idle_time = 55;
  d.split_io_per_sec = 5;
  d.read_latency = 4.5;
  d.write_latency = 8.25;
  d.total_latency = 6.5;

  EXPECT_EQ(d.get_name(), "C:");
  EXPECT_EQ(d.get_read_bytes_per_sec(), 1000);
  EXPECT_EQ(d.get_write_bytes_per_sec(), 2000);
  EXPECT_EQ(d.get_reads_per_sec(), 10);
  EXPECT_EQ(d.get_writes_per_sec(), 20);
  EXPECT_EQ(d.get_queue_length(), 3);
  EXPECT_EQ(d.get_percent_disk_time(), 45);
  EXPECT_EQ(d.get_percent_idle_time(), 55);
  EXPECT_EQ(d.get_split_io_per_sec(), 5);
  EXPECT_DOUBLE_EQ(d.get_read_latency(), 4.5);
  EXPECT_DOUBLE_EQ(d.get_write_latency(), 8.25);
  EXPECT_DOUBLE_EQ(d.get_total_latency(), 6.5);
}

TEST(DiskIo, ComputedTotalBytesPerSec) {
  disk_io_check::disk_io d;
  d.read_bytes_per_sec = 1000;
  d.write_bytes_per_sec = 2000;
  EXPECT_EQ(d.get_total_bytes_per_sec(), 3000);
}

TEST(DiskIo, ComputedTotalBytesPerSecZero) {
  disk_io_check::disk_io d;
  EXPECT_EQ(d.get_total_bytes_per_sec(), 0);
}

TEST(DiskIo, ComputedIops) {
  disk_io_check::disk_io d;
  d.reads_per_sec = 100;
  d.writes_per_sec = 200;
  EXPECT_EQ(d.get_iops(), 300);
}

TEST(DiskIo, ComputedIopsZero) {
  const disk_io_check::disk_io d;
  EXPECT_EQ(d.get_iops(), 0);
}

TEST(DiskIo, ShowReturnsName) {
  disk_io_check::disk_io d;
  d.name = "D:";
  EXPECT_EQ(d.show(), "D:");
}

TEST(DiskIo, CopyConstruction) {
  disk_io_check::disk_io d;
  d.name = "C:";
  d.read_bytes_per_sec = 500;
  d.write_bytes_per_sec = 600;
  d.reads_per_sec = 10;
  d.writes_per_sec = 20;
  d.queue_length = 2;
  d.percent_disk_time = 50;
  d.percent_idle_time = 50;
  d.split_io_per_sec = 3;
  d.read_latency = 1.5;
  d.write_latency = 2.5;
  d.total_latency = 2.0;

  const disk_io_check::disk_io copy(d);
  EXPECT_EQ(copy.name, "C:");
  EXPECT_EQ(copy.read_bytes_per_sec, 500);
  EXPECT_EQ(copy.write_bytes_per_sec, 600);
  EXPECT_EQ(copy.reads_per_sec, 10);
  EXPECT_EQ(copy.writes_per_sec, 20);
  EXPECT_EQ(copy.queue_length, 2);
  EXPECT_EQ(copy.percent_disk_time, 50);
  EXPECT_EQ(copy.percent_idle_time, 50);
  EXPECT_EQ(copy.split_io_per_sec, 3);
  EXPECT_DOUBLE_EQ(copy.read_latency, 1.5);
  EXPECT_DOUBLE_EQ(copy.write_latency, 2.5);
  EXPECT_DOUBLE_EQ(copy.total_latency, 2.0);
}

TEST(DiskIo, Assignment) {
  disk_io_check::disk_io d;
  d.name = "E:";
  d.read_bytes_per_sec = 999;

  disk_io_check::disk_io other;
  other = d;
  EXPECT_EQ(other.name, "E:");
  EXPECT_EQ(other.read_bytes_per_sec, 999);
}

TEST(DiskIo, BuildMetrics) {
  disk_io_check::disk_io d;
  d.name = "C:";
  d.read_bytes_per_sec = 1000;
  d.write_bytes_per_sec = 2000;
  d.reads_per_sec = 10;
  d.writes_per_sec = 20;
  d.queue_length = 3;
  d.percent_disk_time = 45;
  d.percent_idle_time = 55;
  d.split_io_per_sec = 5;

  PB::Metrics::MetricsBundle section;
  d.build_metrics(&section);

  EXPECT_EQ(section.value_size(), 12);
}

// ============================================================================
// disk_free struct tests
// ============================================================================

TEST(DiskFree, DefaultConstruction) {
  const disk_free_check::disk_free d;
  EXPECT_EQ(d.name, "");
  EXPECT_EQ(d.total, 0);
  EXPECT_EQ(d.free, 0);
  EXPECT_EQ(d.user_free, 0);
}

TEST(DiskFree, Accessors) {
  disk_free_check::disk_free d;
  d.name = "C:";
  d.total = 100000;
  d.free = 40000;
  d.user_free = 35000;

  EXPECT_EQ(d.get_name(), "C:");
  EXPECT_EQ(d.get_total(), 100000);
  EXPECT_EQ(d.get_free(), 40000);
  EXPECT_EQ(d.get_user_free(), 35000);
}

TEST(DiskFree, ComputedUsed) {
  disk_free_check::disk_free d;
  d.total = 100000;
  d.free = 40000;
  EXPECT_EQ(d.get_used(), 60000);
}

TEST(DiskFree, ComputedUsedWhenEmpty) {
  disk_free_check::disk_free d;
  EXPECT_EQ(d.get_used(), 0);
}

TEST(DiskFree, ComputedFreePct) {
  disk_free_check::disk_free d;
  d.total = 100;
  d.free = 40;
  EXPECT_EQ(d.get_free_pct(), 40);
}

TEST(DiskFree, ComputedUsedPct) {
  disk_free_check::disk_free d;
  d.total = 100;
  d.free = 40;
  EXPECT_EQ(d.get_used_pct(), 60);
}

TEST(DiskFree, PctWhenTotalZero) {
  disk_free_check::disk_free d;
  d.total = 0;
  d.free = 0;
  EXPECT_EQ(d.get_free_pct(), 0);
  EXPECT_EQ(d.get_used_pct(), 0);
}

TEST(DiskFree, PctRoundsDown) {
  disk_free_check::disk_free d;
  d.total = 3;
  d.free = 1;
  // 1 * 100 / 3 = 33 (integer division)
  EXPECT_EQ(d.get_free_pct(), 33);
  // (3 - 1) * 100 / 3 = 66
  EXPECT_EQ(d.get_used_pct(), 66);
}

TEST(DiskFree, ShowReturnsName) {
  disk_free_check::disk_free d;
  d.name = "D:";
  EXPECT_EQ(d.show(), "D:");
}

TEST(DiskFree, CopyConstruction) {
  disk_free_check::disk_free d;
  d.name = "C:";
  d.total = 500000;
  d.free = 200000;
  d.user_free = 180000;

  disk_free_check::disk_free copy(d);
  EXPECT_EQ(copy.name, "C:");
  EXPECT_EQ(copy.total, 500000);
  EXPECT_EQ(copy.free, 200000);
  EXPECT_EQ(copy.user_free, 180000);
}

TEST(DiskFree, Assignment) {
  disk_free_check::disk_free d;
  d.name = "F:";
  d.total = 999;
  d.free = 111;
  d.user_free = 100;

  disk_free_check::disk_free other;
  other = d;
  EXPECT_EQ(other.name, "F:");
  EXPECT_EQ(other.total, 999);
  EXPECT_EQ(other.free, 111);
  EXPECT_EQ(other.user_free, 100);
}

TEST(DiskFree, BuildMetrics) {
  disk_free_check::disk_free d;
  d.name = "C:";
  d.total = 100000;
  d.free = 40000;
  d.user_free = 35000;

  PB::Metrics::MetricsBundle section;
  d.build_metrics(&section);

  // Should produce 6 metrics: total, free, used, user_free, free_pct, used_pct
  EXPECT_EQ(section.value_size(), 6);
}

TEST(DiskFree, FullDisk) {
  disk_free_check::disk_free d;
  d.name = "Z:";
  d.total = 1000000;
  d.free = 0;
  d.user_free = 0;

  EXPECT_EQ(d.get_used(), 1000000);
  EXPECT_EQ(d.get_free_pct(), 0);
  EXPECT_EQ(d.get_used_pct(), 100);
}

TEST(DiskFree, EmptyDisk) {
  disk_free_check::disk_free d;
  d.name = "Z:";
  d.total = 1000000;
  d.free = 1000000;
  d.user_free = 1000000;

  EXPECT_EQ(d.get_used(), 0);
  EXPECT_EQ(d.get_free_pct(), 100);
  EXPECT_EQ(d.get_used_pct(), 0);
}

// ============================================================================
// disk_io_data thread-safety tests (require COM for WMI)
// ============================================================================

class DiskIoDataTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    com_initialized_ = SUCCEEDED(hr) || hr == S_FALSE;
    CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL);
  }

  static void TearDownTestSuite() {
    if (com_initialized_) {
      CoUninitialize();
    }
  }

  static bool com_initialized_;
};

bool DiskIoDataTest::com_initialized_ = false;

TEST(DiskIoData, GetReturnsEmptyBeforeFetch) {
  disk_io_check::disk_io_data data;
  const auto result = data.get();
  EXPECT_TRUE(result.empty());
}

TEST_F(DiskIoDataTest, FetchPopulatesData) {
  disk_io_check::disk_io_data data;
  // fetch() queries live WMI - should not throw on a normal Windows system
  EXPECT_NO_THROW(data.fetch());
  const auto result = data.get();
  // Every Windows system has at least one logical disk
  EXPECT_FALSE(result.empty());
}

TEST_F(DiskIoDataTest, FetchedDataHasNames) {
  disk_io_check::disk_io_data data;
  data.fetch();
  for (const auto &d : data.get()) {
    EXPECT_FALSE(d.name.empty());
  }
}

TEST_F(DiskIoDataTest, LatencyIsComputedBetweenFetches) {
  disk_io_check::disk_io_data data;
  data.fetch();
  // The first sample only seeds the previous-counter state.
  for (const auto &d : data.get()) {
    EXPECT_EQ(d.read_latency, 0.0);
    EXPECT_EQ(d.write_latency, 0.0);
    EXPECT_EQ(d.total_latency, 0.0);
  }
  // Generate some real disk I/O so the second sample has a non-zero delta.
  const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "\\nscp_disk_io_latency_test.tmp";
  // The write has to reach the disk inside the sample window. Flushing the
  // stream only hands it to the file cache, where the lazy writer may sit on
  // it past the second fetch and leave every disk with a zero delta; _commit()
  // is FlushFileBuffers() and waits for the device.
  {
    FILE *f = std::fopen(path.c_str(), "wb");
    ASSERT_NE(f, nullptr) << path;
    const std::vector<char> block(1024 * 1024, 'x');
    for (int i = 0; i < 16; ++i) std::fwrite(block.data(), 1, block.size(), f);
    std::fflush(f);
    _commit(_fileno(f));
    std::fclose(f);
  }
  boost::this_thread::sleep(boost::posix_time::milliseconds(1100));
  data.fetch();
  std::remove(path.c_str());

  bool any_activity = false;
  for (const auto &d : data.get()) {
    // Latency is an average over the interval: non-negative and sane (a bound
    // generous enough for a slow CI disk but catching unit mistakes such as
    // reporting seconds-since-boot or raw ticks).
    EXPECT_GE(d.read_latency, 0.0);
    EXPECT_GE(d.write_latency, 0.0);
    EXPECT_GE(d.total_latency, 0.0);
    EXPECT_LT(d.read_latency, 60000.0);
    EXPECT_LT(d.write_latency, 60000.0);
    EXPECT_LT(d.total_latency, 60000.0);
    if (d.total_latency > 0.0) any_activity = true;
  }
  // The write above must have produced I/O on at least one disk.
  EXPECT_TRUE(any_activity);
}

// ============================================================================
// disk_free_data thread-safety tests
// ============================================================================

TEST(DiskFreeData, GetReturnsEmptyBeforeFetch) {
  disk_free_check::disk_free_data data;
  const auto result = data.get();
  EXPECT_TRUE(result.empty());
}

TEST(DiskFreeData, FetchPopulatesData) {
  disk_free_check::disk_free_data data;
  bool fetched = false;
  EXPECT_NO_THROW(fetched = data.fetch());
  // fetch() reports whether it actually enumerated anything: the trend
  // collector must not timestamp a stale snapshot as a fresh sample.
  EXPECT_TRUE(fetched);
  auto result = data.get();
  EXPECT_FALSE(result.empty());
}

TEST(DiskFreeData, FetchedDrivesHavePositiveTotal) {
  disk_free_check::disk_free_data data;
  data.fetch();
  for (const auto &d : data.get()) {
    EXPECT_FALSE(d.name.empty());
    EXPECT_GT(d.total, 0);
    EXPECT_GE(d.free, 0);
    EXPECT_LE(d.free, d.total);
    EXPECT_GE(d.user_free, 0);
  }
}

TEST(DiskFreeData, FetchedDriveNameHasNoTrailingBackslash) {
  disk_free_check::disk_free_data data;
  data.fetch();
  for (const auto &d : data.get()) {
    EXPECT_NE(d.name.back(), '\\');
  }
}

// ============================================================================
// Large value edge cases
// ============================================================================

TEST(DiskIo, LargeValues) {
  disk_io_check::disk_io d;
  d.read_bytes_per_sec = 5000000000LL;   // 5 GB/s
  d.write_bytes_per_sec = 3000000000LL;  // 3 GB/s
  d.reads_per_sec = 500000;
  d.writes_per_sec = 300000;

  EXPECT_EQ(d.get_total_bytes_per_sec(), 8000000000LL);
  EXPECT_EQ(d.get_iops(), 800000);
}

TEST(DiskFree, LargeValues) {
  disk_free_check::disk_free d;
  d.total = 4000000000000LL;  // 4 TB
  d.free = 1000000000000LL;   // 1 TB
  d.user_free = 900000000000LL;

  EXPECT_EQ(d.get_used(), 3000000000000LL);
  EXPECT_EQ(d.get_free_pct(), 25);
  EXPECT_EQ(d.get_used_pct(), 75);
}

// ============================================================================
// Metrics metadata: what a scraper is told about these values beyond the
// number. A metric with no help is an anonymous series on somebody's
// Prometheus, and a byte count typed without its unit reads as a bare number.
// ============================================================================

namespace {

const PB::Metrics::Metric *metric_named(const PB::Metrics::MetricsBundle &bundle, const std::string &key) {
  for (const PB::Metrics::Metric &m : bundle.value()) {
    if (m.key() == key) return &m;
  }
  return nullptr;
}

}  // namespace

TEST(DiskFree, BuildMetricsDescribesEveryValue) {
  disk_free_check::disk_free d;
  d.name = "C:";
  d.total = 4000000000000LL;
  d.free = 1000000000000LL;
  d.user_free = 1000000000000LL;

  PB::Metrics::MetricsBundle bundle;
  d.build_metrics(&bundle);

  ASSERT_EQ(bundle.value_size(), 6);
  for (const PB::Metrics::Metric &m : bundle.value()) {
    EXPECT_FALSE(m.desc().empty()) << "no help text for " << m.key();
  }
  const PB::Metrics::Metric *total = metric_named(bundle, "C:.total");
  ASSERT_NE(total, nullptr);
  EXPECT_EQ(total->unit(), "bytes");
  EXPECT_TRUE(total->has_gauge_value());
  EXPECT_EQ(total->gauge_value().value(), 4000000000000.0);
  // A share says it is a percentage, which is what puts a % behind it in the
  // web UI. The key already says `_pct`, and the OpenMetrics renderer leaves
  // such a name alone, so the unit does not move the family it shipped under.
  for (const char *key : {"C:.used_pct", "C:.free_pct"}) {
    const PB::Metrics::Metric *share = metric_named(bundle, key);
    ASSERT_NE(share, nullptr) << key;
    EXPECT_EQ(share->unit(), "percent") << key;
  }
  // No history handed over: no change values at all, not zeros.
  EXPECT_EQ(metric_named(bundle, "C:.used_change_1h"), nullptr);
  EXPECT_EQ(metric_named(bundle, "C:.used_change_24h"), nullptr);
}

TEST(DiskFree, BuildMetricsPublishesOnlyTheChangesThatExist) {
  disk_free_check::disk_free d;
  d.name = "C:";
  d.total = 4000;
  d.free = 1000;

  used_history::changes hour_only;
  hour_only.change_1h = -512;
  PB::Metrics::MetricsBundle bundle;
  d.build_metrics(&bundle, &hour_only);
  ASSERT_EQ(bundle.value_size(), 7);
  const PB::Metrics::Metric *hour = metric_named(bundle, "C:.used_change_1h");
  ASSERT_NE(hour, nullptr);
  // A gauge in bytes: space is freed as well as used.
  EXPECT_TRUE(hour->has_gauge_value());
  EXPECT_EQ(hour->gauge_value().value(), -512.0);
  EXPECT_EQ(hour->unit(), "bytes");
  EXPECT_FALSE(hour->desc().empty());
  // The same instance and label as the volume's other metrics.
  const PB::Metrics::Metric *total = metric_named(bundle, "C:.total");
  ASSERT_NE(total, nullptr);
  EXPECT_EQ(hour->alias(), "used_change_1h");
  ASSERT_EQ(hour->dims_size(), total->dims_size());
  for (int i = 0; i < hour->dims_size(); ++i) EXPECT_EQ(hour->dims(i).SerializeAsString(), total->dims(i).SerializeAsString());
  EXPECT_EQ(metric_named(bundle, "C:.used_change_24h"), nullptr);

  used_history::changes both;
  both.change_1h = 0;
  both.change_24h = 1 << 20;
  PB::Metrics::MetricsBundle full;
  d.build_metrics(&full, &both);
  ASSERT_EQ(full.value_size(), 8);
  // Not growing is a value, and it is published.
  ASSERT_NE(metric_named(full, "C:.used_change_1h"), nullptr);
  EXPECT_EQ(metric_named(full, "C:.used_change_1h")->gauge_value().value(), 0.0);
  ASSERT_NE(metric_named(full, "C:.used_change_24h"), nullptr);
  EXPECT_EQ(metric_named(full, "C:.used_change_24h")->gauge_value().value(), 1048576.0);
}

TEST(DiskIo, BuildMetricsDescribesEveryValueAndOnlyUnitsTheLatencies) {
  disk_io_check::disk_io d;
  d.name = "sda";
  d.read_bytes_per_sec = 1024;
  d.read_latency = 2.5;

  PB::Metrics::MetricsBundle bundle;
  d.build_metrics(&bundle);

  ASSERT_EQ(bundle.value_size(), 12);
  for (const PB::Metrics::Metric &m : bundle.value()) {
    EXPECT_FALSE(m.desc().empty()) << "no help text for " << m.key();
  }
  const PB::Metrics::Metric *latency = metric_named(bundle, "sda.read_latency");
  ASSERT_NE(latency, nullptr);
  EXPECT_EQ(latency->unit(), "milliseconds");
  // A per-second rate takes no unit: `bytes` would claim the sample is a byte
  // count, and the endpoint would suffix the metric name to match.
  const PB::Metrics::Metric *rate = metric_named(bundle, "sda.read_bytes_per_sec");
  ASSERT_NE(rate, nullptr);
  EXPECT_EQ(rate->unit(), "");
}

TEST(DiskIo, BuildMetricsPublishesTheTotalsAsCounters) {
  disk_io_check::disk_io d;
  d.name = "sda";
  disk_io_check::disk_io::totals t;
  t.read_bytes = 6000000000LL;
  t.writes = 12;
  t.write_ms = 34;
  d.since_boot = t;
  PB::Metrics::MetricsBundle bundle;
  d.build_metrics(&bundle);
  // Six counters: nothing says how long the disk was busy.
  ASSERT_EQ(bundle.value_size(), 18);
  const PB::Metrics::Metric *read = metric_named(bundle, "sda.read_bytes");
  ASSERT_NE(read, nullptr);
  ASSERT_TRUE(read->has_counter_value());
  EXPECT_DOUBLE_EQ(read->counter_value().value(), 6000000000.0);
  EXPECT_EQ(read->unit(), "bytes");
  EXPECT_DOUBLE_EQ(metric_named(bundle, "sda.writes")->counter_value().value(), 12);
  EXPECT_EQ(metric_named(bundle, "sda.writes")->unit(), "");
  EXPECT_DOUBLE_EQ(metric_named(bundle, "sda.write_time")->counter_value().value(), 34);
  EXPECT_EQ(metric_named(bundle, "sda.write_time")->unit(), "milliseconds");

  t.busy_ms = 56;
  d.since_boot = t;
  PB::Metrics::MetricsBundle busy;
  d.build_metrics(&busy);
  ASSERT_NE(metric_named(busy, "sda.busy_time"), nullptr);
  EXPECT_DOUBLE_EQ(metric_named(busy, "sda.busy_time")->counter_value().value(), 56);

  // A sum falls when a disk is detached, which reads as a restart.
  d.name = "_Total";
  PB::Metrics::MetricsBundle sum;
  d.build_metrics(&sum);
  EXPECT_EQ(sum.value_size(), 12);
}
