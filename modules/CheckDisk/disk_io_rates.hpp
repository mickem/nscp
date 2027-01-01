// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <cmath>
#include <map>
#include <string>

#include "check_disk_io.hpp"

// Disk I/O rates from cumulative per-disk counters, for a source that counts
// bytes, operations and the time spent on them - which is what IOKit's block
// storage driver keeps on macOS. No kernel is asked here: a reader fills a
// `sample` and this turns two of them into the rows check_disk_io reports, so
// the arithmetic is tested on every platform.
namespace disk_io_check {
namespace rates {

// A rate as a whole number: the nearest, as cutting it off reads a disk that
// doing 0.8 operations a second as idle.
inline long long per_second(const unsigned long long amount, const double seconds) { return std::llround(static_cast<double>(amount) / seconds); }

struct counters {
  unsigned long long bytes_read = 0;
  unsigned long long bytes_written = 0;
  unsigned long long reads = 0;
  unsigned long long writes = 0;
  // Time the driver spent on completed reads and writes, in nanoseconds. Two
  // requests served side by side for a second add two seconds.
  unsigned long long read_ns = 0;
  unsigned long long write_ns = 0;
};

// The counters of every disk, by the name the rows are reported under.
typedef std::map<std::string, counters> sample;

// The shortest wall time a rate is taken over. Two samples closer than this
// (the collector's two fetches at startup are milliseconds apart) say nothing
// about the disk: a handful of requests fill the whole "interval".
constexpr unsigned long long min_wall_ms = 500;

// One row per disk in `current`, then `_Total`. A disk that `previous` does
// not hold, or a wall time below min_wall_ms (the first sample has 0), gives
// a row of zeros that is idle: there is nothing to take a rate over yet. A counter that
// went backwards (the disk was detached and came back) counts as no change.
//
// The time counters are all such a source has to say how busy the disk was,
// so two keywords are read off them. avg_queue_length is the time spent on
// requests over the wall time: the average number in service. And
// percent_disk_time is that same share, capped at 100 - what Windows' own
// "% Disk Time" is - so a disk that serves requests in parallel reads busier
// than a strict "time with anything outstanding" would, up to 100% on a fast
// disk that is coping easily. It is a figure to graph, not one to alert on,
// which is why such a source's default thresholds are on latency (see
// default_load_thresholds()). queue_length, the number outstanding at the
// instant of the sample, has no source and stays 0.
disks_type from_counters(const sample &previous, const sample &current, unsigned long long wall_ms);

}  // namespace rates
}  // namespace disk_io_check
