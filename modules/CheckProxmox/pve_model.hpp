// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// What the CheckProxmox commands read out of the API answers, free of any
// agent dependency so it is tested on its own against canned payloads:
//
//   GET /version          -> version_info
//   GET /cluster/status   -> cluster_status (a cluster entry plus one entry per node)
//   GET /cluster/resources?type=vm      -> one guest per QEMU VM or LXC container
//   GET /cluster/resources?type=node    -> one node_resource per cluster node
//   GET /cluster/resources?type=storage -> one storage_entry per storage and node,
//                                          grouped into storage_rows by group_storages()
//
// Every record owns its values (no references into the parsed JSON), so a
// filter can evaluate thresholds after the payload is gone.
//
// PVE is loose with types: flags arrive as 0/1 integers (some as JSON
// booleans in newer releases), numbers as integers or doubles. The accessors
// here accept every form and degrade a missing or mistyped field to empty.

#include <algorithm>
#include <boost/json.hpp>
#include <cctype>
#include <cmath>
#include <json/accessors.hpp>
#include <string>
#include <vector>

namespace pve_checks {

using json_accessors::get_num;
using json_accessors::get_str;

// A 0/1 flag as PVE writes it: an integer, a boolean, or (rarely) a string.
inline bool get_flag(const boost::json::object &o, const char *key) {
  if (const boost::json::value *p = o.if_contains(key)) {
    if (p->is_bool()) return p->as_bool();
    if (p->is_int64()) return p->as_int64() != 0;
    if (p->is_uint64()) return p->as_uint64() != 0;
    if (p->is_double()) return p->as_double() != 0.0;
    if (p->is_string()) {
      const std::string s(p->as_string().c_str());
      return s == "1" || s == "true";
    }
  }
  return false;
}

// True when the key is present at all (whatever its value).
inline bool has_key(const boost::json::object &o, const char *key) { return o.if_contains(key) != nullptr; }

inline double get_double(const boost::json::object &o, const char *key) {
  if (const boost::json::value *p = o.if_contains(key)) {
    if (p->is_double()) return p->as_double();
    if (p->is_int64()) return static_cast<double>(p->as_int64());
    if (p->is_uint64()) return static_cast<double>(p->as_uint64());
  }
  return 0.0;
}

// The API reports CPU as a fraction (0.2512); as a percentage it is rounded
// to two decimals, so the checks, /api/v2/metrics and OpenMetrics all show
// 25.12 rather than the 25.119999999999997 the multiplication yields. The
// API's figure is a short sample: finer digits carry nothing.
inline double cpu_percent(const double fraction) { return std::round(fraction * 10000.0) / 100.0; }

// A numeric field that some releases send as a string (vmid has been both).
inline long long get_int_or_string(const boost::json::object &o, const char *key) {
  if (const boost::json::value *p = o.if_contains(key)) {
    if (p->is_string()) {
      try {
        return std::stoll(std::string(p->as_string().c_str()));
      } catch (const std::exception &) {
        return 0;
      }
    }
  }
  return get_num(o, key);
}

inline std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

// --- GET /version -------------------------------------------------------------

struct version_info {
  std::string version;  // "9.0.3"
  std::string release;  // "9.0"
  std::string repoid;   // short git hash of the build
};

inline bool parse_version(const boost::json::value &data, version_info &out, std::string &error) {
  out = version_info();
  if (!data.is_object()) {
    error = "/version: expected an object";
    return false;
  }
  const boost::json::object &o = data.as_object();
  out.version = get_str(o, "version");
  out.release = get_str(o, "release");
  out.repoid = get_str(o, "repoid");
  if (out.version.empty()) {
    error = "/version: no version reported";
    return false;
  }
  return true;
}

// --- GET /cluster/status ------------------------------------------------------

struct cluster_node {
  std::string name;
  std::string ip;
  long long nodeid = 0;
  bool online = false;
  bool local = false;  // the node that answered the request
};

struct cluster_status {
  bool clustered = false;  // a "cluster" entry was present; a standalone node has none
  std::string name;        // the cluster name; empty when standalone
  bool quorate = true;     // a standalone node is trivially quorate
  long long config_version = 0;
  long long expected_nodes = 0;  // the cluster entry's own node count (0 when standalone)
  std::vector<cluster_node> nodes;

  long long online() const {
    long long n = 0;
    for (const cluster_node &c : nodes) n += c.online ? 1 : 0;
    return n;
  }
  std::vector<std::string> names() const {
    std::vector<std::string> out;
    for (const cluster_node &c : nodes) out.push_back(c.name);
    return out;
  }
  std::string local_node() const {
    for (const cluster_node &c : nodes) {
      if (c.local) return c.name;
    }
    return "";
  }
};

inline bool parse_cluster_status(const boost::json::value &data, cluster_status &out, std::string &error) {
  out = cluster_status();
  if (!data.is_array()) {
    error = "/cluster/status: expected a list";
    return false;
  }
  for (const auto &v : data.as_array()) {
    if (!v.is_object()) continue;
    const boost::json::object &o = v.as_object();
    const std::string type = get_str(o, "type");
    if (type == "cluster") {
      out.clustered = true;
      out.name = get_str(o, "name");
      out.quorate = get_flag(o, "quorate");
      out.config_version = get_num(o, "version");
      out.expected_nodes = get_num(o, "nodes");
    } else if (type == "node") {
      cluster_node n;
      n.name = get_str(o, "name");
      n.ip = get_str(o, "ip");
      n.nodeid = get_num(o, "nodeid");
      n.local = get_flag(o, "local");
      // The node that answered is online whatever the entry says: on a
      // standalone node the flag is not guaranteed to be there.
      n.online = get_flag(o, "online") || (n.local && !has_key(o, "online"));
      if (!n.name.empty()) out.nodes.push_back(n);
    }
  }
  if (out.nodes.empty()) {
    error = "/cluster/status: no node entries";
    return false;
  }
  return true;
}

// --- GET /cluster/resources?type=vm -------------------------------------------

// One guest - a QEMU VM or an LXC container - as the cluster resource list
// reports it, plus what the check adds (required / missing).
struct guest {
  std::string id;        // "qemu/100"
  std::string name;      // the guest name (may be empty for a guest without one)
  std::string type;      // qemu | lxc
  std::string node;      // the node it is on
  std::string state;     // the API's `status`: running, stopped, unknown (node offline) - or `missing` for a vm= name not returned
  std::string lock;      // backup, migrate, snapshot, ... empty when unlocked
  std::string ha_state;  // `hastate`: started, stopped, error, fence, ... empty when not HA-managed
  std::string tags;      // as the API gives them, separated by ';'
  std::string pool;
  long long vmid = 0;
  bool is_template = false;
  double cpu = 0.0;  // fraction of the allocated vCPUs in use (1.0 = all of them)
  long long vcpus = 0;
  long long memory = 0;
  long long memory_max = 0;
  long long disk = 0;
  long long disk_max = 0;
  long long uptime = 0;
  bool required = false;  // named in vm=

  // False while nothing is known about what the guest uses: its node is
  // offline (`unknown`), or it is a vm= name the API did not return
  // (`missing`). A stopped guest does report: it uses nothing, truly 0.
  bool reports_usage() const { return !state.empty() && state != "unknown" && state != "missing"; }
  double cpu_pct() const { return cpu_percent(cpu); }
  double memory_pct() const { return memory_max > 0 ? static_cast<double>(memory) * 100.0 / static_cast<double>(memory_max) : 0.0; }
  std::string label() const { return name.empty() ? std::to_string(vmid) : name; }
};

// False when the entry is not a guest (a node, storage or pool entry that
// slipped through the type filter).
inline bool parse_guest(const boost::json::object &o, guest &out) {
  out = guest();
  out.type = get_str(o, "type");
  if (out.type != "qemu" && out.type != "lxc") return false;
  out.id = get_str(o, "id");
  out.vmid = get_int_or_string(o, "vmid");
  out.name = get_str(o, "name");
  out.node = get_str(o, "node");
  out.state = get_str(o, "status");
  out.lock = get_str(o, "lock");
  out.ha_state = get_str(o, "hastate");
  out.tags = get_str(o, "tags");
  out.pool = get_str(o, "pool");
  out.is_template = get_flag(o, "template");
  out.cpu = get_double(o, "cpu");
  out.vcpus = static_cast<long long>(get_double(o, "maxcpu"));
  out.memory = get_num(o, "mem");
  out.memory_max = get_num(o, "maxmem");
  out.disk = get_num(o, "disk");
  out.disk_max = get_num(o, "maxdisk");
  out.uptime = get_num(o, "uptime");
  if (out.id.empty()) out.id = out.type + "/" + std::to_string(out.vmid);
  return true;
}

inline bool parse_guests(const boost::json::value &data, std::vector<guest> &out, std::string &error) {
  out.clear();
  if (!data.is_array()) {
    error = "/cluster/resources: expected a list";
    return false;
  }
  for (const auto &v : data.as_array()) {
    if (!v.is_object()) continue;
    guest g;
    if (parse_guest(v.as_object(), g)) out.push_back(g);
  }
  return true;
}

// --- GET /cluster/resources?type=node -----------------------------------------

// A node as the cluster resource list reports it. An offline node keeps its
// entry with status "offline" (or "unknown") and its usage fields absent or
// stale, so the usage of a node that is not online is reported as 0.
struct node_resource {
  std::string name;    // `node`
  std::string state;   // `status`: online, offline, unknown
  double cpu = 0.0;    // fraction of all logical CPUs in use (1.0 = every one busy)
  long long cpus = 0;  // `maxcpu`: logical CPUs
  long long memory = 0;
  long long memory_max = 0;
  long long disk = 0;      // root file system in use
  long long disk_max = 0;  // root file system size
  long long uptime = 0;

  bool online() const { return state == "online"; }
  // Usage (cpu, memory, root fs, uptime) is only read for an online node:
  // the API has none for the others, and a 0 there was never measured.
  bool reports_usage() const { return online(); }
  // A share needs the whole it is a share of: an online node that reports no
  // memory or root fs size has usage, but no percentage of it.
  bool reports_memory_pct() const { return reports_usage() && memory_max > 0; }
  bool reports_disk_pct() const { return reports_usage() && disk_max > 0; }
  double cpu_pct() const { return cpu_percent(cpu); }
  double memory_pct() const { return memory_max > 0 ? static_cast<double>(memory) * 100.0 / static_cast<double>(memory_max) : 0.0; }
  double disk_pct() const { return disk_max > 0 ? static_cast<double>(disk) * 100.0 / static_cast<double>(disk_max) : 0.0; }
};

inline bool parse_nodes(const boost::json::value &data, std::vector<node_resource> &out, std::string &error) {
  out.clear();
  if (!data.is_array()) {
    error = "/cluster/resources: expected a list";
    return false;
  }
  for (const auto &v : data.as_array()) {
    if (!v.is_object()) continue;
    const boost::json::object &o = v.as_object();
    if (get_str(o, "type") != "node") continue;
    node_resource n;
    n.name = get_str(o, "node");
    if (n.name.empty()) continue;
    n.state = get_str(o, "status");
    if (n.state.empty()) n.state = "unknown";
    n.cpus = static_cast<long long>(get_double(o, "maxcpu"));
    if (n.online()) {
      n.cpu = get_double(o, "cpu");
      n.memory = get_num(o, "mem");
      n.memory_max = get_num(o, "maxmem");
      n.disk = get_num(o, "disk");
      n.disk_max = get_num(o, "maxdisk");
      n.uptime = get_num(o, "uptime");
    }
    out.push_back(n);
  }
  return true;
}

// --- GET /cluster/resources?type=storage --------------------------------------

// One storage as one node sees it: the resource list has an entry per
// storage per node, a shared storage included.
struct storage_entry {
  std::string name;  // `storage`: the storage id in storage.cfg
  std::string node;
  std::string type;     // `plugintype`: dir, lvmthin, zfspool, nfs, cifs, rbd, cephfs, pbs, ...
  std::string content;  // comma separated: images,rootdir,iso,vztmpl,backup,snippets,...
  std::string state;    // `status`: available; unknown when the node is offline or the storage is not active there
  bool shared = false;
  long long used = 0;  // `disk`
  long long size = 0;  // `maxdisk`

  bool available() const { return state == "available"; }
};

inline bool parse_storages(const boost::json::value &data, std::vector<storage_entry> &out, std::string &error) {
  out.clear();
  if (!data.is_array()) {
    error = "/cluster/resources: expected a list";
    return false;
  }
  for (const auto &v : data.as_array()) {
    if (!v.is_object()) continue;
    const boost::json::object &o = v.as_object();
    if (get_str(o, "type") != "storage") continue;
    storage_entry e;
    e.name = get_str(o, "storage");
    e.node = get_str(o, "node");
    if (e.name.empty()) continue;
    e.type = get_str(o, "plugintype");
    e.content = get_str(o, "content");
    e.state = get_str(o, "status");
    if (e.state.empty()) e.state = "unknown";
    e.shared = get_flag(o, "shared");
    e.used = get_num(o, "disk");
    e.size = get_num(o, "maxdisk");
    out.push_back(e);
  }
  return true;
}

// What check_proxmox_storage reports: one row per node-local storage per
// node, and ONE row per shared storage however many nodes see it - a shared
// storage is the same space whichever node is asked, so a row per node would
// repeat its usage (and its alert, and its perfdata) once per node.
//
//   label  node/storage for a node-local one (local exists on every node),
//          the storage name for a shared one
//   state  available when every node that reports it says so; otherwise the
//          first other status seen, with those nodes in `unavailable`
//   usage  taken from the first node that has it available (for a shared
//          storage the nodes agree: it is one pool of space)
struct storage_row {
  std::string name;
  std::string label;
  std::string type;
  std::string content;
  std::string state;
  bool shared = false;
  std::vector<std::string> nodes;        // the nodes (in scope) that report it
  std::vector<std::string> unavailable;  // those of them that do not have it available
  long long used = 0;
  long long size = 0;
  bool have_usage = false;

  long long free() const { return size > used ? size - used : 0; }
  // Usage with a size to take a share of; see node_resource::reports_memory_pct.
  bool reports_pct() const { return have_usage && size > 0; }
  double used_pct() const { return size > 0 ? static_cast<double>(used) * 100.0 / static_cast<double>(size) : 0.0; }
  double free_pct() const { return size > 0 ? static_cast<double>(free()) * 100.0 / static_cast<double>(size) : 0.0; }
};

inline std::string join_names(const std::vector<std::string> &v) {
  std::string out;
  for (const std::string &s : v) out += (out.empty() ? "" : ",") + s;
  return out;
}

// Group the entries the `in_scope` predicate keeps (a node filter) into rows,
// in the order the API listed them.
template <class InScope> std::vector<storage_row> group_storages(const std::vector<storage_entry> &entries, InScope in_scope) {
  std::vector<storage_row> rows;
  for (const storage_entry &e : entries) {
    if (!in_scope(e.node)) continue;
    const std::string label = e.shared ? e.name : e.node + "/" + e.name;
    std::size_t at = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
      if (rows[i].label == label) at = i;
    }
    if (at == rows.size()) {
      storage_row fresh;
      fresh.name = e.name;
      fresh.label = label;
      fresh.type = e.type;
      fresh.content = e.content;
      fresh.shared = e.shared;
      fresh.state = "available";
      rows.push_back(fresh);
    }
    storage_row &row = rows[at];
    row.nodes.push_back(e.node);
    if (!e.available()) {
      if (row.unavailable.empty()) row.state = e.state;
      row.unavailable.push_back(e.node);
    } else if (!row.have_usage) {
      row.used = e.used;
      row.size = e.size;
      row.have_usage = true;
    }
  }
  return rows;
}

}  // namespace pve_checks
