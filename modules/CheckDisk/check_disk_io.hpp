// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <atomic>
#include <boost/optional.hpp>
#include <boost/thread/shared_mutex.hpp>
#include <cmath>
#include <list>
#include <map>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <string>
#include <threads/stop_signal.hpp>
#include <vector>
#ifdef WIN32
#include <win/wmi/wmi_query.hpp>
#endif

#include "used_history.hpp"

namespace disk_io_check {

#ifdef WIN32
struct helper {
  // Win32_PerfFormattedData_PerfDisk_LogicalDisk provides pre-computed per-second rates.
  static std::string perf_query;
  // Win32_PerfRawData_PerfDisk_LogicalDisk carries the PERF_AVERAGE_TIMER
  // latency counters; the formatted class only exposes them as whole seconds
  // (uint32) which truncates any real disk latency to 0. It is also where the
  // totals since boot are.
  static std::string raw_query;
  static std::string raw_latency_query;
  static std::string perf_namespace;
};
#endif

// A rate to three decimals: enough for one event in some minutes, without the
// digits a division leaves.
inline double rounded_rate(const double rate) { return std::round(rate * 1000.0) / 1000.0; }

struct disk_io {
  std::string name;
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
  // Average time per I/O in milliseconds over the collection interval; 0 when
  // there were no operations (or on the very first sample).
  double read_latency;
  double write_latency;
  double total_latency;
  // Average number of requests outstanding over the collection interval (the
  // `Avg. Disk Queue Length` counter on Windows, the weighted I/O time on
  // Linux, the time spent on requests on macOS); 0 on the very first sample. queue_length is the instantaneous
  // count, which a 1-second sample mostly catches at 0 on a busy-but-coping
  // disk.
  double avg_queue_length;
  // The counters behind the rates, since boot (since the disk was attached,
  // on a disk that came later). Absent where they could not be read, which is
  // Windows without its raw performance class. busy_ms, the time the disk had
  // anything outstanding, is only counted on Linux.
  struct totals {
    long long read_bytes = 0;
    long long write_bytes = 0;
    long long reads = 0;
    long long writes = 0;
    long long read_ms = 0;
    long long write_ms = 0;
    boost::optional<long long> busy_ms;

    // Another disk's counters on top of these, for the _Total row. Not
    // busy_ms: the times two disks were busy overlap.
    void add(const totals &other) {
      read_bytes += other.read_bytes;
      write_bytes += other.write_bytes;
      reads += other.reads;
      writes += other.writes;
      read_ms += other.read_ms;
      write_ms += other.write_ms;
    }
  };
  boost::optional<totals> since_boot;

  disk_io()
      : read_bytes_per_sec(0),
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
        avg_queue_length(0) {}
  disk_io(const disk_io &other) = default;
  disk_io &operator=(const disk_io &other) = default;

#ifdef WIN32
  void read_wmi(const wmi_impl::row &r);
#endif
  void build_metrics(PB::Metrics::MetricsBundle *section) const;

  std::string get_name() const { return name; }
  long long get_read_bytes_per_sec() const { return std::llround(read_bytes_per_sec); }
  long long get_write_bytes_per_sec() const { return std::llround(write_bytes_per_sec); }
  long long get_total_bytes_per_sec() const { return std::llround(read_bytes_per_sec + write_bytes_per_sec); }
  double get_reads_per_sec() const { return rounded_rate(reads_per_sec); }
  double get_writes_per_sec() const { return rounded_rate(writes_per_sec); }
  double get_iops() const { return rounded_rate(reads_per_sec + writes_per_sec); }
  long long get_queue_length() const { return queue_length; }
  long long get_percent_disk_time() const { return percent_disk_time; }
  long long get_percent_idle_time() const { return percent_idle_time; }
  long long get_split_io_per_sec() const { return split_io_per_sec; }
  double get_read_latency() const { return read_latency; }
  double get_write_latency() const { return write_latency; }
  double get_total_latency() const { return total_latency; }
  double get_avg_queue_length() const { return avg_queue_length; }
  // A total by the member that holds it, or none when there are no totals.
  boost::optional<long long> get_since_boot(long long totals::*member) const {
    if (!since_boot) return boost::none;
    return since_boot.value().*member;
  }
  boost::optional<long long> get_busy_time_total() const {
    if (!since_boot) return boost::none;
    return since_boot.value().busy_ms;
  }

  std::string show() const { return name; }
};

typedef std::list<disk_io> disks_type;

// The average number of requests outstanding between two samples, from a
// counter that accumulates request-time (every outstanding request adds the
// time it spends queued) and the wall time between the samples, in the same
// unit: 100 ns ticks for the Windows `Avg. Disk Queue Length` raw counter,
// milliseconds for the weighted I/O time in /proc/diskstats. 0 when no time
// passed.
double average_queue_length(unsigned long long busy_delta, unsigned long long wall_delta);

// The default thresholds on how loaded a disk is, as check_disk_io applies
// them and check_disk_health folds them into its own. They name the keyword
// that says "this disk is not keeping up" on the platform, which is not the
// same one everywhere: Windows and Linux measure the share of time the disk
// was busy, macOS only the time spent on requests - which adds up across
// requests served side by side, so a fast disk coping easily reads 100% - and
// is judged on latency instead. Defined beside the reader, in
// check_disk_io_<platform>.cpp.
struct load_thresholds {
  std::string warning;
  std::string critical;
};
load_thresholds default_load_thresholds();

class disk_io_data {
  boost::shared_mutex mutex_;
  bool fetch_disk_io_;
  disks_type disks_;
  // Only ever touched by the collector thread today (fetch() writes it, the
  // collector reads it right after), but the class locks disks_ precisely
  // because it is shared, and set() is public - so the flag is atomic rather
  // than relying on that staying true.
  std::atomic<bool> stored_data_{false};

 public:
  disk_io_data() : fetch_disk_io_(true) {}

  // False when nothing at all was collected: the source could not be read, or
  // querying it has been permanently disabled (see fetch_disk_io_). The
  // collector counts that as a failed fetch; throwing does the same.
  //
  // `stop` is the collector's stop signal. On Windows the PerfDisk WMI
  // queries watch it and, once it fires, abandon the query, store nothing
  // and throw threads::stop_requested (which the collector treats as a
  // shutdown, not a failure). Null runs the classic blocking queries. The
  // Unix sources (a /proc read, an IOKit registry read) cannot stall, so they
  // ignore the signal.
  bool fetch(const threads::stop_signal *stop = nullptr);
  // True when the last fetch() stored a set of disks, even if it then failed.
  // A latency failure is deliberately partial - the rates are stored before
  // the error is raised - so the collector must not count it against the
  // fetch-failure limit and stop collecting rates that are arriving fine.
  bool stored_data() const { return stored_data_; }
  disks_type get();
  void set(const disks_type &disks);

 private:
#ifdef WIN32
  // Previous raw PERF_AVERAGE_TIMER samples per disk (ticks spent in reads /
  // writes / transfers plus their operation-count bases), used to compute the
  // average latency per I/O over the collection interval.
  struct raw_latency_sample {
    unsigned long long read_ticks, read_ops;
    unsigned long long write_ticks, write_ops;
    unsigned long long transfer_ticks, transfer_ops;
    // AvgDiskQueueLength (PERF_COUNTER_100NS_QUEUELEN_TYPE) and the 100 ns
    // timestamp it is divided by.
    unsigned long long queue_time, timestamp_100ns;
  };
  std::map<std::string, raw_latency_sample> prev_raw_;
  // Latency degrades independently of the rates: if the raw counter class is
  // unavailable the check keeps reporting rates and only the latency fields
  // stay at 0 and the totals unknown (fetch() logs and clears this on a
  // permanent query failure).
  bool fetch_raw_ = true;
  // And the latency does without the totals: cleared when the raw class can
  // be queried for the one but not the other.
  bool fetch_totals_ = true;
  disks_type query_perf(HANDLE abort_event);
  void apply_raw(disks_type &disks, HANDLE abort_event);
#else
  // Previous raw cumulative counters (per device) + timestamp, used to
  // compute per-second rates from them: /proc/diskstats on Linux, the IOKit
  // block storage driver statistics on macOS.
  std::map<std::string, std::vector<unsigned long long> > prev_raw_;
  long long prev_time_ms_ = 0;
#endif
};

namespace check {
void check_disk_io(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, disks_type data);
}  // namespace check

}  // namespace disk_io_check

namespace disk_device_check {

// Physical-disk device state (MSFT_PhysicalDisk + MSFT_Disk in
// root\Microsoft\Windows\Storage). Queried on demand by check_disk_health —
// device health is essentially static, so it does not need the background
// collector. Empty on Unix.
struct disk_device {
  long long number;
  std::string friendly_name;
  std::string serial;
  std::string media_type;     // HDD / SSD / SCM / Unspecified
  std::string health_status;  // Healthy / Warning / Unhealthy / Unknown
  bool is_offline;
  bool is_readonly;

  disk_device() : number(0), is_offline(false), is_readonly(false) {}

  // MSFT_PhysicalDisk.MediaType (0=Unspecified,3=HDD,4=SSD,5=SCM).
  static std::string map_media_type(long long v) {
    switch (v) {
      case 3:
        return "HDD";
      case 4:
        return "SSD";
      case 5:
        return "SCM";
      default:
        return "Unspecified";
    }
  }
  // MSFT_PhysicalDisk.HealthStatus (0=Healthy,1=Warning,2=Unhealthy).
  static std::string map_health_status(long long v) {
    switch (v) {
      case 0:
        return "Healthy";
      case 1:
        return "Warning";
      case 2:
        return "Unhealthy";
      default:
        return "Unknown";
    }
  }
  // Synthesised operational status: MSFT_*.OperationalStatus is a uint16[] which
  // is awkward to consume in a threshold, so we derive a single friendly value
  // from the scalar health/offline flags instead.
  std::string get_operational_status() const {
    if (is_offline) return "Offline";
    if (health_status == "Healthy" || health_status.empty()) return "OK";
    return health_status;
  }

  long long get_number() const { return number; }
  std::string get_friendly_name() const { return friendly_name; }
  std::string get_serial() const { return serial; }
  std::string get_media_type() const { return media_type; }
  std::string get_health_status() const { return health_status; }
  long long get_is_offline() const { return is_offline ? 1 : 0; }
  long long get_is_readonly() const { return is_readonly ? 1 : 0; }
};

typedef std::list<disk_device> devices_type;

// Platform-specific: WMI on Windows, empty list on Unix.
devices_type query();

}  // namespace disk_device_check

namespace disk_free_check {

struct disk_free {
  std::string name;
  // Backing physical block device this filesystem lives on (e.g. "sda" for a
  // filesystem mounted from /dev/sda1). Populated on Unix so check_disk_health
  // can join a mountpoint's free space with the I/O of its underlying disk
  // (disk_io rows are keyed by physical device, disk_free rows by mountpoint).
  // Left empty on Windows, where disk_io and disk_free already share the same
  // logical-disk key (e.g. "C:") and join directly by name.
  std::string device;
  // What is mounted (/dev/sda1, server:/export), on Unix. A filesystem mounted
  // at several places - a bind mount, a btrfs subvolume - lists the same
  // source each time. Empty on
  // Windows, where every drive letter is a volume of its own.
  std::string source;
  // The filesystem's device id (stat's st_dev), on Unix; 0 when unknown and on
  // Windows. Two mounts of one filesystem share it whatever their source
  // string says, and two filesystems never do - which a source string cannot
  // promise: every s3fs or tmpfs mount may list the same one.
  unsigned long long fs_id = 0;
  // The storage pool this filesystem draws its space from, where filesystems
  // share one: the pool name of a ZFS dataset (`rpool` for `rpool/data`).
  // Every dataset of a pool reports the whole pool's free space as its own,
  // so the metrics total counts that once per pool. Empty for a filesystem
  // with space of its own.
  std::string pool;
  long long total;
  long long free;
  long long user_free;

  disk_free() : total(0), free(0), user_free(0) {}
  disk_free(const disk_free &other) = default;
  disk_free &operator=(const disk_free &other) = default;

  // The volume's metrics, plus used_change_1h/used_change_24h from
  // `changes` for the windows it has a value for (none at all when null).
  void build_metrics(PB::Metrics::MetricsBundle *section, const used_history::changes *changes = nullptr) const;

  std::string get_name() const { return name; }
  std::string get_device() const { return device; }
  long long get_total() const { return total; }
  long long get_free() const { return free; }
  long long get_used() const { return total - free; }
  long long get_user_free() const { return user_free; }
  long long get_free_pct() const { return total == 0 ? 0 : (free * 100 / total); }
  long long get_used_pct() const { return total == 0 ? 0 : ((total - free) * 100 / total); }

  std::string show() const { return name; }
};

typedef std::list<disk_free> drives_type;

// The `total` instance of the disk-free metrics section: the size, free, used
// and user-free space of every volume in `drives` added up, with the shares
// recomputed from the sums. A filesystem already counted (mounted again: the
// same `fs_id`, or the same block device as `source`, which is what a btrfs
// subvolume shares with its siblings) is skipped, and so is one that reports
// no size. Filesystems of one `pool` are added as the pool they share: what
// each has used, plus the pool's free space once. That is the space the
// mounted datasets account for - snapshots and datasets that are not mounted
// are not in it - rather than the pool's size once per dataset. Returns false, leaving `total` alone, when no volume is left to add up
// or when a volume is itself named `total`, whose keys the sum would collide
// with.
bool metrics_total(const drives_type &drives, disk_free &total);

class disk_free_data {
  boost::shared_mutex mutex_;
  drives_type drives_;

 public:
  disk_free_data() {}

  // False when the enumeration could not be performed at all; the previously
  // fetched data is then left untouched. Callers that timestamp the data (the
  // trend collector) must not treat a stale snapshot as a fresh sample.
  bool fetch();
  drives_type get();
  void set(const drives_type &drives);
};

}  // namespace disk_free_check
