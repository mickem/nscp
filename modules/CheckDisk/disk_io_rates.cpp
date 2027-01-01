// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "disk_io_rates.hpp"

namespace disk_io_check {
namespace rates {

namespace {

unsigned long long delta(const unsigned long long now, const unsigned long long before) { return now >= before ? now - before : 0ull; }

constexpr double NS_PER_MS = 1000000.0;

}  // namespace

disks_type from_counters(const sample &previous, const sample &current, const unsigned long long wall_ms) {
  disks_type disks;
  disk_io total;
  total.name = "_Total";
  // The total's latency is weighted by operation count, so it is taken over
  // the summed deltas and not averaged from the rows.
  unsigned long long total_read_ns = 0, total_write_ns = 0, total_reads = 0, total_writes = 0;
  const double seconds = static_cast<double>(wall_ms) / 1000.0;
  disk_io::totals total_since_boot;

  for (const sample::value_type &entry : current) {
    disk_io d;
    d.name = entry.first;
    d.percent_idle_time = 100;
    disk_io::totals since_boot;
    since_boot.read_bytes = static_cast<long long>(entry.second.bytes_read);
    since_boot.write_bytes = static_cast<long long>(entry.second.bytes_written);
    since_boot.reads = static_cast<long long>(entry.second.reads);
    since_boot.writes = static_cast<long long>(entry.second.writes);
    since_boot.read_ms = static_cast<long long>(entry.second.read_ns / 1000000ull);
    since_boot.write_ms = static_cast<long long>(entry.second.write_ns / 1000000ull);
    d.since_boot = since_boot;
    total_since_boot.add(since_boot);
    const sample::const_iterator before = previous.find(entry.first);
    if (wall_ms >= min_wall_ms && before != previous.end()) {
      const counters &now = entry.second;
      const counters &old = before->second;
      const unsigned long long reads = delta(now.reads, old.reads);
      const unsigned long long writes = delta(now.writes, old.writes);
      const unsigned long long read_ns = delta(now.read_ns, old.read_ns);
      const unsigned long long write_ns = delta(now.write_ns, old.write_ns);
      d.reads_per_sec = static_cast<long long>(static_cast<double>(reads) / seconds);
      d.writes_per_sec = static_cast<long long>(static_cast<double>(writes) / seconds);
      d.read_bytes_per_sec = static_cast<long long>(static_cast<double>(delta(now.bytes_read, old.bytes_read)) / seconds);
      d.write_bytes_per_sec = static_cast<long long>(static_cast<double>(delta(now.bytes_written, old.bytes_written)) / seconds);
      if (reads > 0) d.read_latency = static_cast<double>(read_ns) / NS_PER_MS / static_cast<double>(reads);
      if (writes > 0) d.write_latency = static_cast<double>(write_ns) / NS_PER_MS / static_cast<double>(writes);
      if (reads + writes > 0) d.total_latency = static_cast<double>(read_ns + write_ns) / NS_PER_MS / static_cast<double>(reads + writes);
      d.avg_queue_length = average_queue_length(read_ns + write_ns, wall_ms * 1000000ull);
      long long busy = static_cast<long long>(d.avg_queue_length * 100.0);
      if (busy > 100) busy = 100;
      d.percent_disk_time = busy;
      d.percent_idle_time = 100 - busy;
      total_read_ns += read_ns;
      total_write_ns += write_ns;
      total_reads += reads;
      total_writes += writes;
    }
    total.read_bytes_per_sec += d.read_bytes_per_sec;
    total.write_bytes_per_sec += d.write_bytes_per_sec;
    total.reads_per_sec += d.reads_per_sec;
    total.writes_per_sec += d.writes_per_sec;
    total.avg_queue_length += d.avg_queue_length;
    if (d.percent_disk_time > total.percent_disk_time) total.percent_disk_time = d.percent_disk_time;
    disks.push_back(d);
  }
  total.percent_idle_time = 100 - total.percent_disk_time;
  total.since_boot = total_since_boot;
  if (total_reads > 0) total.read_latency = static_cast<double>(total_read_ns) / NS_PER_MS / static_cast<double>(total_reads);
  if (total_writes > 0) total.write_latency = static_cast<double>(total_write_ns) / NS_PER_MS / static_cast<double>(total_writes);
  if (total_reads + total_writes > 0)
    total.total_latency = static_cast<double>(total_read_ns + total_write_ns) / NS_PER_MS / static_cast<double>(total_reads + total_writes);
  disks.push_back(total);
  return disks;
}

}  // namespace rates
}  // namespace disk_io_check
