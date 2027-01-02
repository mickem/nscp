// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "system_metrics.h"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

std::map<std::string, const PB::Metrics::Metric *> by_key(const PB::Metrics::MetricsBundle &section) {
  std::map<std::string, const PB::Metrics::Metric *> out;
  for (const PB::Metrics::Metric &m : section.value()) out[m.key()] = &m;
  return out;
}

std::map<std::string, std::string> labels_of(const PB::Metrics::Metric &m) {
  std::map<std::string, std::string> out;
  for (const PB::Common::KeyValue &dim : m.dims()) out[dim.key()] = dim.value();
  return out;
}

double seconds_of(const system_metrics::cpu_mode_seconds &row, const std::string &mode) {
  for (const std::pair<std::string, double> &m : row.modes) {
    if (m.first == mode) return m.second;
  }
  return -1;
}

// A two-core /proc/stat, cut down to the lines that matter.
const char *const proc_stat =
    "cpu  1000 20 300 40000 500 6 70 8 0 0\n"
    "cpu0 600 10 200 20000 300 4 40 5 0 0\n"
    "cpu1 400 10 100 20000 200 2 30 3 0 0\n"
    "intr 987654 12 0 0 0 0 0 0 0 1 0\n"
    "ctxt 4242424\n"
    "btime 1767312000\n"
    "processes 31337\n"
    "procs_running 3\n"
    "procs_blocked 1\n"
    "softirq 55555 1 2 3 4 5 6 7 8 9 10\n";

collector_source::cpu_times row(const std::string &name, const unsigned long long user, const unsigned long long nice, const unsigned long long system,
                                const unsigned long long idle, const unsigned long long iowait) {
  collector_source::cpu_times t;
  t.name = name;
  t.user = user;
  t.nice = nice;
  t.system = system;
  t.idle = idle;
  t.iowait = iowait;
  t.irq = 6;
  t.softirq = 70;
  t.steal = 8;
  return t;
}

}  // namespace

// ---- CPU time per mode ------------------------------------------------------

TEST(SystemMetrics, CpuModesAreReportedApartAndInSeconds) {
  std::map<std::string, collector_source::cpu_times> times;
  times["cpu"] = row("cpu", 1000, 20, 300, 40000, 500);
  times["cpu0"] = row("cpu0", 600, 10, 200, 20000, 300);
  times["cpu10"] = row("cpu10", 400, 10, 100, 20000, 200);
  times["cpu2"] = row("cpu2", 1, 1, 1, 1, 1);

  const std::vector<system_metrics::cpu_mode_seconds> rows = system_metrics::to_cpu_mode_seconds(times, 100, nullptr);
  ASSERT_EQ(rows.size(), 4u);
  // The aggregate first, then the cores by number rather than by name.
  EXPECT_EQ(rows[0].core, -1);
  EXPECT_EQ(rows[1].core, 0);
  EXPECT_EQ(rows[2].core, 2);
  EXPECT_EQ(rows[3].core, 10);
  // user is without nice, and system without the interrupt time.
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "user"), 10.0);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "nice"), 0.2);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "system"), 3.0);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "idle"), 400.0);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "iowait"), 5.0);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "irq"), 0.06);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "softirq"), 0.7);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "steal"), 0.08);
  EXPECT_EQ(rows[0].modes.size(), 8u);
}

TEST(SystemMetrics, ARowThatIsNotACpuAndAnUnknownTickRateGiveNothing) {
  std::map<std::string, collector_source::cpu_times> times;
  times["intr"] = row("intr", 1, 1, 1, 1, 1);
  EXPECT_TRUE(system_metrics::to_cpu_mode_seconds(times, 100, nullptr).empty());
  times["cpu0"] = row("cpu0", 1, 1, 1, 1, 1);
  EXPECT_TRUE(system_metrics::to_cpu_mode_seconds(times, 0, nullptr).empty());
}

// Darwin folds the kernel's finer modes into the four it reports, so they are
// left out rather than published as zero.
TEST(SystemMetrics, APlatformWithoutTheKernelModesPublishesFour) {
  std::map<std::string, collector_source::cpu_times> times;
  times["cpu0"] = row("cpu0", 600, 10, 200, 20000, 0);
  times["cpu0"].kernel_modes = false;
  const std::vector<system_metrics::cpu_mode_seconds> rows = system_metrics::to_cpu_mode_seconds(times, 100, nullptr);
  ASSERT_EQ(rows.size(), 1u);
  ASSERT_EQ(rows[0].modes.size(), 4u);
  EXPECT_EQ(rows[0].modes[0].first, "user");
  EXPECT_EQ(rows[0].modes[3].first, "idle");
}

// The kernel takes iowait back from a core, steps idle back on a tickless
// kernel and has let steal fall under a hypervisor; a counter may not follow.
TEST(SystemMetrics, NoModeFallsWhenTheKernelTakesTimeBack) {
  system_metrics::high_water held;
  std::map<std::string, collector_source::cpu_times> times;
  times["cpu0"] = row("cpu0", 1, 1, 1, 2000, 500);
  times["cpu1"] = row("cpu1", 1, 1, 1, 2000, 100);
  EXPECT_DOUBLE_EQ(seconds_of(system_metrics::to_cpu_mode_seconds(times, 100, &held)[0], "iowait"), 5.0);

  times["cpu0"].iowait = 450;
  times["cpu0"].idle = 1990;
  times["cpu0"].steal = 2;
  times["cpu1"].iowait = 150;
  std::vector<system_metrics::cpu_mode_seconds> rows = system_metrics::to_cpu_mode_seconds(times, 100, &held);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "iowait"), 5.0);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "idle"), 20.0);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "steal"), 0.08);
  // Per row and per mode: one dip holds nothing else back.
  EXPECT_DOUBLE_EQ(seconds_of(rows[1], "iowait"), 1.5);
  EXPECT_DOUBLE_EQ(seconds_of(rows[1], "idle"), 20.0);

  times["cpu0"].iowait = 520;
  times["cpu0"].idle = 2100;
  rows = system_metrics::to_cpu_mode_seconds(times, 100, &held);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "iowait"), 5.2);
  EXPECT_DOUBLE_EQ(seconds_of(rows[0], "idle"), 21.0);
}

// A 32-bit counter that falls has wrapped. Held, it would stand still until
// it had climbed all the way back; published as read, it is a restart.
TEST(SystemMetrics, AWrappingCounterIsNotHeld) {
  system_metrics::high_water held;
  std::map<std::string, collector_source::cpu_times> times;
  times["cpu0"] = row("cpu0", 4000000000ull, 1, 1, 1, 0);
  times["cpu0"].counters_32bit = true;
  times["cpu0"].kernel_modes = false;
  EXPECT_DOUBLE_EQ(seconds_of(system_metrics::to_cpu_mode_seconds(times, 100, &held)[0], "user"), 40000000.0);
  times["cpu0"].user = 500;
  EXPECT_DOUBLE_EQ(seconds_of(system_metrics::to_cpu_mode_seconds(times, 100, &held)[0], "user"), 5.0);
}

TEST(SystemMetrics, CpuTimeIsOneCounterFamilyLabelledByCoreAndMode) {
  std::map<std::string, collector_source::cpu_times> times;
  times["cpu"] = row("cpu", 1000, 20, 300, 40000, 500);
  times["cpu0"] = row("cpu0", 600, 10, 200, 20000, 300);

  PB::Metrics::MetricsBundle cpu;
  system_metrics::build_cpu_time_metrics(&cpu, system_metrics::to_cpu_mode_seconds(times, 100, nullptr));
  ASSERT_EQ(cpu.value_size(), 16);
  const std::map<std::string, const PB::Metrics::Metric *> m = by_key(cpu);

  // The key follows the section's spelling of a core; the labels carry the
  // bare number and the mode, and every sample names the same family.
  ASSERT_EQ(m.count("core_0.time.user"), 1u);
  const PB::Metrics::Metric &user = *m.at("core_0.time.user");
  ASSERT_TRUE(user.has_counter_value());
  EXPECT_DOUBLE_EQ(user.counter_value().value(), 6.0);
  EXPECT_EQ(user.alias(), "time");
  EXPECT_EQ(user.unit(), "seconds");
  EXPECT_EQ(labels_of(user), (std::map<std::string, std::string>{{"core", "0"}, {"mode", "user"}}));

  ASSERT_EQ(m.count("total.time.iowait"), 1u);
  EXPECT_EQ(labels_of(*m.at("total.time.iowait")), (std::map<std::string, std::string>{{"core", "total"}, {"mode", "iowait"}}));
  EXPECT_DOUBLE_EQ(m.at("total.time.iowait")->counter_value().value(), 5.0);
}

// ---- Load average -----------------------------------------------------------

TEST(SystemMetrics, LoadIsThreeGauges) {
  system_metrics::load_sample load;
  load.load1 = 0.52;
  load.load5 = 0.58;
  load.load15 = 0.59;
  PB::Metrics::MetricsBundle system;
  system_metrics::build_load_metrics(&system, load);
  ASSERT_EQ(system.children_size(), 1);
  EXPECT_EQ(system.children(0).key(), "load");
  const std::map<std::string, const PB::Metrics::Metric *> m = by_key(system.children(0));
  ASSERT_EQ(m.size(), 3u);
  ASSERT_TRUE(m.at("load1")->has_gauge_value());
  EXPECT_DOUBLE_EQ(m.at("load1")->gauge_value().value(), 0.52);
  EXPECT_DOUBLE_EQ(m.at("load5")->gauge_value().value(), 0.58);
  EXPECT_DOUBLE_EQ(m.at("load15")->gauge_value().value(), 0.59);
}

TEST(SystemMetrics, TheLoadOfThisHostIsReadable) {
  system_metrics::load_sample load;
  ASSERT_TRUE(system_metrics::read_load(load));
  EXPECT_GE(load.load1, 0.0);
  EXPECT_GE(load.load15, 0.0);
}

// ---- Kernel counters --------------------------------------------------------

TEST(SystemMetrics, ParsesTheCountersOfProcStat) {
  const system_metrics::kernel_sample k = system_metrics::parse_proc_stat(proc_stat);
  ASSERT_TRUE(k.has_counters());
  EXPECT_EQ(k.context_switches.value(), 4242424ull);
  EXPECT_EQ(k.forks.value(), 31337ull);
  // The first field of the line, which is the sum of the ones after it.
  EXPECT_EQ(k.interrupts.value(), 987654ull);
  EXPECT_EQ(k.boot_time.value(), 1767312000ull);
  EXPECT_EQ(k.procs_running.value(), 3ull);
  EXPECT_EQ(k.procs_blocked.value(), 1ull);
}

TEST(SystemMetrics, ALineTheKernelDidNotPrintIsAbsentRatherThanZero) {
  const system_metrics::kernel_sample k = system_metrics::parse_proc_stat("cpu  1 2 3 4\nctxt 7\nprocesses not-a-number\n");
  EXPECT_TRUE(k.has_counters());
  EXPECT_EQ(k.context_switches.value(), 7ull);
  EXPECT_FALSE(k.forks);
  EXPECT_FALSE(k.interrupts);
  EXPECT_FALSE(k.boot_time);
  EXPECT_FALSE(k.procs_running);

  EXPECT_FALSE(system_metrics::parse_proc_stat("").has_counters());
  // The boot time alone belongs to the uptime section.
  EXPECT_FALSE(system_metrics::parse_proc_stat("btime 1767312000\n").has_counters());
}

TEST(SystemMetrics, KernelCountersAreCountersAndTheRunQueueIsAGauge) {
  PB::Metrics::MetricsBundle system;
  system_metrics::build_kernel_metrics(&system, system_metrics::parse_proc_stat(proc_stat));
  ASSERT_EQ(system.children_size(), 1);
  EXPECT_EQ(system.children(0).key(), "kernel");
  const std::map<std::string, const PB::Metrics::Metric *> m = by_key(system.children(0));
  ASSERT_EQ(m.size(), 5u);
  EXPECT_TRUE(m.at("context_switches")->has_counter_value());
  EXPECT_DOUBLE_EQ(m.at("context_switches")->counter_value().value(), 4242424.0);
  EXPECT_TRUE(m.at("forks")->has_counter_value());
  EXPECT_TRUE(m.at("interrupts")->has_counter_value());
  EXPECT_TRUE(m.at("procs_running")->has_gauge_value());
  EXPECT_DOUBLE_EQ(m.at("procs_running")->gauge_value().value(), 3.0);
  EXPECT_TRUE(m.at("procs_blocked")->has_gauge_value());
  for (const auto &entry : m) EXPECT_FALSE(entry.second->desc().empty()) << entry.first;
}

TEST(SystemMetrics, NoKernelSectionWithoutCounters) {
  PB::Metrics::MetricsBundle system;
  system_metrics::build_kernel_metrics(&system, system_metrics::kernel_sample());
  EXPECT_EQ(system.children_size(), 0);
}

// ---- /proc/meminfo ----------------------------------------------------------

TEST(SystemMetrics, MeminfoNamesFoldTheWayAKeyNeeds) {
  EXPECT_EQ(system_metrics::meminfo_key("MemTotal"), "MemTotal");
  EXPECT_EQ(system_metrics::meminfo_key("Active(anon)"), "Active_anon");
  EXPECT_EQ(system_metrics::meminfo_key("HugePages_Total"), "HugePages_Total");
  EXPECT_EQ(system_metrics::meminfo_key("  Odd  (name) "), "Odd_name");
  EXPECT_EQ(system_metrics::meminfo_key("()"), "");
}

TEST(SystemMetrics, ParsesMeminfoInBytesAndInCounts) {
  const std::vector<system_metrics::meminfo_entry> entries = system_metrics::parse_meminfo(
      "MemTotal:       16166056 kB\n"
      "MemAvailable:   12345678 kB\n"
      "Active(anon):     204800 kB\n"
      "HugePages_Total:       4\n"
      "Hugepagesize:       2048 kB\n"
      "Broken line without a colon\n"
      "NotANumber:     lots kB\n"
      "MemTotal:              1 kB\n");
  ASSERT_EQ(entries.size(), 5u);
  EXPECT_EQ(entries[0].name, "MemTotal");
  EXPECT_TRUE(entries[0].bytes);
  // The first reading of a name wins.
  EXPECT_EQ(entries[0].value, 16166056ull * 1024);
  EXPECT_EQ(entries[2].name, "Active_anon");
  EXPECT_EQ(entries[2].value, 204800ull * 1024);
  EXPECT_EQ(entries[3].name, "HugePages_Total");
  EXPECT_FALSE(entries[3].bytes);
  EXPECT_EQ(entries[3].value, 4ull);
  EXPECT_EQ(entries[4].name, "Hugepagesize");
  EXPECT_TRUE(entries[4].bytes);
}

TEST(SystemMetrics, MeminfoDeclaresBytesOnlyWhereTheKernelDid) {
  PB::Metrics::MetricsBundle system;
  system_metrics::build_meminfo_metrics(&system, system_metrics::parse_meminfo("MemTotal: 100 kB\nHugePages_Free: 2\n"));
  ASSERT_EQ(system.children_size(), 1);
  EXPECT_EQ(system.children(0).key(), "meminfo");
  EXPECT_FALSE(system.children(0).desc().empty());
  const std::map<std::string, const PB::Metrics::Metric *> m = by_key(system.children(0));
  ASSERT_EQ(m.size(), 2u);
  EXPECT_EQ(m.at("MemTotal")->unit(), "bytes");
  EXPECT_DOUBLE_EQ(m.at("MemTotal")->gauge_value().value(), 102400.0);
  EXPECT_EQ(m.at("HugePages_Free")->unit(), "");
  EXPECT_DOUBLE_EQ(m.at("HugePages_Free")->gauge_value().value(), 2.0);

  PB::Metrics::MetricsBundle empty;
  system_metrics::build_meminfo_metrics(&empty, std::vector<system_metrics::meminfo_entry>());
  EXPECT_EQ(empty.children_size(), 0);
}

// ---- Operating system -------------------------------------------------------

TEST(SystemMetrics, OsIsStringsAndLeavesOutWhatIsEmpty) {
  system_metrics::uname_info kernel;
  kernel.sysname = "Linux";
  kernel.release = "6.8.0-45-generic";
  kernel.machine = "x86_64";
  os_version::os_release_info release;
  release.distribution = "ubuntu";
  release.version = "24.04";
  release.pretty = "Ubuntu 24.04.1 LTS";

  PB::Metrics::MetricsBundle system;
  system_metrics::build_os_metrics(&system, kernel, release);
  ASSERT_EQ(system.children_size(), 1);
  EXPECT_EQ(system.children(0).key(), "os");
  const std::map<std::string, const PB::Metrics::Metric *> m = by_key(system.children(0));
  ASSERT_EQ(m.size(), 6u);
  // One help for the section, which every string inherits: they are the
  // labels of one series, not nine things to describe.
  EXPECT_FALSE(system.children(0).desc().empty());
  for (const auto &entry : m) {
    EXPECT_TRUE(entry.second->has_string_value()) << entry.first;
    EXPECT_TRUE(entry.second->desc().empty()) << entry.first;
  }
  EXPECT_EQ(m.at("sysname")->string_value().value(), "Linux");
  EXPECT_EQ(m.at("release")->string_value().value(), "6.8.0-45-generic");
  EXPECT_EQ(m.at("machine")->string_value().value(), "x86_64");
  EXPECT_EQ(m.at("distribution")->string_value().value(), "ubuntu");
  EXPECT_EQ(m.at("distribution_version")->string_value().value(), "24.04");
  EXPECT_EQ(m.at("pretty_name")->string_value().value(), "Ubuntu 24.04.1 LTS");
  EXPECT_EQ(m.count("nodename"), 0u);

  PB::Metrics::MetricsBundle nothing;
  system_metrics::build_os_metrics(&nothing, system_metrics::uname_info(), os_version::os_release_info());
  EXPECT_EQ(nothing.children_size(), 0);
}

TEST(SystemMetrics, ThisHostHasAKernelName) {
  system_metrics::uname_info kernel;
  ASSERT_TRUE(system_metrics::read_uname(kernel));
  EXPECT_FALSE(kernel.sysname.empty());
  EXPECT_FALSE(kernel.release.empty());
}
