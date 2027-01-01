// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <string>
#include <vector>

// The filter framework logs through the plugin singleton; the unit test links
// those objects without a module wrapper, so define it here.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

// The mount reader itself (mount_source.hpp), against the machine the test
// runs on. These assume little about it, because a package build root is a
// machine too: a chroot may have no /proc, its `/` is often not a mount point,
// and /dev may be all but empty. What does not exist there is skipped rather
// than failed; the platform's reader is what is under test, not the host.
#include <unistd.h>

#include "disk_io_rates.hpp"
#include "mount_source.hpp"

TEST(CheckDiskMountSource, EveryListedMountNamesWhereAndWhat) {
  std::vector<mount_source::mount_entry> mounts;
  if (!mount_source::read_mounts(mounts)) GTEST_SKIP() << "no readable mount table on this host";
  for (const mount_source::mount_entry &m : mounts) {
    EXPECT_FALSE(m.mountpoint.empty());
    EXPECT_FALSE(m.fstype.empty()) << m.mountpoint;
  }
}

TEST(CheckDiskMountSource, SpaceOfTheRootAddsUp) {
  mount_source::space space;
  ASSERT_TRUE(mount_source::read_space("/", space));
  EXPECT_GT(space.total, 0u);
  EXPECT_LE(space.free, space.total);
  // What is reserved for root is free but not available.
  EXPECT_LE(space.user_free, space.free);
  EXPECT_LE(space.inodes_free, space.inodes_total);
}

TEST(CheckDiskMountSource, SpaceOfAMissingPathIsNotAnAnswer) {
  mount_source::space space;
  EXPECT_FALSE(mount_source::read_space("/no/such/path/for/the/mount/source/test", space));
}

TEST(CheckDiskMountSource, OnlyADevicePathHasACanonicalName) {
  EXPECT_EQ(mount_source::canonical_device(""), "");
  EXPECT_EQ(mount_source::canonical_device("tmpfs"), "");
  EXPECT_EQ(mount_source::canonical_device("server:/export"), "");
  EXPECT_EQ(mount_source::canonical_device("/dev/no-such-device-for-the-test"), "");
  if (access("/dev/null", F_OK) == 0) {
    EXPECT_EQ(mount_source::canonical_device("/dev/null"), "/dev/null");
  }
}

TEST(CheckDiskMountSource, WhatIsNotABlockDeviceHasNoBackingDisk) {
  EXPECT_EQ(mount_source::backing_disk("tmpfs"), "");
  EXPECT_EQ(mount_source::backing_disk("server:/export"), "");
}

// --- disk_io_rates: rates from cumulative counters --------------------------

namespace {

using disk_io_check::rates::counters;
using disk_io_check::rates::sample;

counters make_counters(unsigned long long bytes_read, unsigned long long bytes_written, unsigned long long reads, unsigned long long writes,
                       unsigned long long read_ms, unsigned long long write_ms) {
  counters c;
  c.bytes_read = bytes_read;
  c.bytes_written = bytes_written;
  c.reads = reads;
  c.writes = writes;
  c.read_ns = read_ms * 1000000ull;
  c.write_ns = write_ms * 1000000ull;
  return c;
}

const disk_io_check::disk_io &row(const disk_io_check::disks_type &disks, const std::string &name) {
  for (const disk_io_check::disk_io &d : disks) {
    if (d.name == name) return d;
  }
  throw std::runtime_error("no row named " + name);
}

}  // namespace

TEST(DiskIoRates, TheFirstSampleIsIdleRowsAndATotal) {
  sample now;
  now["disk0"] = make_counters(1000, 2000, 10, 20, 5, 6);
  const disk_io_check::disks_type disks = disk_io_check::rates::from_counters(sample(), now, 0);
  ASSERT_EQ(disks.size(), 2u);
  EXPECT_EQ(disks.front().name, "disk0");
  EXPECT_EQ(disks.back().name, "_Total");
  EXPECT_EQ(disks.front().read_bytes_per_sec, 0);
  EXPECT_EQ(disks.front().percent_disk_time, 0);
  EXPECT_EQ(disks.front().percent_idle_time, 100);
  EXPECT_EQ(disks.back().percent_idle_time, 100);
  // The counters themselves are there from the first sample.
  ASSERT_TRUE(!!disks.front().since_boot);
  EXPECT_EQ(disks.front().since_boot.value().read_bytes, 1000);
  EXPECT_EQ(disks.front().since_boot.value().write_ms, 6);
}

TEST(DiskIoRates, TheTotalsAreTheCountersAndTheirSum) {
  sample now;
  now["disk0"] = make_counters(6000000000ull, 2000, 10, 20, 5, 6);
  now["disk1"] = make_counters(1, 2, 3, 4, 5, 6);
  const disk_io_check::disks_type disks = disk_io_check::rates::from_counters(sample(), now, 1000);
  const disk_io_check::disk_io total = row(disks, "_Total");
  ASSERT_TRUE(!!total.since_boot);
  const disk_io_check::disk_io::totals t = total.since_boot.value();
  EXPECT_EQ(t.read_bytes, 6000000001ll);
  EXPECT_EQ(t.write_bytes, 2002);
  EXPECT_EQ(t.reads, 13);
  EXPECT_EQ(t.writes, 24);
  EXPECT_EQ(t.read_ms, 10);
  EXPECT_EQ(t.write_ms, 12);
  EXPECT_FALSE(!!total.get_busy_time_total());
}

TEST(DiskIoRates, RatesAreTheDeltaOverTheWallTime) {
  sample before, now;
  before["disk0"] = make_counters(1000, 2000, 10, 20, 100, 200);
  // Two seconds later: 4 MB read in 100 operations taking 400 ms, 1 MB
  // written in 50 operations taking 100 ms.
  now["disk0"] = make_counters(1000 + 4194304, 2000 + 1048576, 110, 70, 500, 300);
  const disk_io_check::disks_type disks = disk_io_check::rates::from_counters(before, now, 2000);
  const disk_io_check::disk_io d = row(disks, "disk0");
  EXPECT_EQ(d.read_bytes_per_sec, 2097152);
  EXPECT_EQ(d.write_bytes_per_sec, 524288);
  EXPECT_EQ(d.reads_per_sec, 50);
  EXPECT_EQ(d.writes_per_sec, 25);
  EXPECT_DOUBLE_EQ(d.read_latency, 4.0);
  EXPECT_DOUBLE_EQ(d.write_latency, 2.0);
  EXPECT_DOUBLE_EQ(d.total_latency, 500.0 / 150.0);
  // 500 ms on requests in 2000 ms of wall time.
  EXPECT_DOUBLE_EQ(d.avg_queue_length, 0.25);
  EXPECT_EQ(d.percent_disk_time, 25);
  EXPECT_EQ(d.percent_idle_time, 75);
  EXPECT_EQ(d.queue_length, 0);
}

// Cut off instead, a disk doing 0.8 reads a second reads as idle.
TEST(DiskIoRates, OperationsHaveDecimalsAndBytesAreRounded) {
  sample before, now;
  before["disk0"] = make_counters(0, 0, 0, 0, 0, 0);
  now["disk0"] = make_counters(38, 4, 8, 39, 0, 0);
  const disk_io_check::disk_io d = row(disk_io_check::rates::from_counters(before, now, 10000), "disk0");
  EXPECT_DOUBLE_EQ(d.get_reads_per_sec(), 0.8);
  EXPECT_DOUBLE_EQ(d.get_writes_per_sec(), 3.9);
  EXPECT_EQ(d.get_read_bytes_per_sec(), 4);
  EXPECT_EQ(d.get_write_bytes_per_sec(), 0);
}

// Added up from the rounded rows, 20 disks at 0.5 reads a second read as 20.
TEST(DiskIoRates, TheTotalIsRoundedOnce) {
  sample before, now;
  for (int i = 0; i < 20; ++i) {
    const std::string name = "disk" + std::to_string(i);
    before[name] = make_counters(0, 0, 0, 0, 0, 0);
    now[name] = make_counters(0, 0, 5, 4, 0, 0);
  }
  const disk_io_check::disks_type disks = disk_io_check::rates::from_counters(before, now, 10000);
  const disk_io_check::disk_io total = row(disks, "_Total");
  EXPECT_DOUBLE_EQ(total.get_reads_per_sec(), 10);
  EXPECT_DOUBLE_EQ(total.get_writes_per_sec(), 8);
  EXPECT_DOUBLE_EQ(total.get_iops(), 18);
  EXPECT_DOUBLE_EQ(row(disks, "disk0").get_iops(), 0.9);
}

TEST(DiskIoRates, RequestsServedSideBySideCapTheBusyShare) {
  sample before, now;
  before["disk0"] = make_counters(0, 0, 0, 0, 0, 0);
  // 3 seconds of request time in one second of wall time.
  now["disk0"] = make_counters(0, 0, 300, 0, 3000, 0);
  const disk_io_check::disk_io d = row(disk_io_check::rates::from_counters(before, now, 1000), "disk0");
  EXPECT_DOUBLE_EQ(d.avg_queue_length, 3.0);
  EXPECT_EQ(d.percent_disk_time, 100);
  EXPECT_EQ(d.percent_idle_time, 0);
}

TEST(DiskIoRates, ADiskThatAppearedOrWentBackwardsHasNoRate) {
  sample before, now;
  before["disk0"] = make_counters(9000, 9000, 90, 90, 900, 900);
  // Detached and attached again: the counters restart below the old ones.
  now["disk0"] = make_counters(100, 100, 1, 1, 10, 10);
  // Not in the previous sample at all.
  now["disk4"] = make_counters(5000, 5000, 50, 50, 500, 500);
  const disk_io_check::disks_type disks = disk_io_check::rates::from_counters(before, now, 1000);
  ASSERT_EQ(disks.size(), 3u);
  for (const std::string name : {"disk0", "disk4", "_Total"}) {
    const disk_io_check::disk_io d = row(disks, name);
    EXPECT_EQ(d.read_bytes_per_sec, 0) << name;
    EXPECT_EQ(d.reads_per_sec, 0) << name;
    EXPECT_DOUBLE_EQ(d.total_latency, 0.0) << name;
    EXPECT_EQ(d.percent_idle_time, 100) << name;
  }
}

TEST(DiskIoRates, TheTotalSumsRatesAndWeighsLatencyByOperations) {
  sample before, now;
  before["disk0"] = make_counters(0, 0, 0, 0, 0, 0);
  before["disk1"] = make_counters(0, 0, 0, 0, 0, 0);
  // 90 reads at 1 ms on one disk, 10 reads at 11 ms on the other.
  now["disk0"] = make_counters(9000, 0, 90, 0, 90, 0);
  now["disk1"] = make_counters(1000, 0, 10, 0, 110, 0);
  const disk_io_check::disks_type disks = disk_io_check::rates::from_counters(before, now, 1000);
  const disk_io_check::disk_io total = row(disks, "_Total");
  EXPECT_EQ(total.read_bytes_per_sec, 10000);
  EXPECT_EQ(total.reads_per_sec, 100);
  // (90 + 110) ms over 100 reads, not the mean of 1 and 11.
  EXPECT_DOUBLE_EQ(total.read_latency, 2.0);
  // The busiest disk, not the sum.
  EXPECT_EQ(row(disks, "disk0").percent_disk_time, 9);
  EXPECT_EQ(row(disks, "disk1").percent_disk_time, 11);
  EXPECT_EQ(total.percent_disk_time, 11);
  EXPECT_DOUBLE_EQ(total.avg_queue_length, 0.2);
}

TEST(DiskIoRates, SamplesTooCloseTogetherAreNotARate) {
  sample before, now;
  before["disk0"] = make_counters(0, 0, 0, 0, 0, 0);
  // The collector's two fetches at startup: twenty half-millisecond reads in
  // the ten milliseconds between them would read as a disk that is 100% busy
  // at 2000 reads a second.
  now["disk0"] = make_counters(81920, 0, 20, 0, 10, 0);
  for (const unsigned long long wall_ms : {1ull, 10ull, disk_io_check::rates::min_wall_ms - 1}) {
    const disk_io_check::disks_type disks = disk_io_check::rates::from_counters(before, now, wall_ms);
    for (const std::string name : {"disk0", "_Total"}) {
      const disk_io_check::disk_io d = row(disks, name);
      EXPECT_EQ(d.reads_per_sec, 0) << name << " over " << wall_ms;
      EXPECT_EQ(d.percent_disk_time, 0) << name << " over " << wall_ms;
      EXPECT_DOUBLE_EQ(d.avg_queue_length, 0.0) << name << " over " << wall_ms;
      EXPECT_EQ(d.percent_idle_time, 100) << name << " over " << wall_ms;
    }
  }
  // At the floor it is one.
  EXPECT_GT(row(disk_io_check::rates::from_counters(before, now, disk_io_check::rates::min_wall_ms), "disk0").reads_per_sec, 0);
}

TEST(DiskIoRates, AFastDiskUnderParallelLoadReadsBusyButNotSlow) {
  sample before, now;
  before["disk0"] = make_counters(0, 0, 0, 0, 0, 0);
  // 10 000 reads of 0.1 ms in a second: a light load for an NVMe disk, and a
  // second of request time. This is why such a source is judged on latency.
  now["disk0"] = make_counters(40960000, 0, 10000, 0, 1000, 0);
  const disk_io_check::disk_io d = row(disk_io_check::rates::from_counters(before, now, 1000), "disk0");
  EXPECT_EQ(d.percent_disk_time, 100);
  EXPECT_DOUBLE_EQ(d.total_latency, 0.1);
}
