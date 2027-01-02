// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "system_metrics.h"

#include <stdlib.h>
#include <sys/utsname.h>

#include <algorithm>
#include <locale>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <sstream>

namespace system_metrics {

// ---- CPU time per mode ------------------------------------------------------

unsigned long long high_water::hold(const std::string &row, const unsigned long long value) {
  unsigned long long &seen = seen_[row];
  if (value > seen) seen = value;
  return seen;
}

std::vector<cpu_mode_seconds> to_cpu_mode_seconds(const std::map<std::string, collector_source::cpu_times> &times, const double ticks_per_second,
                                                  high_water *iowait) {
  std::vector<cpu_mode_seconds> result;
  if (ticks_per_second <= 0) return result;
  const auto seconds = [ticks_per_second](const unsigned long long ticks) { return static_cast<double>(ticks) / ticks_per_second; };
  for (const auto &entry : times) {
    const int index = collector_source::core_index(entry.first);
    if (index < -1) continue;
    const collector_source::cpu_times &t = entry.second;
    cpu_mode_seconds row;
    row.core = index;
    row.modes.emplace_back("user", seconds(t.user));
    row.modes.emplace_back("nice", seconds(t.nice));
    row.modes.emplace_back("system", seconds(t.system));
    row.modes.emplace_back("idle", seconds(t.idle));
    if (t.kernel_modes) {
      row.modes.emplace_back("iowait", seconds(iowait == nullptr ? t.iowait : iowait->hold(entry.first, t.iowait)));
      row.modes.emplace_back("irq", seconds(t.irq));
      row.modes.emplace_back("softirq", seconds(t.softirq));
      row.modes.emplace_back("steal", seconds(t.steal));
    }
    result.push_back(row);
  }
  std::sort(result.begin(), result.end(), [](const cpu_mode_seconds &a, const cpu_mode_seconds &b) { return a.core < b.core; });
  return result;
}

void build_cpu_time_metrics(PB::Metrics::MetricsBundle *cpu, const std::vector<cpu_mode_seconds> &rows) {
  using nscapi::metrics::core_label;
  using nscapi::metrics::metric;
  for (const cpu_mode_seconds &row : rows) {
    // The spelling the rest of the section keys a core by.
    const std::string name = row.core < 0 ? "total" : "core_" + std::to_string(row.core);
    for (const std::pair<std::string, double> &mode : row.modes) {
      metric(cpu, "time")
          .key(name + ".time." + mode.first)
          .label("core", core_label(name))
          .label("mode", mode.first)
          .help("CPU time spent in each mode since boot")
          .unit("seconds")
          .counter(mode.second);
    }
  }
}

// ---- Load average -----------------------------------------------------------

bool read_load(load_sample &out) {
  double averages[3] = {0, 0, 0};
  if (getloadavg(averages, 3) != 3) return false;
  out.load1 = averages[0];
  out.load5 = averages[1];
  out.load15 = averages[2];
  return true;
}

void build_load_metrics(PB::Metrics::MetricsBundle *system, const load_sample &value) {
  using nscapi::metrics::describe;
  using nscapi::metrics::metric;
  PB::Metrics::MetricsBundle *section = system->add_children();
  section->set_key("load");
  describe(section, "The load average: how many tasks were running or waiting to run");
  metric(section, "load1").help("Load average over the last minute").gauge(value.load1);
  metric(section, "load5").help("Load average over the last 5 minutes").gauge(value.load5);
  metric(section, "load15").help("Load average over the last 15 minutes").gauge(value.load15);
}

// ---- Kernel counters --------------------------------------------------------

kernel_sample parse_proc_stat(const std::string &content) {
  kernel_sample out;
  std::istringstream lines(content);
  std::string line;
  while (std::getline(lines, line)) {
    std::istringstream is(line);
    is.imbue(std::locale::classic());
    std::string key;
    unsigned long long value = 0;
    // A line whose first field is not a number (a CPU row is, but its key
    // matches nothing below) is skipped rather than read as zero.
    if (!(is >> key >> value)) continue;
    if (key == "ctxt") {
      out.context_switches = value;
    } else if (key == "processes") {
      out.forks = value;
    } else if (key == "intr") {
      out.interrupts = value;
    } else if (key == "btime") {
      out.boot_time = value;
    } else if (key == "procs_running") {
      out.procs_running = value;
    } else if (key == "procs_blocked") {
      out.procs_blocked = value;
    }
  }
  return out;
}

void build_kernel_metrics(PB::Metrics::MetricsBundle *system, const kernel_sample &value) {
  using nscapi::metrics::describe;
  using nscapi::metrics::metric;
  if (!value.has_counters()) return;
  PB::Metrics::MetricsBundle *section = system->add_children();
  section->set_key("kernel");
  describe(section, "What the kernel counts for the whole system: context switches, forks, interrupts and the run queue");
  if (value.context_switches) metric(section, "context_switches").help("Context switches since boot").counter(value.context_switches.value());
  if (value.forks) metric(section, "forks").help("Processes and threads created since boot").counter(value.forks.value());
  if (value.interrupts) metric(section, "interrupts").help("Interrupts serviced since boot").counter(value.interrupts.value());
  if (value.procs_running) metric(section, "procs_running").help("Tasks running or ready to run right now").gauge(value.procs_running.value());
  if (value.procs_blocked) metric(section, "procs_blocked").help("Tasks blocked waiting for I/O right now").gauge(value.procs_blocked.value());
}

// ---- /proc/meminfo ----------------------------------------------------------

std::string meminfo_key(const std::string &name) {
  std::string out;
  out.reserve(name.size());
  for (const char c : name) {
    const bool legal = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    if (legal) {
      out += c;
    } else if (!out.empty() && out[out.size() - 1] != '_') {
      out += '_';
    }
  }
  while (!out.empty() && out[out.size() - 1] == '_') out.erase(out.size() - 1);
  return out;
}

std::vector<meminfo_entry> parse_meminfo(const std::string &content) {
  std::vector<meminfo_entry> out;
  std::istringstream lines(content);
  std::string line;
  while (std::getline(lines, line)) {
    const std::string::size_type colon = line.find(':');
    if (colon == std::string::npos) continue;
    meminfo_entry entry;
    entry.name = meminfo_key(line.substr(0, colon));
    if (entry.name.empty()) continue;
    std::istringstream is(line.substr(colon + 1));
    is.imbue(std::locale::classic());
    if (!(is >> entry.value)) continue;
    std::string unit;
    if ((is >> unit) && unit == "kB") {
      entry.bytes = true;
      entry.value *= 1024;
    }
    // A name the kernel printed twice would be two metrics on one key.
    const bool seen = std::any_of(out.begin(), out.end(), [&entry](const meminfo_entry &e) { return e.name == entry.name; });
    if (!seen) out.push_back(entry);
  }
  return out;
}

void build_meminfo_metrics(PB::Metrics::MetricsBundle *system, const std::vector<meminfo_entry> &entries) {
  using nscapi::metrics::describe;
  using nscapi::metrics::metric;
  if (entries.empty()) return;
  PB::Metrics::MetricsBundle *section = system->add_children();
  section->set_key("meminfo");
  describe(section, "A line of /proc/meminfo, under the kernel's own name for it");
  for (const meminfo_entry &entry : entries) {
    if (entry.bytes) {
      metric(section, entry.name).unit("bytes").gauge(entry.value);
    } else {
      metric(section, entry.name).gauge(entry.value);
    }
  }
}

// ---- Operating system -------------------------------------------------------

bool read_uname(uname_info &out) {
  struct utsname name;
  if (uname(&name) != 0) return false;
  out.sysname = name.sysname;
  out.nodename = name.nodename;
  out.release = name.release;
  out.version = name.version;
  out.machine = name.machine;
  return true;
}

void build_os_metrics(PB::Metrics::MetricsBundle *system, const uname_info &kernel, const os_version::os_release_info &release) {
  using nscapi::metrics::describe;
  using nscapi::metrics::metric;
  std::vector<std::pair<std::string, std::string> > fields;
  const auto add = [&fields](const std::string &key, const std::string &value) {
    if (!value.empty()) fields.emplace_back(key, value);
  };
  add("sysname", kernel.sysname);
  add("release", kernel.release);
  add("version", kernel.version);
  add("machine", kernel.machine);
  add("nodename", kernel.nodename);
  add("distribution", release.distribution);
  add("distribution_name", release.distribution_name);
  add("distribution_version", release.version);
  add("pretty_name", release.pretty);
  if (fields.empty()) return;
  PB::Metrics::MetricsBundle *section = system->add_children();
  section->set_key("os");
  // One description for the lot: the strings become the labels of a single
  // info series, whose help is the first string's, so a help per field would
  // describe the whole series as "the name of the kernel".
  describe(section, "Which kernel and distribution the host runs");
  for (const std::pair<std::string, std::string> &field : fields) {
    metric(section, field.first).info(field.second);
  }
}

}  // namespace system_metrics
