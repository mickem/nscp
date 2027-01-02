// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// The sections of the `system` metrics bundle that publish what the kernel
// counts as it counts it, rather than what the collector averages: CPU time
// per mode, the load average, the counters of /proc/stat, every line of
// /proc/meminfo and the identity of the running system.
//
// Everything here is platform-neutral except the two readers marked "per
// platform", which live_source_linux.cpp and live_source_darwin.cpp define.
// A reader that has nothing to read returns an empty sample, and a builder
// given an empty sample publishes no section: a platform without the data
// shows no metric rather than a zero.

#include <boost/optional.hpp>
#include <map>
#include <nscapi/protobuf/metrics.hpp>
#include <string>
#include <utility>
#include <vector>

#include "check_os_version.h"
#include "collector_source.h"

namespace system_metrics {

// ---- CPU time per mode ------------------------------------------------------

// The cumulative CPU time of one row of collector_source::read_cpu_times(),
// split the way the kernel splits it. `core` is -1 for the aggregate row.
// `modes` holds only what the platform measures, in a fixed order: user, nice,
// system and idle everywhere, plus iowait, irq, softirq and steal on Linux.
//
// Unlike collector_calc::cpu_seconds nothing is added up: `user` is without
// nice and `system` without the interrupt time, so the modes of a row sum to
// the time the row has existed.
struct cpu_mode_seconds {
  int core = -1;
  std::vector<std::pair<std::string, double> > modes;
};

// The kernel does not promise that these counts only grow. iowait is charged
// to whichever CPU the task last ran on and taken back when it wakes
// elsewhere, idle can step back on a tickless kernel, and steal has gone
// backwards under more than one hypervisor. A counter that falls reads as a
// restart to everything that takes a rate of it, so this remembers the highest
// value published per row and mode, and the counter holds still across a dip
// instead of dropping.
class high_water {
 public:
  unsigned long long hold(const std::string &series, unsigned long long value);

 private:
  std::map<std::string, unsigned long long> seen_;
};

// `held` may be null, which publishes the counts as read. A row whose
// counters are 32-bit (Darwin) is never held: there a fall is the counter
// wrapping, which is a restart, and holding it would freeze the counter until
// it had climbed all the way back.
std::vector<cpu_mode_seconds> to_cpu_mode_seconds(const std::map<std::string, collector_source::cpu_times> &times, double ticks_per_second, high_water *held);

// system.cpu.<core>.time.<mode>, one counter family labelled by core and mode.
// Appended to the existing `cpu` section.
void build_cpu_time_metrics(PB::Metrics::MetricsBundle *cpu, const std::vector<cpu_mode_seconds> &rows);

// ---- Load average -----------------------------------------------------------

struct load_sample {
  double load1 = 0;
  double load5 = 0;
  double load15 = 0;
};

// getloadavg(3), which Linux and Darwin both have. False when it fails.
bool read_load(load_sample &out);

// system.load.{load1,load5,load15}
void build_load_metrics(PB::Metrics::MetricsBundle *system, const load_sample &value);

// ---- Kernel counters --------------------------------------------------------

// The lines of /proc/stat that are not a CPU row. Each is present only when
// the kernel printed it.
struct kernel_sample {
  boost::optional<unsigned long long> context_switches;  // ctxt
  boost::optional<unsigned long long> forks;             // processes
  boost::optional<unsigned long long> interrupts;        // first field of intr
  boost::optional<unsigned long long> boot_time;         // btime, seconds since the epoch
  boost::optional<unsigned long long> procs_running;
  boost::optional<unsigned long long> procs_blocked;

  // Whether anything the `kernel` section publishes was read (boot_time
  // belongs to the `uptime` section).
  bool has_counters() const { return context_switches || forks || interrupts || procs_running || procs_blocked; }
};

kernel_sample parse_proc_stat(const std::string &content);

// Per platform. Linux reads /proc/stat; Darwin keeps no unprivileged
// system-wide counterpart and returns an empty sample.
kernel_sample read_kernel_sample();

// system.kernel.{context_switches,forks,interrupts,procs_running,procs_blocked}
void build_kernel_metrics(PB::Metrics::MetricsBundle *system, const kernel_sample &value);

// ---- /proc/meminfo ----------------------------------------------------------

// One line of /proc/meminfo. `name` is the kernel's, with the characters a
// metric key cannot carry folded the way node_exporter folds them:
// `Active(anon)` is `Active_anon`. `value` is in bytes when `bytes` is set
// (the line carried a kB suffix) and a plain count otherwise (HugePages_Total).
struct meminfo_entry {
  std::string name;
  unsigned long long value = 0;
  bool bytes = false;
};

std::string meminfo_key(const std::string &name);
std::vector<meminfo_entry> parse_meminfo(const std::string &content);

// Per platform. Linux reads /proc/meminfo; Darwin has no such table and
// returns nothing.
std::vector<meminfo_entry> read_meminfo();

// system.meminfo.<Name>
void build_meminfo_metrics(PB::Metrics::MetricsBundle *system, const std::vector<meminfo_entry> &entries);

// ---- Operating system -------------------------------------------------------

struct uname_info {
  std::string sysname;
  std::string nodename;
  std::string release;
  std::string version;
  std::string machine;
};

// uname(2). False when it fails.
bool read_uname(uname_info &out);

// system.os.*: strings, which the OpenMetrics endpoint folds into one
// system_os_info series. Fields that are empty are left out.
void build_os_metrics(PB::Metrics::MetricsBundle *system, const uname_info &kernel, const os_version::os_release_info &release);

}  // namespace system_metrics
