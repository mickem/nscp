// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// check_disk_io command-level tests: performance-data labels and the byte
// formatting functions (#1392). Built into both the Windows and the Unix test
// binary - the check itself is platform-neutral, only the fetch is not - so
// neither the singleton nor any platform data source is defined here.

#include <gtest/gtest.h>

#include <algorithm>
#include <set>
#include <string>
#include <vector>
#include <win/wmi/raw_counter.hpp>

#include "check_disk_io.hpp"

namespace {
disk_io_check::disks_type one_disk() {
  disk_io_check::disks_type disks;
  disk_io_check::disk_io d;
  d.name = "C:";
  d.percent_disk_time = 10;
  d.queue_length = 3;
  d.reads_per_sec = 54;
  d.writes_per_sec = 15;
  d.read_bytes_per_sec = 21967407;
  d.write_bytes_per_sec = 640073;
  disks.push_back(d);
  return disks;
}

PB::Common::ResultCode run_io_check(const std::vector<std::string> &args, PB::Commands::QueryResponseMessage::Response &response,
                                    const disk_io_check::disks_type &disks = one_disk()) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_disk_io");
  for (const std::string &a : args) request.add_arguments(a);
  disk_io_check::check::check_disk_io(request, &response, disks);
  return response.result();
}

std::vector<std::string> perf_aliases(const PB::Commands::QueryResponseMessage::Response &r) {
  std::vector<std::string> out;
  for (int i = 0; i < r.lines_size(); ++i) {
    for (int j = 0; j < r.lines(i).perf_size(); ++j) out.push_back(r.lines(i).perf(j).alias());
  }
  return out;
}

bool has_perf(const PB::Commands::QueryResponseMessage::Response &r, const std::string &alias) {
  const std::vector<std::string> aliases = perf_aliases(r);
  return std::find(aliases.begin(), aliases.end(), alias) != aliases.end();
}

std::string all_messages(const PB::Commands::QueryResponseMessage::Response &r) {
  std::string out;
  for (int i = 0; i < r.lines_size(); ++i) {
    if (!out.empty()) out += "\n";
    out += r.lines(i).message();
  }
  return out;
}
}  // namespace

// ============================================================================
// Performance data labels
//
// queue_length and percent_disk_time used to register their generator with
// neither prefix nor suffix, so both were emitted as the bare perf-syntax
// alias and a store that keys by label kept only one of them. The primary
// metric keeps that bare alias; everything else names itself.
// ============================================================================

TEST(CheckDiskIo, SecondaryKeywordsCarryTheirOwnPerfLabel) {
  PB::Commands::QueryResponseMessage::Response response;
  // The thresholds are spelled out: which keyword the defaults are on is the
  // platform's choice (default_load_thresholds()), and this is about labels.
  run_io_check({"filter=none", "warning=percent_disk_time > 80", "critical=percent_disk_time > 95", "perf-config=extra(queue_length)"}, response);

  // percent_disk_time is the primary metric and keeps the bare drive name;
  // queue_length adds its own rather than landing on the same label.
  EXPECT_TRUE(has_perf(response, "C:")) << all_messages(response);
  EXPECT_TRUE(has_perf(response, "C:_queue_length"));
}

TEST(CheckDiskIo, CoReferencedKeywordsGetDistinctLabels) {
  PB::Commands::QueryResponseMessage::Response response;
  run_io_check({"filter=none", "warning=queue_length > 100 or percent_disk_time > 100 or iops > 10000", "critical=none"}, response);

  const std::vector<std::string> aliases = perf_aliases(response);
  ASSERT_EQ(aliases.size(), 3u) << all_messages(response);
  const std::set<std::string> unique(aliases.begin(), aliases.end());
  EXPECT_EQ(unique.size(), aliases.size());
}

TEST(CheckDiskIo, PerfConfigOverridesTheLabel) {
  // Both halves of the name stay configurable per keyword.
  PB::Commands::QueryResponseMessage::Response response;
  run_io_check({"filter=none", "warning=percent_disk_time > 80", "critical=percent_disk_time > 95", "perf-config=percent_disk_time(suffix:_busy)"},
               response);

  EXPECT_TRUE(has_perf(response, "C:_busy")) << all_messages(response);
  EXPECT_FALSE(has_perf(response, "C:"));
}

// ============================================================================
// Byte formatting (the filter grammar has no arithmetic of its own)
// ============================================================================

TEST(CheckDiskIo, FormatBytesRendersByteRatesReadably) {
  PB::Commands::QueryResponseMessage::Response response;
  run_io_check({"filter=none", "detail-syntax=%(name) read=%(format_bytes(read_bytes_per_sec))/s"}, response);

  const std::string message = all_messages(response);
  EXPECT_NE(message.find("read=20.95MB/s"), std::string::npos) << message;
}

TEST(CheckDiskIo, FormatBytesAcceptsAnExplicitUnit) {
  PB::Commands::QueryResponseMessage::Response response;
  run_io_check({"filter=none", "detail-syntax=%(format_bytes(total_bytes_per_sec, 'KB'))"}, response);

  const std::string message = all_messages(response);
  EXPECT_NE(message.find("22077.6"), std::string::npos) << message;
}

TEST(CheckDiskIo, ConvertBytesDrivesNumericThresholds) {
  PB::Commands::QueryResponseMessage::Response response;
  // ~20.9MB/s read: warn above 10MB/s, and confirm it stays OK above 100MB/s
  // (a string comparison would order "20.9" above "100").
  run_io_check({"filter=none", "warning=convert_bytes(read_bytes_per_sec, 'MB') > 10"}, response);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::WARNING) << all_messages(response);

  PB::Commands::QueryResponseMessage::Response quiet;
  run_io_check({"filter=none", "warning=convert_bytes(read_bytes_per_sec, 'MB') > 100"}, quiet);
  EXPECT_EQ(quiet.result(), PB::Common::ResultCode::OK) << all_messages(quiet);
}

TEST(CheckDiskIo, ScaleDrivesNumericThresholds) {
  PB::Commands::QueryResponseMessage::Response response;
  run_io_check({"filter=none", "warning=scale(read_bytes_per_sec, 1000000) > 20"}, response);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::WARNING) << all_messages(response);
}

// ============================================================================
// Fetch status
//
// The collector counts failed fetches, so fetch() has to report whether it
// collected anything rather than returning silently.
// ============================================================================

TEST(DiskIoData, FetchReportsWhetherItCollected) {
  disk_io_check::disk_io_data data;
  bool fetched = false;
  try {
    fetched = data.fetch();
  } catch (const std::exception &) {
    // The Windows fetch queries WMI, which needs COM initialised on the
    // calling thread (DiskIoDataTest does that for the tests that want live
    // data) and can fail outright in a build container. It reports that by
    // throwing; either nothing was collected, or the rates were stored before
    // a latency error was raised. Both keep the flag and the snapshot in
    // agreement, which is what the collector relies on.
    EXPECT_EQ(data.stored_data(), !data.get().empty());
    return;
  }
  // A fetch that reported success stored a snapshot; one that reported
  // "nothing collected" never claims it did.
  EXPECT_EQ(data.stored_data(), fetched);
}

TEST(DiskIoData, StoredDataTracksTheLastSet) {
  disk_io_check::disk_io_data data;
  EXPECT_FALSE(data.stored_data());
  disk_io_check::disks_type disks;
  disk_io_check::disk_io d;
  d.name = "sda";
  disks.push_back(d);
  data.set(disks);
  // set() is what a partial (latency-only) failure calls before raising its
  // error; the collector reads this to tell that apart from a dead source.
  EXPECT_TRUE(data.stored_data());
}

// ============================================================================
// Totals since boot
// ============================================================================

TEST(CheckDiskIoTotals, AreKeywordsWithTheirOwnPerfdata) {
  disk_io_check::disks_type disks = one_disk();
  disk_io_check::disk_io::totals t;
  t.read_bytes = 6000000000LL;
  t.write_bytes = 2;
  t.reads = 3;
  t.writes = 4;
  t.read_ms = 5;
  t.write_ms = 6;
  t.busy_ms = 7;
  disks.front().since_boot = t;

  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_io_check({"warning=read_bytes_total > 5000000000", "critical=busy_time_total > 7",
                          "detail-syntax=${read_bytes_total} ${write_bytes_total} ${reads_total} ${writes_total} ${read_time_total} ${write_time_total} "
                          "${busy_time_total}"},
                         response, disks),
            PB::Common::ResultCode::WARNING);
  EXPECT_EQ(all_messages(response), "WARNING: 6000000000 2 3 4 5 6 7");
  EXPECT_TRUE(has_perf(response, "C:_read_bytes_total"));
  EXPECT_TRUE(has_perf(response, "C:_busy_time_total"));
}

TEST(CheckDiskIoTotals, ReadUnknownWhereThereAreNone) {
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_io_check({"warning=reads_total >= 0", "critical=busy_time_total >= 0", "detail-syntax=${reads_total}/${busy_time_total}"}, response),
            PB::Common::ResultCode::OK);
  EXPECT_EQ(all_messages(response), "OK: unknown/unknown");
}

// ============================================================================
// 32-bit WMI counters
// ============================================================================

TEST(RawCounter, A32BitCounterGoesOnWhenItStartsOver) {
  using wmi_impl::raw_counter;
  // Past 2^31 it is still a positive number.
  EXPECT_EQ(raw_counter::from_32bit(0x80000000u).first(), 2147483648LL);
  long long total = raw_counter::from_32bit(4294967290u).first();
  total = raw_counter::from_32bit(4u).after(total);
  EXPECT_EQ(total, 4294967300LL);
  EXPECT_EQ(raw_counter::from_32bit(4u).after(total), 4294967300LL);
  // And around a second time, from the total alone.
  total = raw_counter::from_32bit(2000000000u).after(total);
  total = raw_counter::from_32bit(4000000000u).after(total);
  EXPECT_EQ(raw_counter::from_32bit(10u).after(total), 2 * 4294967296LL + 10);
}

// From above half the range a reset cannot be told from starting over by the
// counter alone; the 64-bit one beside it says which it was.
TEST(RawCounter, AResetIsNotTakenForStartingOver) {
  using wmi_impl::raw_counter;
  const raw_counter reads = raw_counter::from_32bit(1000u);
  const raw_counter bytes = raw_counter::from_64bit(4096);
  EXPECT_TRUE(bytes.went_down(6000000000LL));
  EXPECT_EQ(reads.after(3000000000LL, bytes.went_down(6000000000LL)), 1000);
  EXPECT_FALSE(bytes.went_down(4096));
  EXPECT_EQ(reads.after(3000000000LL, bytes.went_down(4096)), 4294968296LL);
  // A 32-bit counter goes down by starting over, so it says nothing.
  EXPECT_FALSE(reads.went_down(3000000000LL));
}

TEST(RawCounter, ACounterThatBeganAgainIsReportedAsItStands) {
  using wmi_impl::raw_counter;
  EXPECT_EQ(raw_counter::from_32bit(3u).after(1000), 3);
  EXPECT_EQ(raw_counter::from_64bit(6000000000ull).after(1000), 6000000000LL);
  EXPECT_EQ(raw_counter::from_64bit(3).after(6000000000LL), 3);
}
