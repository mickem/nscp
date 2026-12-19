// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The Windows data source of check_vmware_guest: the "VM Processor" and
// "VM Memory" performance counter sets VMware Tools installs, through PDH.

#include <chrono>
#include <map>
#include <string>
#include <vector>
#include <win/pdh/pdh_interface.hpp>
#include <win/pdh/pdh_object_gather.hpp>
#include <win/windows.hpp>

#include "check_vmware_guest.hpp"

namespace vmware_guest_check {

namespace {

typedef std::chrono::steady_clock clock_type;

// One counter of a single-instance path, or false when it does not resolve.
// Each counter is read on its own: a PDH query with a counter it cannot add
// fails as a whole, and the names in vmware_counters.hpp vary with the
// VMware Tools version, so one missing counter must not hide the rest.
bool read_counter(const std::string &object, const std::string &counter, const bool double_sample, double &out) {
  try {
    const std::map<std::string, double> values = PDH::gather_object_values(object, {counter}, double_sample);
    const std::map<std::string, double>::const_iterator it = values.find(counter);
    if (it == values.end()) return false;
    out = it->second;
    return true;
  } catch (const PDH::pdh_exception &) {
    return false;
  }
}

void read_gauges(const std::string &object, const std::vector<std::string> &counters, counter_values &out) {
  for (const std::string &counter : counters) {
    double value = 0;
    if (read_counter(object, counter, false, value)) out[counter] = value;
  }
}

long long logical_processors() {
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return static_cast<long long>(info.dwNumberOfProcessors);
}

}  // namespace

void check_vmware_guest(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  guest_sample sample;
  sample.vcpus = logical_processors();

  // CPU stolen time is a cumulative millisecond count, not a rate counter:
  // PDH formats it as the raw total however many samples it is given, so the
  // rate is the difference of two readings over the time between them.
  double stolen_first = 0;
  const bool have_first = read_counter(names::cpu_object, names::cpu_stolen, false, stolen_first);
  const clock_type::time_point first_at = clock_type::now();

  read_gauges(names::cpu_object, cpu_gauge_counters(), sample.cpu);
  // Two samples a second apart, in case the provider makes this a rate
  // counter; for a raw one the second sample is simply its value.
  double load = 0;
  if (read_counter(names::cpu_object, names::cpu_load, true, load)) sample.cpu[names::cpu_load] = load;
  read_gauges(names::memory_object, memory_counters(), sample.memory);

  if (have_first) {
    // At least a second between the two readings, whatever the reads above took.
    const long long spent = std::chrono::duration_cast<std::chrono::milliseconds>(clock_type::now() - first_at).count();
    if (spent < 1000) Sleep(static_cast<DWORD>(1000 - spent));
    double stolen_second = 0;
    if (read_counter(names::cpu_object, names::cpu_stolen, false, stolen_second)) {
      const clock_type::time_point second_at = clock_type::now();
      sample.stolen_sampled = true;
      sample.stolen_first_ms = stolen_first;
      sample.stolen_second_ms = stolen_second;
      sample.elapsed_ms = static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(second_at - first_at).count()) / 1000.0;
    }
  }

  sample.cpu_present = have_first || sample.stolen_sampled || !sample.cpu.empty();
  sample.memory_present = !sample.memory.empty();

  check_vmware_guest_from(request, response, sample);
}

}  // namespace vmware_guest_check
