// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <map>
#include <string>
#include <vector>

// The platform-neutral half of check_vmware_guest: the names of the counters
// VMware Tools installs in a Windows guest, and turning one reading of them
// into the record the check reports. Nothing in here touches PDH
// (vmware_source_win.cpp does), and it depends on the standard library only,
// so the arithmetic is unit-testable with canned values.
namespace vmware_guest_check {

// ---------------------------------------------------------------------------
// The counter names, all in one place.
//
// VMware Tools registers two performance counter sets backed by vmGuestLib
// (the same data as the WMI classes Win32_PerfRawData_vmGuestLib_VCPU and
// ..._VMem). The names below are the ones the windows_exporter `vmware`
// collector reads; they have NOT been verified against a live guest from this
// code base. If VMware renames one, only this table needs to change - a
// counter that does not resolve is reported in `missing_counters`, never as a
// silent 0.
// ---------------------------------------------------------------------------
namespace names {
// "VM Processor" is a per-vCPU counter set with a _Total instance; every value
// read here is VM-wide, so only _Total is read.
const char cpu_object[] = "VM Processor(_Total)";
const char cpu_load[] = "% Processor Time";
const char cpu_stolen[] = "CPU stolen time";  // cumulative milliseconds
const char cpu_effective_mhz[] = "Effective VM Speed in MHz";
const char cpu_host_mhz[] = "Host processor speed in MHz";
const char cpu_limit[] = "Limit in MHz";
const char cpu_reservation[] = "Reservation in MHz";
const char cpu_shares[] = "Shares";

// "VM Memory" has no instances.
const char memory_object[] = "VM Memory";
const char memory_active[] = "Memory Active in MB";
const char memory_ballooned[] = "Memory Ballooned in MB";
const char memory_limit[] = "Memory Limit in MB";
const char memory_mapped[] = "Memory Mapped in MB";
const char memory_overhead[] = "Memory Overhead in MB";
const char memory_reservation[] = "Memory Reservation in MB";
const char memory_shared[] = "Memory Shared in MB";
const char memory_shared_saved[] = "Memory Shared Saved in MB";
const char memory_shares[] = "Memory Shares";
const char memory_swapped[] = "Memory Swapped in MB";
const char memory_target[] = "Memory Target Size";  // in MB, despite the name
const char memory_used[] = "Memory Used in MB";
}  // namespace names

// The "VM Processor" counters read once, as gauges. CPU stolen time is read
// separately, twice (it is cumulative), and % Processor Time with two samples
// a second apart (in case it is a rate counter).
std::vector<std::string> cpu_gauge_counters();
// Every "VM Processor" counter, for reporting which are missing.
std::vector<std::string> cpu_counters();
// Every "VM Memory" counter.
std::vector<std::string> memory_counters();

// counter name -> value
typedef std::map<std::string, double> counter_values;

// One reading of both counter sets, as the Windows source took it.
struct guest_sample {
  // Whether any counter of the set resolved. Neither: not a VMware guest, or
  // VMware Tools is not installed (or its counters cannot be read).
  bool cpu_present = false;
  bool memory_present = false;
  counter_values cpu;
  counter_values memory;

  // CPU stolen time is cumulative: two readings and the wall-clock time
  // between them. `stolen_sampled` is false when either reading failed.
  bool stolen_sampled = false;
  double stolen_first_ms = 0;
  double stolen_second_ms = 0;
  double elapsed_ms = 0;

  // Logical processors the guest sees (the vCPUs); 0 when unknown.
  long long vcpus = 0;
};

// The value that vmGuestLib uses for "no limit" (0xFFFFFFFF, in MHz or MB).
// A reading at or above it, or a negative one, is reported as unlimited (-1).
const double unlimited_floor = 4294967295.0;
long long limit_value(double raw);

// Stolen time as a share of the vCPU time that passed between two readings
// of the cumulative counter, in percent, rounded to one decimal:
//   (second - first) / (elapsed * vcpus) * 100
// 100 means every vCPU spent the whole interval ready to run but not
// scheduled. Normalised per vCPU on the assumption that the counter sums the
// vCPUs (as esxtop's %RDY does); with `vcpus` 0 it is not normalised. 0 when
// the counter went backwards (Tools restarted, VM migrated) or no time passed.
double stolen_percent(double first_ms, double second_ms, double elapsed_ms, long long vcpus);
// The same delta as milliseconds of stolen time per second of wall clock,
// unnormalised, rounded to one decimal.
double stolen_rate(double first_ms, double second_ms, double elapsed_ms);

// The record the check reports: the guest as one row. Owns every value it
// exposes.
struct vmware_guest {
  std::string name = "vmware";
  // available: the host shares its figures.
  // hidden:    the counter sets are there but the host withholds its figures
  //            (host processor speed, effective speed and mapped memory all
  //            read 0 - VMX option tools.guestlib.enableHostInfo = FALSE), so
  //            a 0 for ballooned/swapped/stolen proves nothing.
  // partial:   one of the two counter sets, or a counter the thresholds need,
  //            did not resolve.
  std::string host_info = "available";
  std::string missing_counters;  // comma separated; empty when all resolved

  long long vcpus = 0;
  double cpu_load = 0;
  double cpu_stolen_pct = 0;
  double cpu_stolen_rate = 0;
  long long cpu_stolen_ms = 0;
  long long cpu_effective_mhz = 0;
  long long cpu_host_mhz = 0;
  long long cpu_limit = -1;  // MHz, -1 unlimited
  long long cpu_reservation = 0;
  long long cpu_shares = 0;

  // Bytes (the counters report MB).
  long long memory_active = 0;
  long long memory_ballooned = 0;
  long long memory_limit = -1;  // -1 unlimited
  long long memory_mapped = 0;
  long long memory_overhead = 0;
  long long memory_reservation = 0;
  long long memory_shared = 0;
  long long memory_shared_saved = 0;
  long long memory_shares = 0;  // a share count, not a size
  long long memory_swapped = 0;
  long long memory_target = 0;
  long long memory_used = 0;

  std::string show() const { return name; }
};

// One record when either counter set is present; none when neither is (not a
// VMware guest), which the check reports through its empty state.
std::vector<vmware_guest> build_guests(const guest_sample &sample);

}  // namespace vmware_guest_check
