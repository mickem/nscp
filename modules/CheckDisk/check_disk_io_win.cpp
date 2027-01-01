// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Windows data acquisition for the disk I/O / disk free subsystem (WMI PerfDisk
// + GetDiskFreeSpaceEx). The metric builders / check logic are shared in
// check_disk_io.cpp.

#include <boost/thread/locks.hpp>
#include <map>
#include <nsclient/nsclient_exception.hpp>
#include <utility>

#include "check_disk_io.hpp"

namespace disk_io_check {

// Win32_PerfFormattedData_PerfDisk_LogicalDisk provides pre-formatted per-second values.
// The "_Total" instance aggregates across all logical disks.
std::string helper::perf_query =
    "select Name, DiskReadBytesPersec, DiskWriteBytesPersec, DiskReadsPersec, DiskWritesPersec,"
    " CurrentDiskQueueLength, PercentDiskTime, PercentIdleTime, SplitIOPerSec"
    " from Win32_PerfFormattedData_PerfDisk_LogicalDisk";
// Raw PERF_AVERAGE_TIMER counters for latency: cumulative ticks spent in
// reads/writes/transfers plus the cumulative operation counts (the _Base
// counters). Average latency is delta(ticks) / frequency / delta(ops) between
// two samples; the formatted class cannot be used as it rounds to whole seconds.
// The same goes for the average queue length (PERF_COUNTER_100NS_QUEUELEN_TYPE,
// a 64-bit sum of queue length times 100 ns): delta(AvgDiskQueueLength) /
// delta(Timestamp_Sys100NS), where the formatted class truncates 0.7 to 0.
// And the totals since boot: the raw values of the byte and operation rates
// are the counters themselves, and those of the two busy shares are the time
// spent on requests, in 100 ns.
std::string helper::raw_query =
    "select Name, AvgDiskSecPerRead, AvgDiskSecPerRead_Base, AvgDiskSecPerWrite, AvgDiskSecPerWrite_Base,"
    " AvgDiskSecPerTransfer, AvgDiskSecPerTransfer_Base, Frequency_PerfTime, AvgDiskQueueLength, Timestamp_Sys100NS,"
    " DiskReadBytesPersec, DiskWriteBytesPersec, DiskReadsPersec, DiskWritesPersec, PercentDiskReadTime, PercentDiskWriteTime"
    " from Win32_PerfRawData_PerfDisk_LogicalDisk";
// Without the totals, for a system that has not got all of them.
std::string helper::raw_latency_query =
    "select Name, AvgDiskSecPerRead, AvgDiskSecPerRead_Base, AvgDiskSecPerWrite, AvgDiskSecPerWrite_Base,"
    " AvgDiskSecPerTransfer, AvgDiskSecPerTransfer_Base, Frequency_PerfTime, AvgDiskQueueLength, Timestamp_Sys100NS"
    " from Win32_PerfRawData_PerfDisk_LogicalDisk";
std::string helper::perf_namespace = "root\\CIMV2";

namespace {
// PERF_AVERAGE_TIMER tick counters and their PERF_AVERAGE_BASE operation
// counters are 32-bit and wrap; deltas are therefore computed modulo 2^32.
unsigned long long delta32(const unsigned long long cur, const unsigned long long prev) { return (cur - prev) & 0xFFFFFFFFull; }

double avg_latency_ms(const unsigned long long cur_ticks, const unsigned long long prev_ticks, const unsigned long long cur_ops,
                      const unsigned long long prev_ops, const unsigned long long frequency) {
  const unsigned long long ops = delta32(cur_ops, prev_ops);
  if (ops == 0 || frequency == 0) return 0.0;
  return static_cast<double>(delta32(cur_ticks, prev_ticks)) * 1000.0 / static_cast<double>(frequency) / static_cast<double>(ops);
}
}  // namespace

void disk_io::read_wmi(const wmi_impl::row &r) {
  name = r.get_string("Name");
  read_bytes_per_sec = r.get_int("DiskReadBytesPersec");
  write_bytes_per_sec = r.get_int("DiskWriteBytesPersec");
  reads_per_sec = r.get_int("DiskReadsPersec");
  writes_per_sec = r.get_int("DiskWritesPersec");
  queue_length = r.get_int("CurrentDiskQueueLength");
  percent_disk_time = r.get_int("PercentDiskTime");
  percent_idle_time = r.get_int("PercentIdleTime");
  split_io_per_sec = r.get_int("SplitIOPerSec");
}

disks_type disk_io_data::query_perf(HANDLE abort_event) {
  wmi_impl::query wmi_q(helper::perf_query, helper::perf_namespace, "", "");
  wmi_impl::row_enumerator row = wmi_q.execute(abort_event);
  disks_type disks;
  while (row.has_next()) {
    const wmi_impl::row r = row.get_next();
    disk_io d;
    d.read_wmi(r);
    disks.push_back(d);
  }
  return disks;
}

namespace {
// A query that will not work the next time either: a property or the class is
// not there.
bool is_permanent(const wmi_impl::wmi_exception &e) { return e.get_code() == WBEM_E_INVALID_QUERY || e.get_code() == WBEM_E_NOT_FOUND; }

// The totals since boot of one disk, or none when one of them has no value -
// which is no reason to do without the latency, so it is not an error.
boost::optional<disk_io::totals> read_totals(const wmi_impl::row &r, const boost::optional<disk_io::totals> &previous) {
  try {
    const wmi_impl::raw_counter read_bytes = r.get_counter("DiskReadBytesPersec");
    const wmi_impl::raw_counter write_bytes = r.get_counter("DiskWriteBytesPersec");
    const wmi_impl::raw_counter reads = r.get_counter("DiskReadsPersec");
    const wmi_impl::raw_counter writes = r.get_counter("DiskWritesPersec");
    disk_io::totals t;
    t.read_bytes = read_bytes.first();
    t.write_bytes = write_bytes.first();
    t.reads = reads.first();
    t.writes = writes.first();
    if (previous) {
      // A volume that was re-mounted under the same name counts from 0.
      const disk_io::totals &p = previous.value();
      const bool reset = read_bytes.went_down(p.read_bytes) || write_bytes.went_down(p.write_bytes);
      t.reads = reads.after(p.reads, reset);
      t.writes = writes.after(p.writes, reset);
    }
    t.read_ms = r.get_int("PercentDiskReadTime") / 10000;
    t.write_ms = r.get_int("PercentDiskWriteTime") / 10000;
    return t;
  } catch (const wmi_impl::wmi_exception &) {
    return boost::none;
  }
}
}  // namespace

// The totals from the raw counters, and the latency and average queue length
// since the previous sample. The first sample only seeds prev_raw_, leaving
// those two at 0.
void disk_io_data::apply_raw(disks_type &disks, HANDLE abort_event) {
  std::map<std::string, disk_io *> by_name;
  for (disk_io &d : disks) by_name[d.name] = &d;

  wmi_impl::query raw_q(fetch_totals_ ? helper::raw_query : helper::raw_latency_query, helper::perf_namespace, "", "");
  wmi_impl::row_enumerator raw_row = raw_q.execute(abort_event);
  std::map<std::string, raw_latency_sample> current;
  while (raw_row.has_next()) {
    const wmi_impl::row r = raw_row.get_next();
    const std::string name = r.get_string("Name");
    raw_latency_sample s;
    s.read_ticks = static_cast<unsigned long long>(r.get_int("AvgDiskSecPerRead"));
    s.read_ops = static_cast<unsigned long long>(r.get_int("AvgDiskSecPerRead_Base"));
    s.write_ticks = static_cast<unsigned long long>(r.get_int("AvgDiskSecPerWrite"));
    s.write_ops = static_cast<unsigned long long>(r.get_int("AvgDiskSecPerWrite_Base"));
    s.transfer_ticks = static_cast<unsigned long long>(r.get_int("AvgDiskSecPerTransfer"));
    s.transfer_ops = static_cast<unsigned long long>(r.get_int("AvgDiskSecPerTransfer_Base"));
    s.queue_time = static_cast<unsigned long long>(r.get_int("AvgDiskQueueLength"));
    s.timestamp_100ns = static_cast<unsigned long long>(r.get_int("Timestamp_Sys100NS"));
    const auto frequency = static_cast<unsigned long long>(r.get_int("Frequency_PerfTime"));
    const auto pit = prev_raw_.find(name);
    boost::optional<disk_io::totals> previous;
    if (pit != prev_raw_.end()) previous = pit->second.since_boot;
    boost::optional<disk_io::totals> since_boot;
    if (fetch_totals_) since_boot = read_totals(r, previous);
    // A sample without them leaves the next one the last there were.
    s.since_boot = since_boot ? since_boot : previous;
    current[name] = s;

    const auto dit = by_name.find(name);
    if (dit == by_name.end()) continue;
    dit->second->since_boot = since_boot;

    if (pit == prev_raw_.end()) continue;
    const raw_latency_sample &p = pit->second;
    dit->second->read_latency = avg_latency_ms(s.read_ticks, p.read_ticks, s.read_ops, p.read_ops, frequency);
    dit->second->write_latency = avg_latency_ms(s.write_ticks, p.write_ticks, s.write_ops, p.write_ops, frequency);
    dit->second->total_latency = avg_latency_ms(s.transfer_ticks, p.transfer_ticks, s.transfer_ops, p.transfer_ops, frequency);
    // 64-bit counters: one that went backwards (a volume re-mounted under the
    // same name) is no time rather than a near-2^64 jump.
    if (s.queue_time >= p.queue_time && s.timestamp_100ns > p.timestamp_100ns) {
      dit->second->avg_queue_length = average_queue_length(s.queue_time - p.queue_time, s.timestamp_100ns - p.timestamp_100ns);
    }
  }
  prev_raw_.swap(current);
}

bool disk_io_data::fetch(const threads::stop_signal *stop) {
  stored_data_ = false;
  if (!fetch_disk_io_) return false;
  // A stop mid-query surfaces as wmi_impl::wmi_aborted, which is not a
  // wmi_exception: it passes the handlers below untouched, so nothing is
  // stored and the collector sees a threads::stop_requested.
  const HANDLE abort_event = stop != nullptr ? stop->native_handle() : nullptr;

  disks_type disks;
  try {
    disks = query_perf(abort_event);
  } catch (const wmi_impl::wmi_exception &e) {
    if (e.get_code() == WBEM_E_INVALID_QUERY || e.get_code() == WBEM_E_NOT_FOUND) {
      fetch_disk_io_ = false;
      throw nsclient::nsclient_exception("Failed to fetch disk I/O metrics (performance counter not available), disabling...");
    }
    throw nsclient::nsclient_exception("Failed to fetch disk I/O metrics: " + e.reason());
  }

  // A latency failure must not take down the rates: keep the formatted data
  // and report the problem; on a permanent error stop querying the raw class.
  bool lost_totals = false;
  if (fetch_raw_) {
    try {
      try {
        apply_raw(disks, abort_event);
      } catch (const wmi_impl::wmi_exception &e) {
        // Perhaps it is only the totals that are not there.
        if (!fetch_totals_ || !is_permanent(e)) throw;
        fetch_totals_ = false;
        lost_totals = true;
        apply_raw(disks, abort_event);
      }
    } catch (const wmi_impl::wmi_exception &e) {
      if (is_permanent(e)) {
        fetch_raw_ = false;
        set(disks);
        throw nsclient::nsclient_exception(
            "Failed to fetch disk latency (raw performance counter not available), disabling latency and totals (rates still work)...");
      }
      set(disks);
      throw nsclient::nsclient_exception("Failed to fetch disk latency (rates still work): " + e.reason());
    }
  }
  set(disks);
  if (lost_totals) {
    throw nsclient::nsclient_exception(
        "Failed to fetch disk totals since boot (raw performance counter not available), disabling totals (rates and latency still work)...");
  }
  return true;
}

}  // namespace disk_io_check

namespace disk_device_check {

// Best-effort physical-disk device state. MSFT_PhysicalDisk carries
// media/health/serial/friendly-name; MSFT_Disk carries the offline/read-only
// flags. We key the MSFT_Disk lookup by disk number == MSFT_PhysicalDisk
// DeviceId (they line up on standard configurations). Any failure (namespace or
// class absent, e.g. very old Windows) yields an empty list rather than an error
// so check_disk_health still reports space + I/O.
devices_type query() {
  devices_type devices;
  std::map<long long, std::pair<bool, bool> > disk_flags;  // number -> (offline, readonly)
  try {
    wmi_impl::query dq("select Number, IsOffline, IsReadOnly from MSFT_Disk", "root\\Microsoft\\Windows\\Storage", "", "");
    wmi_impl::row_enumerator drow = dq.execute();
    while (drow.has_next()) {
      const wmi_impl::row r = drow.get_next();
      disk_flags[r.get_int("Number")] = std::make_pair(r.get_int("IsOffline") != 0, r.get_int("IsReadOnly") != 0);
    }
  } catch (const wmi_impl::wmi_exception &) {
    // MSFT_Disk unavailable: leave the offline/readonly flags at their defaults.
  }
  try {
    wmi_impl::query pq("select DeviceId, FriendlyName, SerialNumber, MediaType, HealthStatus from MSFT_PhysicalDisk", "root\\Microsoft\\Windows\\Storage", "",
                       "");
    wmi_impl::row_enumerator prow = pq.execute();
    while (prow.has_next()) {
      const wmi_impl::row r = prow.get_next();
      disk_device d;
      d.number = r.get_int("DeviceId");
      d.friendly_name = r.get_string("FriendlyName");
      d.serial = r.get_string("SerialNumber");
      d.media_type = disk_device::map_media_type(r.get_int("MediaType"));
      d.health_status = disk_device::map_health_status(r.get_int("HealthStatus"));
      const auto it = disk_flags.find(d.number);
      if (it != disk_flags.end()) {
        d.is_offline = it->second.first;
        d.is_readonly = it->second.second;
      }
      devices.push_back(d);
    }
  } catch (const wmi_impl::wmi_exception &) {
    // MSFT_PhysicalDisk / the Storage namespace is unavailable: no device rows.
  }
  return devices;
}

}  // namespace disk_device_check

namespace disk_free_check {

bool disk_free_data::fetch() {
  drives_type tmp;

  char buf[512];
  const DWORD len = GetLogicalDriveStringsA(sizeof(buf) - 1, buf);
  // A result at or past the buffer size is a required size, not a fill.
  if (len == 0 || len >= sizeof(buf) - 1) return false;

  for (const char *p = buf; *p; p += strlen(p) + 1) {
    std::string drive(p);
    const UINT type = GetDriveTypeA(drive.c_str());
    if (type != DRIVE_FIXED && type != DRIVE_REMOTE && type != DRIVE_RAMDISK) continue;

    ULARGE_INTEGER free_avail, total_bytes, total_free;
    if (!GetDiskFreeSpaceExA(drive.c_str(), &free_avail, &total_bytes, &total_free)) continue;

    disk_free d;
    // Strip trailing backslash: "C:\" -> "C:"
    d.name = drive;
    if (!d.name.empty() && d.name.back() == '\\') d.name.pop_back();
    d.total = static_cast<long long>(total_bytes.QuadPart);
    d.free = static_cast<long long>(total_free.QuadPart);
    d.user_free = static_cast<long long>(free_avail.QuadPart);
    tmp.push_back(d);
  }

  set(tmp);
  return true;
}

}  // namespace disk_free_check

// Busy time is measured here, and is what says a disk is saturated.
disk_io_check::load_thresholds disk_io_check::default_load_thresholds() { return {"percent_disk_time > 80", "percent_disk_time > 95"}; }
