// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// What the CheckProxmox commands read out of the API answers, free of any
// agent dependency so it is tested on its own against canned payloads:
//
//   GET /version          -> version_info
//   GET /cluster/status   -> cluster_status (a cluster entry plus one entry per node)
//   GET /cluster/resources?type=vm -> one guest per QEMU VM or LXC container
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

  double cpu_pct() const { return cpu * 100.0; }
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

}  // namespace pve_checks
