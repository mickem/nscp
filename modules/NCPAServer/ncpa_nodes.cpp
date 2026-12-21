// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "ncpa_nodes.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <memory>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <utility>

namespace ncpa {

namespace {

void flatten(std::map<std::string, double> &numbers, const PB::Metrics::MetricsBundle &bundle, const std::string &path) {
  const std::string prefix = path.empty() ? bundle.key() : path + "." + bundle.key();
  for (const PB::Metrics::MetricsBundle &child : bundle.children()) {
    flatten(numbers, child, prefix);
  }
  for (const PB::Metrics::Metric &metric : bundle.value()) {
    double number = 0;
    // numeric_value(), not has_gauge_value(): a producer that retypes a metric
    // as a counter must not silently disappear from this tree.
    if (nscapi::metrics::numeric_value(metric, number)) numbers[prefix + "." + metric.key()] = number;
  }
}

// A whole number the metrics snapshot carries as a double, as the integer NCPA
// would report - byte counts and object counts are ints there, and the "%d" vs
// "%0.2f" difference reaches the Nagios line.
value as_int(const double v) { return value::from_int(static_cast<long long>(std::llround(v))); }

std::shared_ptr<leaf_node> leaf(const std::string &name, values_type vals, const std::string &unit, const bool scalar = true) {
  auto out = std::make_shared<leaf_node>(name, std::move(vals), unit);
  out->set_scalar(scalar);
  return out;
}

std::vector<std::string> sorted_cores(const metrics_snapshot &snapshot) {
  std::vector<std::pair<long, std::string> > cores;
  for (const std::string &instance : snapshot.instances("system.cpu.")) {
    long index = 0;
    if (core_index(instance, index)) cores.emplace_back(index, instance);
  }
  std::sort(cores.begin(), cores.end());
  std::vector<std::string> out;
  out.reserve(cores.size());
  for (const auto &core : cores) out.push_back(core.second);
  return out;
}

// One memory section of the snapshot as an NCPA memory node. `total`, `avail`
// and `used` are published identically on every platform; the percentage is
// computed here rather than read, because `physical.%` means the *available*
// share on Windows and the *used* share on Linux, while NCPA's `percent` is
// always the used share.
node_ptr build_memory_section(const metrics_snapshot &snapshot, const std::string &node_name, const std::string &section, const std::string &custom_output,
                              const bool add_primary_to_perfdata, const std::vector<std::string> &include) {
  double total = 0;
  double avail = 0;
  double used = 0;
  if (!snapshot.get_number("system.mem." + section + ".total", total)) return {};
  snapshot.get_number("system.mem." + section + ".avail", avail);
  if (!snapshot.get_number("system.mem." + section + ".used", used)) used = total - avail;

  // One decimal, as psutil rounds it.
  const double percent = total > 0 ? std::round((1000.0 * used) / total) / 10.0 : 0;

  const auto out = std::make_shared<runnable_parent_node>(node_name, "percent", "%");
  out->set_custom_output(custom_output);
  out->set_include(include);
  out->set_add_primary_to_perfdata(add_primary_to_perfdata);
  // Child order is the order the secondary values appear in the check line, so
  // it is part of the output contract, not an implementation detail.
  if (node_name == "virtual") {
    out->add(leaf("available", values_type{as_int(avail)}, "B"));
    out->add(leaf("total", values_type{as_int(total)}, "B"));
    out->add(leaf("percent", values_type{value::from_double(percent)}, "%"));
    out->add(leaf("free", values_type{as_int(avail)}, "B"));
    out->add(leaf("used", values_type{as_int(used)}, "B"));
  } else {
    out->add(leaf("used", values_type{as_int(used)}, "B"));
    out->add(leaf("total", values_type{as_int(total)}, "B"));
    out->add(leaf("percent", values_type{value::from_double(percent)}, "%"));
    out->add(leaf("free", values_type{as_int(avail)}, "B"));
  }
  return out;
}

}  // namespace

bool core_index(const std::string &name, long &index) {
  std::string label = nscapi::metrics::core_label(name);
  if (label.empty() || !std::all_of(label.begin(), label.end(), [](const unsigned char c) { return std::isdigit(c) != 0; })) return false;
  try {
    index = std::stol(label);
  } catch (const std::exception &) {
    return false;
  }
  return true;
}

node_ptr build_cpu(const metrics_snapshot &snapshot) {
  const auto cpu = std::make_shared<parent_node>("cpu");
  const std::vector<std::string> cores = sorted_cores(snapshot);

  const auto per_core = [&](const std::string &metric) {
    values_type vals;
    for (const std::string &core : cores) {
      double v = 0;
      if (snapshot.get_number("system.cpu." + core + "." + metric, v)) vals.push_back(value::from_double(v));
    }
    return vals;
  };

  cpu->add(leaf("count", values_type{value::from_int(static_cast<long long>(cores.size()))}, "cores", false));
  // NCPA reports cpu/{user,system,idle} as cumulative milliseconds of CPU time,
  // because that is what psutil.cpu_times() hands it. The NSClient++ collector
  // measures the same quantities as a share of the last five minutes, and
  // that is what these report - with a "%" unit that says so rather than an
  // "ms" one that would not.
  cpu->add(leaf("idle", per_core("idle"), "%", false));
  cpu->add(leaf("percent", per_core("total"), "%", false));
  cpu->add(leaf("system", per_core("kernel"), "%", false));
  cpu->add(leaf("user", per_core("user"), "%", false));
  return cpu;
}

node_ptr build_memory(const metrics_snapshot &snapshot) {
  const auto memory = std::make_shared<parent_node>("memory");
  // NCPA's `virtual` is psutil's virtual_memory(), which is physical RAM - not
  // the Windows "virtual address space" the agent publishes under that name.
  if (const node_ptr v = build_memory_section(snapshot, "virtual", "physical", "Memory usage was", true, {})) memory->add(v);

  // Linux publishes a `swap` section and Windows a `page` one; both are what
  // NCPA calls swap.
  double probe = 0;
  const std::string swap_section = snapshot.get_number("system.mem.swap.total", probe) ? "swap" : "page";
  if (const node_ptr s = build_memory_section(snapshot, "swap", swap_section, "Swap usage was", false, {"total", "used", "free", "percent"})) {
    memory->add(s);
  }
  return memory;
}

node_ptr build_system(const metrics_snapshot &snapshot, const system_info &info, const tree_options &options, const double now) {
  const auto system = std::make_shared<parent_node>("system");

  system->add(leaf("node", values_type{value::from_string(info.node)}, ""));
  system->add(leaf("machine", values_type{value::from_string(info.machine)}, ""));

  double uptime = 0;
  // Left out rather than reported as 0 when the collector has not published
  // it: an uptime of nothing would trip every "rebooted recently" threshold.
  if (snapshot.get_number("system.uptime.ticks.raw", uptime)) system->add(leaf("uptime", values_type{value::from_double(std::floor(uptime))}, "s"));

  system->add(leaf("version", values_type{value::from_string(info.version)}, ""));
  system->add(leaf("time", values_type{value::from_double(now)}, ""));
  system->add(leaf("release", values_type{value::from_string(info.release)}, ""));
  system->add(leaf("timezone", values_type{value::from_string(info.timezone), value::from_string(info.timezone_dst)}, "", false));
  // The node exists either way: the XI wizard reads it, so removing it would
  // break discovery rather than hide anything.
  system->add(leaf("agent_version", values_type{value::from_string(options.expose_version ? options.agent_version : std::string("hidden"))}, ""));
  system->add(leaf("system", values_type{value::from_string(info.system)}, ""));
  system->add(leaf("processor", values_type{value::from_string(info.processor)}, ""));
  return system;
}

node_ptr build_user(const std::vector<std::string> &users) {
  const auto user = std::make_shared<parent_node>("user");
  user->add(leaf("count", values_type{value::from_int(static_cast<long long>(users.size()))}, "users"));
  values_type names;
  names.reserve(users.size());
  for (const std::string &name : users) names.push_back(value::from_string(name));
  user->add(leaf("list", std::move(names), "users", false));
  return user;
}

void metrics_snapshot::set(const PB::Metrics::MetricsMessage &message) {
  std::map<std::string, double> numbers;
  for (const PB::Metrics::MetricsMessage::Response &payload : message.payload()) {
    for (const PB::Metrics::MetricsBundle &bundle : payload.bundles()) {
      flatten(numbers, bundle, "");
    }
  }
  const std::lock_guard<std::mutex> lock(mutex_);
  numbers_ = std::move(numbers);
}

bool metrics_snapshot::get_number(const std::string &key, double &out) const {
  const std::lock_guard<std::mutex> lock(mutex_);
  const auto it = numbers_.find(key);
  if (it == numbers_.end()) return false;
  out = it->second;
  return true;
}

std::vector<std::string> metrics_snapshot::instances(const std::string &prefix) const {
  std::vector<std::string> out;
  const std::lock_guard<std::mutex> lock(mutex_);
  for (auto it = numbers_.lower_bound(prefix); it != numbers_.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it) {
    const std::string rest = it->first.substr(prefix.size());
    // The instance is everything up to the LAST dot, not the first: an
    // instance name may itself contain a dot.
    const std::size_t split = rest.find_last_of('.');
    if (split == std::string::npos || split == 0) continue;
    const std::string instance = rest.substr(0, split);
    if (std::find(out.begin(), out.end(), instance) == out.end()) out.push_back(instance);
  }
  return out;
}

bool metrics_snapshot::empty() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return numbers_.empty();
}

node_ptr build_root(const metrics_snapshot &snapshot, const tree_options &options) {
  const auto root = std::make_shared<parent_node>("root");
  root->add(build_cpu(snapshot));
  root->add(build_memory(snapshot));
  root->add(build_user(sysinfo::logged_on_users()));
  root->add(build_system(snapshot, sysinfo::gather(), options, static_cast<double>(std::time(nullptr))));
  return root;
}

std::vector<std::string> missing_sections(const metrics_snapshot &snapshot) {
  std::vector<std::string> out;
  if (sorted_cores(snapshot).empty()) out.emplace_back("per-core CPU load (system.cpu, metrics section 'cpu')");
  double probe = 0;
  if (!snapshot.get_number("system.mem.physical.total", probe)) out.emplace_back("memory (system.mem, metrics section 'mem')");
  if (!snapshot.get_number("system.uptime.ticks.raw", probe)) out.emplace_back("uptime (system.uptime, metrics section 'uptime')");
  return out;
}

}  // namespace ncpa
