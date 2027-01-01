// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <cmath>
#include <list>
#include <nscapi/protobuf/command.hpp>
#include <string>

#include "check_disk_io.hpp"

namespace disk_health_check {

struct disk_health {
  std::string name;

  // Space metrics (from disk_free_check). has_space is false for I/O-only rows
  // (e.g. "_Total" or a physical disk with no mounted filesystem mapped back to
  // it); such rows carry no real space data so they must not be judged against
  // free-space thresholds (total=0 would otherwise read as free_pct=0 -> full).
  bool has_space;
  long long total;
  long long free;
  long long user_free;

  // I/O metrics (from disk_io_check)
  // The rates as measured. The accessors round them for the report - bytes to a
  // whole number, operations to three decimals - so that a sum is rounded
  // once, and not added up from rounded parts.
  double read_bytes_per_sec;
  double write_bytes_per_sec;
  double reads_per_sec;
  double writes_per_sec;
  long long queue_length;
  long long percent_disk_time;
  long long percent_idle_time;
  long long split_io_per_sec;
  // Average time per I/O in milliseconds over the collection interval.
  double read_latency;
  double write_latency;
  double total_latency;

  // Physical-disk device state (from disk_device_check, Windows only). Present
  // only on device rows (has_device=true), which are separate per-physical-disk
  // rows appended alongside the per-filesystem space/IO rows. On non-device rows
  // these stay at their empty/false defaults.
  bool has_device;
  long long disk_number;
  std::string friendly_name;
  std::string serial;
  std::string media_type;
  std::string health_status;
  std::string operational_status;
  bool is_offline;
  bool is_readonly;

  disk_health()
      : has_space(false),
        total(0),
        free(0),
        user_free(0),
        read_bytes_per_sec(0),
        write_bytes_per_sec(0),
        reads_per_sec(0),
        writes_per_sec(0),
        queue_length(0),
        percent_disk_time(0),
        percent_idle_time(0),
        split_io_per_sec(0),
        read_latency(0),
        write_latency(0),
        total_latency(0),
        has_device(false),
        disk_number(0),
        is_offline(false),
        is_readonly(false) {}
  disk_health(const disk_health &other) = default;
  disk_health &operator=(const disk_health &other) = default;

  // Space accessors
  std::string get_name() const { return name; }
  long long get_has_space() const { return has_space ? 1 : 0; }
  long long get_total() const { return total; }
  long long get_free() const { return free; }
  long long get_used() const { return total - free; }
  long long get_user_free() const { return user_free; }
  long long get_free_pct() const { return total == 0 ? 0 : (free * 100 / total); }
  long long get_used_pct() const { return total == 0 ? 0 : ((total - free) * 100 / total); }

  // I/O accessors
  long long get_read_bytes_per_sec() const { return std::llround(read_bytes_per_sec); }
  long long get_write_bytes_per_sec() const { return std::llround(write_bytes_per_sec); }
  long long get_total_bytes_per_sec() const { return std::llround(read_bytes_per_sec + write_bytes_per_sec); }
  double get_reads_per_sec() const { return disk_io_check::rounded_rate(reads_per_sec); }
  double get_writes_per_sec() const { return disk_io_check::rounded_rate(writes_per_sec); }
  double get_iops() const { return disk_io_check::rounded_rate(reads_per_sec + writes_per_sec); }
  long long get_queue_length() const { return queue_length; }
  long long get_percent_disk_time() const { return percent_disk_time; }
  long long get_percent_idle_time() const { return percent_idle_time; }
  long long get_split_io_per_sec() const { return split_io_per_sec; }
  double get_read_latency() const { return read_latency; }
  double get_write_latency() const { return write_latency; }
  double get_total_latency() const { return total_latency; }

  // Device-state accessors
  long long get_has_device() const { return has_device ? 1 : 0; }
  long long get_disk_number() const { return disk_number; }
  std::string get_friendly_name() const { return friendly_name; }
  std::string get_serial() const { return serial; }
  std::string get_media_type() const { return media_type; }
  std::string get_health_status() const { return health_status; }
  std::string get_operational_status() const { return operational_status; }
  long long get_is_offline() const { return is_offline ? 1 : 0; }
  long long get_is_readonly() const { return is_readonly ? 1 : 0; }

  std::string show() const { return name; }
};

typedef std::list<disk_health> health_type;

/// Join disk I/O and disk free data by drive name (outer join).
/// Drives present in only one source get zeroed fields for the missing side;
/// rows without free-space data are flagged has_space=false so the default
/// thresholds only judge them on their I/O metrics.
health_type join(const disk_io_check::disks_type &io_data, const disk_free_check::drives_type &free_data,
                 const disk_device_check::devices_type &device_data = {});

namespace check {
void check_disk_health(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, health_type data);
}  // namespace check

}  // namespace disk_health_check
