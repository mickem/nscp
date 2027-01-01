// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Platform-neutral parts of the disk I/O / disk free subsystem: the metric
// builders, the thread-safe data holders' get/set, and the check_disk_io filter.
// The per-platform data acquisition (fetch) lives in check_disk_io_win.cpp /
// check_disk_io_linux.cpp.

#include "check_disk_io.hpp"

#include <algorithm>
#include <boost/thread/locks.hpp>
#include <map>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nsclient/nsclient_exception.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <parsers/where/format_functions.hpp>
#include <parsers/where/node.hpp>
#include <set>
#include <str/no_locale.hpp>

namespace disk_io_check {

void disk_io::build_metrics(PB::Metrics::MetricsBundle *section) const {
  using nscapi::metrics::for_instance;
  using nscapi::metrics::instance_scope;
  const instance_scope io = for_instance(section, name, "disk");
  // The eight rates carry no unit: they are already per-second values, and a
  // name ending in `_bytes` would claim the sample is a byte count.
  io.metric("read_bytes_per_sec").help("Bytes read per second").gauge(get_read_bytes_per_sec());
  io.metric("write_bytes_per_sec").help("Bytes written per second").gauge(get_write_bytes_per_sec());
  io.metric("reads_per_sec").help("Read operations per second").gauge(get_reads_per_sec());
  io.metric("writes_per_sec").help("Write operations per second").gauge(get_writes_per_sec());
  io.metric("queue_length").help("Requests queued on the disk").gauge(queue_length);
  io.metric("percent_disk_time").help("Share of the interval the disk was busy").gauge(percent_disk_time);
  io.metric("percent_idle_time").help("Share of the interval the disk was idle").gauge(percent_idle_time);
  io.metric("split_io_per_sec").help("Split I/O operations per second").gauge(split_io_per_sec);
  io.metric("read_latency").help("Average time one read took over the interval").unit("milliseconds").gauge(read_latency);
  io.metric("write_latency").help("Average time one write took over the interval").unit("milliseconds").gauge(write_latency);
  io.metric("total_latency").help("Average time one operation took over the interval").unit("milliseconds").gauge(total_latency);
  io.metric("avg_queue_length").help("Average number of requests outstanding on the disk over the interval").gauge(avg_queue_length);
  // The counters, for rate(). Not on the sum: it falls when a disk is
  // detached, which a reader takes for a restart.
  if (!since_boot || name == "_Total") return;
  const totals &t = since_boot.value();
  io.metric("read_bytes").help("Bytes read since boot").unit("bytes").counter(t.read_bytes);
  io.metric("write_bytes").help("Bytes written since boot").unit("bytes").counter(t.write_bytes);
  io.metric("reads").help("Read operations since boot").counter(t.reads);
  io.metric("writes").help("Write operations since boot").counter(t.writes);
  io.metric("read_time").help("Time spent on reads since boot, added up over reads served side by side").unit("milliseconds").counter(t.read_ms);
  io.metric("write_time").help("Time spent on writes since boot, added up over writes served side by side").unit("milliseconds").counter(t.write_ms);
  if (t.busy_ms) io.metric("busy_time").help("Time the disk had anything outstanding since boot").unit("milliseconds").counter(t.busy_ms.value());
}

double average_queue_length(const unsigned long long busy_delta, const unsigned long long wall_delta) {
  if (wall_delta == 0) return 0.0;
  return static_cast<double>(busy_delta) / static_cast<double>(wall_delta);
}

disks_type disk_io_data::get() {
  const boost::shared_lock<boost::shared_mutex> read_lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!read_lock.owns_lock()) throw nsclient::nsclient_exception("Failed to get mutex for reading disk I/O data");
  return disks_;
}
void disk_io_data::set(const disks_type &disks) {
  const boost::unique_lock<boost::shared_mutex> write_lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!write_lock.owns_lock()) throw nsclient::nsclient_exception("Failed to get mutex for writing disk I/O data");
  disks_ = disks;
  stored_data_ = true;
}

namespace check {

typedef disk_io filter_obj;

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj>> native_context;
struct filter_obj_handler : native_context {
  filter_obj_handler();
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter_type;

filter_obj_handler::filter_obj_handler() {
  registry_.add_string_var("name", &filter_obj::get_name, "Logical disk name (e.g. C:, D:, _Total)");

  // Decimals, as a quiet disk does less than one operation a second. The text
  // is given because a bare double is cut to six digits.
  const auto value = [](double (filter_obj::*get)() const) {
    return [get](const std::shared_ptr<filter_obj> &obj) { return boost::optional<double>(((*obj).*get)()); };
  };
  const auto text = [](double (filter_obj::*get)() const) {
    return [get](const std::shared_ptr<filter_obj> &obj) { return str::no_locale::shortest(((*obj).*get)()); };
  };
  registry_.add_int_var("read_bytes_per_sec", &filter_obj::get_read_bytes_per_sec, "Bytes read per second")
      .add_int_var("write_bytes_per_sec", &filter_obj::get_write_bytes_per_sec, "Bytes written per second")
      .add_int_var("total_bytes_per_sec", &filter_obj::get_total_bytes_per_sec, "Total bytes per second (read + write)")
      .add_optional_float_var("reads_per_sec", value(&filter_obj::get_reads_per_sec), text(&filter_obj::get_reads_per_sec), "", "Read IOPS")
      .add_optional_float_var("writes_per_sec", value(&filter_obj::get_writes_per_sec), text(&filter_obj::get_writes_per_sec), "", "Write IOPS")
      .add_optional_float_var("iops", value(&filter_obj::get_iops), text(&filter_obj::get_iops), "", "Total IOPS (reads + writes)")
      .add_int_var("queue_length", &filter_obj::get_queue_length, "Current disk queue length")
      // Suffixed like the latencies below. percent_disk_time is this check's
      // primary metric and keeps the bare perf-syntax alias; every other
      // keyword adds its own name, so they stop sharing one label - two
      // metrics under one label survive in Icinga but collapse into a single
      // series in anything that keys by it (#1392).
      .add_int_perf("", "", "_queue_length")
      .add_int_var("percent_disk_time", &filter_obj::get_percent_disk_time, "Percent of time the disk is busy")
      .add_int_perf("%")
      .add_int_var("percent_idle_time", &filter_obj::get_percent_idle_time, "Percent of time the disk is idle")
      .add_int_var("split_io_per_sec", &filter_obj::get_split_io_per_sec, "Split I/O operations per second")
      .add_float("read_latency", &filter_obj::get_read_latency, "Average read latency in milliseconds (over the collection interval)")
      .add_float_perf("ms", "", "_read_latency")
      .add_float("write_latency", &filter_obj::get_write_latency, "Average write latency in milliseconds (over the collection interval)")
      .add_float_perf("ms", "", "_write_latency")
      .add_float("total_latency", &filter_obj::get_total_latency, "Average latency per I/O (read + write) in milliseconds (over the collection interval)")
      .add_float_perf("ms", "", "_total_latency");

  typedef disk_io::totals totals;
  const auto total = [](long long totals::*member) { return [member](const std::shared_ptr<filter_obj> &obj) { return obj->get_since_boot(member); }; };
  registry_.add_optional_int_var("read_bytes_total", total(&totals::read_bytes), "unknown", "Bytes read since boot")
      .add_optional_int_var("write_bytes_total", total(&totals::write_bytes), "unknown", "Bytes written since boot")
      .add_optional_int_var("reads_total", total(&totals::reads), "unknown", "Read operations since boot")
      .add_optional_int_var("writes_total", total(&totals::writes), "unknown", "Write operations since boot")
      .add_optional_int_var("read_time_total", total(&totals::read_ms), "unknown",
                            "Milliseconds spent on reads since boot, added up over reads served side by side")
      .add_optional_int_var("write_time_total", total(&totals::write_ms), "unknown",
                            "Milliseconds spent on writes since boot, added up over writes served side by side")
      .add_optional_int_var(
          "busy_time_total", [](const std::shared_ptr<filter_obj> &obj) { return obj->get_busy_time_total(); }, "unknown",
          "Milliseconds the disk had anything outstanding since boot (Linux; unknown elsewhere and on _Total)");

  // Byte rates are the norm here and the filter grammar has no arithmetic, so
  // without these a template can only print the raw count (#1392).
  parsers::where::format_functions::register_format_functions(registry_);
}

void check_disk_io(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, disks_type data) {
  modern_filter::data_container mdata;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, mdata);

  filter_type filter;
  const load_thresholds load = default_load_thresholds();
  filter_helper.add_options(load.warning, load.critical, "name != '_Total'", filter.get_filter_syntax(), "critical");
  filter_helper.add_short_threshold("percent_disk_time", modern_filter::shorthand::above, modern_filter::shorthand::unit_percent_number, "80", "95");
  filter_helper.add_syntax("${status}: ${list}",
                           "${name}: ${percent_disk_time}% busy, read=${read_bytes_per_sec}B/s write=${write_bytes_per_sec}B/s q=${queue_length}", "${name}",
                           "", "%(status): All disk I/O seems ok.");

  if (!filter_helper.parse_options()) return;

  if (!filter_helper.build_filter(filter)) return;
  for (const disk_io &d : data) {
    std::shared_ptr<filter_obj> record(new filter_obj(d));
    filter.match(record);
  }
  filter_helper.post_process(filter);
}

}  // namespace check

}  // namespace disk_io_check

namespace disk_free_check {

void disk_free::build_metrics(PB::Metrics::MetricsBundle *section, const used_history::changes *changes) const {
  using nscapi::metrics::for_instance;
  using nscapi::metrics::instance_scope;
  const instance_scope vol = for_instance(section, name, "drive");
  vol.metric("total").help("Size of the volume").unit("bytes").gauge(total);
  vol.metric("free").help("Free space on the volume").unit("bytes").gauge(free);
  vol.metric("used").help("Used space on the volume").unit("bytes").gauge(total - free);
  vol.metric("user_free").help("Free space the querying user may actually use, after quotas").unit("bytes").gauge(user_free);
  // The OpenMetrics renderer leaves a `_pct` name alone, so the unit describes
  // the value without moving the family these two shipped under.
  vol.metric("free_pct").help("Free space as a share of the volume").unit("percent").gauge(get_free_pct());
  vol.metric("used_pct").help("Used space as a share of the volume").unit("percent").gauge(get_used_pct());
  // Gauges: space is freed as well as used. Absent, not 0, until the
  // collector has a sample a full window old (see used_history.hpp).
  if (changes != nullptr && changes->change_1h)
    vol.metric("used_change_1h").help("Change in used space over the last hour (negative when space was freed)").unit("bytes").gauge(changes->change_1h.value());
  if (changes != nullptr && changes->change_24h)
    vol.metric("used_change_24h").help("Change in used space over the last 24 hours (negative when space was freed)").unit("bytes").gauge(changes->change_24h.value());
}

bool metrics_total(const drives_type &drives, disk_free &total) {
  disk_free sum;
  sum.name = "total";
  std::set<unsigned long long> filesystems;
  std::set<std::string> devices;
  struct pooled {
    long long used = 0;
    long long free = 0;
    long long user_free = 0;
  };
  std::map<std::string, pooled> pools;
  bool any = false;
  for (const disk_free &d : drives) {
    if (d.name == "total") return false;
    if (d.total <= 0) continue;
    // Both sets are fed before either skips, so a mount is remembered by its
    // device and its id even when only one of them marks it as a repeat.
    // Only a path names a device: a device-less mount's source is a label
    // ("s3fs", "tmpfs") that unrelated filesystems share.
    const bool new_fs = d.fs_id == 0 || filesystems.insert(d.fs_id).second;
    const bool new_device = d.source.empty() || d.source[0] != '/' || devices.insert(d.source).second;
    if (!new_fs || !new_device) continue;
    if (!d.pool.empty()) {
      // Each dataset reports the pool's free space as its own free space, and
      // what it has used plus that as its size. So: used adds up, free is the
      // pool's - the largest any dataset sees, a quota showing one less.
      pooled &p = pools[d.pool];
      p.used += d.total - d.free;
      p.free = (std::max)(p.free, d.free);
      p.user_free = (std::max)(p.user_free, d.user_free);
      any = true;
      continue;
    }
    sum.total += d.total;
    sum.free += d.free;
    sum.user_free += d.user_free;
    any = true;
  }
  if (!any) return false;
  for (const std::pair<const std::string, pooled> &p : pools) {
    sum.total += p.second.used + p.second.free;
    sum.free += p.second.free;
    sum.user_free += p.second.user_free;
  }
  total = sum;
  return true;
}

void disk_free_data::set(const drives_type &drives) {
  const boost::unique_lock<boost::shared_mutex> write_lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!write_lock.owns_lock()) throw nsclient::nsclient_exception("Failed to get mutex for writing disk free data");
  drives_ = drives;
}

drives_type disk_free_data::get() {
  const boost::shared_lock<boost::shared_mutex> read_lock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!read_lock.owns_lock()) throw nsclient::nsclient_exception("Failed to get mutex for writing disk free data");
  return drives_;
}

}  // namespace disk_free_check
