// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "vmware_counters.hpp"

#include <cmath>

namespace vmware_guest_check {

namespace {

const long long bytes_per_mb = 1024ll * 1024ll;

double round1(const double v) { return std::round(v * 10.0) / 10.0; }

bool has(const counter_values &values, const char *counter) { return values.find(counter) != values.end(); }

double value_of(const counter_values &values, const char *counter) {
  const counter_values::const_iterator it = values.find(counter);
  return it == values.end() ? 0.0 : it->second;
}

long long whole(const counter_values &values, const char *counter) {
  const double v = value_of(values, counter);
  return v < 0 ? 0 : static_cast<long long>(std::llround(v));
}

long long mb(const counter_values &values, const char *counter) { return whole(values, counter) * bytes_per_mb; }

void append_missing(std::string &out, const counter_values &values, const std::vector<std::string> &wanted, const std::string &object) {
  for (const std::string &counter : wanted) {
    if (values.find(counter) != values.end()) continue;
    if (!out.empty()) out += ", ";
    out += object + "\\" + counter;
  }
}

}  // namespace

std::vector<std::string> cpu_gauge_counters() {
  return {names::cpu_effective_mhz, names::cpu_host_mhz, names::cpu_limit, names::cpu_reservation, names::cpu_shares};
}

std::vector<std::string> cpu_counters() {
  std::vector<std::string> out = {names::cpu_load, names::cpu_stolen};
  for (const std::string &c : cpu_gauge_counters()) out.push_back(c);
  return out;
}

std::vector<std::string> memory_counters() {
  return {names::memory_active, names::memory_ballooned,    names::memory_limit,  names::memory_mapped,  names::memory_overhead, names::memory_reservation,
          names::memory_shared, names::memory_shared_saved, names::memory_shares, names::memory_swapped, names::memory_target,   names::memory_used};
}

long long limit_value(const double raw) {
  if (raw < 0 || raw >= unlimited_floor) return -1;
  return static_cast<long long>(std::llround(raw));
}

double stolen_rate(const double first_ms, const double second_ms, const double elapsed_ms) {
  if (elapsed_ms <= 0) return 0;
  const double delta = second_ms - first_ms;
  if (delta <= 0) return 0;
  return round1(delta / elapsed_ms * 1000.0);
}

double stolen_percent(const double first_ms, const double second_ms, const double elapsed_ms, const long long vcpus) {
  if (elapsed_ms <= 0) return 0;
  const double delta = second_ms - first_ms;
  if (delta <= 0) return 0;
  const double capacity = elapsed_ms * static_cast<double>(vcpus > 0 ? vcpus : 1);
  return round1(delta / capacity * 100.0);
}

std::vector<vmware_guest> build_guests(const guest_sample &sample) {
  std::vector<vmware_guest> out;
  if (!sample.cpu_present && !sample.memory_present) return out;

  vmware_guest g;
  g.vcpus = sample.vcpus > 0 ? sample.vcpus : 0;

  const counter_values &cpu = sample.cpu;
  g.cpu_load = round1(value_of(cpu, names::cpu_load));
  g.cpu_effective_mhz = whole(cpu, names::cpu_effective_mhz);
  g.cpu_host_mhz = whole(cpu, names::cpu_host_mhz);
  g.cpu_limit = has(cpu, names::cpu_limit) ? limit_value(value_of(cpu, names::cpu_limit)) : -1;
  g.cpu_reservation = whole(cpu, names::cpu_reservation);
  g.cpu_shares = whole(cpu, names::cpu_shares);
  if (sample.stolen_sampled) {
    g.cpu_stolen_ms = sample.stolen_second_ms < 0 ? 0 : static_cast<long long>(std::llround(sample.stolen_second_ms));
    g.cpu_stolen_pct = stolen_percent(sample.stolen_first_ms, sample.stolen_second_ms, sample.elapsed_ms, sample.vcpus);
    g.cpu_stolen_rate = stolen_rate(sample.stolen_first_ms, sample.stolen_second_ms, sample.elapsed_ms);
  }

  const counter_values &mem = sample.memory;
  g.memory_active = mb(mem, names::memory_active);
  g.memory_ballooned = mb(mem, names::memory_ballooned);
  if (has(mem, names::memory_limit)) {
    const long long limit = limit_value(value_of(mem, names::memory_limit));
    g.memory_limit = limit < 0 ? -1 : limit * bytes_per_mb;
  }
  g.memory_mapped = mb(mem, names::memory_mapped);
  g.memory_overhead = mb(mem, names::memory_overhead);
  g.memory_reservation = mb(mem, names::memory_reservation);
  g.memory_shared = mb(mem, names::memory_shared);
  g.memory_shared_saved = mb(mem, names::memory_shared_saved);
  g.memory_shares = whole(mem, names::memory_shares);
  g.memory_swapped = mb(mem, names::memory_swapped);
  g.memory_target = mb(mem, names::memory_target);
  g.memory_used = mb(mem, names::memory_used);

  // Which counters did not resolve. The stolen-time counter is only in `cpu`
  // when its two readings succeeded, so it is judged by stolen_sampled.
  counter_values cpu_seen = cpu;
  if (sample.stolen_sampled) cpu_seen[names::cpu_stolen] = sample.stolen_second_ms;
  std::string missing;
  append_missing(missing, cpu_seen, cpu_counters(), "VM Processor");
  append_missing(missing, mem, memory_counters(), "VM Memory");
  g.missing_counters = missing;

  // What the defaults alert on has to be there, or a 0 would read as healthy.
  const bool essentials =
      sample.cpu_present && sample.memory_present && sample.stolen_sampled && has(mem, names::memory_ballooned) && has(mem, names::memory_swapped);
  // A host that withholds its figures still lets the counter sets exist; what
  // it cannot hide from a running VM is a host clock speed, an effective
  // speed and some mapped memory, so all three at 0 means "hidden".
  const bool hidden = g.cpu_host_mhz == 0 && g.cpu_effective_mhz == 0 && g.memory_mapped == 0;
  if (!essentials)
    g.host_info = "partial";
  else if (hidden)
    g.host_info = "hidden";
  else
    g.host_info = "available";

  out.push_back(g);
  return out;
}

}  // namespace vmware_guest_check
