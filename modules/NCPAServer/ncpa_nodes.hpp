// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <map>
#include <mutex>
#include <nscapi/protobuf/metrics.hpp>
#include <string>
#include <vector>

#include "ncpa_tree.hpp"

// Where the built-in NCPA tree gets its numbers. The module measures nothing
// itself: `cpu`, `memory` and `system/uptime` come from the metrics snapshot
// the agent's collectors publish, and the machine's identity and its logon
// sessions come from a small per-platform shim.
//
// The snapshot is what the producing modules hand the core, so their metrics
// publishing level decides what is in it: with the `cpu` section at `summary`
// there are no per-core rows, and at `off` there is no CPU data at all.
// `nscp ncpa install` sets the sections this tree reads to `full`;
// missing_sections() is what the module logs when they are not there.
namespace ncpa {

// The latest metrics snapshot, flattened to the dotted keys every other
// metrics consumer reads ("system.mem.physical.total"). Written by the core's
// metrics thread and read by any number of HTTP workers, so it locks for
// itself.
class metrics_snapshot {
 public:
  void set(const PB::Metrics::MetricsMessage &message);

  bool get_number(const std::string &key, double &out) const;
  // The distinct names one level below `prefix`: instances("system.cpu.")
  // answers core_0, core_1, ... and total.
  std::vector<std::string> instances(const std::string &prefix) const;
  bool empty() const;

 private:
  std::map<std::string, double> numbers_;
  mutable std::mutex mutex_;
};

// Facts about the machine that no metric carries. Filled by the platform shim
// (ncpa_sysinfo_unix.cpp / ncpa_sysinfo_win.cpp).
struct system_info {
  std::string system;     // "Linux", "Windows"
  std::string node;       // host name
  std::string release;    // kernel / OS release
  std::string version;    // build version string
  std::string machine;    // "x86_64"
  std::string processor;  // what Python's platform.processor() answers
  // The standard and the daylight-saving name of the local zone: NCPA reports
  // time.tzname, a pair.
  std::string timezone;
  std::string timezone_dst;
};

namespace sysinfo {
// Everything `system/*` reports beyond the agent version and the uptime.
system_info gather();
// The interactive logon sessions `user/*` reports.
std::vector<std::string> logged_on_users();
}  // namespace sysinfo

struct tree_options {
  // What `system/agent_version` reports while `expose version` is on.
  std::string agent_version;
  bool expose_version = true;
};

// Whether `name` is a per-core row of the CPU section, and which core. Linux
// spells them `core_0`, Windows `core 0`, and the Windows PDH reader has
// named them by bare number (`0`); the aggregate row is `total`.
bool core_index(const std::string &name, long &index);

// The parts of the tree that only need the snapshot, split out so they can be
// tested without a machine behind them.
node_ptr build_cpu(const metrics_snapshot &snapshot);
node_ptr build_memory(const metrics_snapshot &snapshot);
node_ptr build_system(const metrics_snapshot &snapshot, const system_info &info, const tree_options &options, double now);
node_ptr build_user(const std::vector<std::string> &users);

// Assemble the built-in tree for one request: cpu, memory, user and system
// under a `root` node. Cheap: it copies the values it needs out of the
// snapshot and builds a few dozen nodes. The `plugins` node is not part of
// it; the controller answers that one.
node_ptr build_root(const metrics_snapshot &snapshot, const tree_options &options);

// The data this tree needs that the snapshot does not hold, in the words of
// an operator: "per-core CPU load (system.cpu)". Empty when everything is
// there. A snapshot that is still empty (the first seconds after start) is
// reported as such by the caller, not here.
std::vector<std::string> missing_sections(const metrics_snapshot &snapshot);

}  // namespace ncpa
