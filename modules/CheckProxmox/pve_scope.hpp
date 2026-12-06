// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// Which nodes' resources a check looks at: the `node` setting under
// [/settings/proxmox], resolved against the node names the cluster reports.
//
//   ""        auto: the agent's own host when it is one of the cluster's
//             nodes (an agent on a PVE node watches that node), otherwise
//             every node (an agent elsewhere watches the cluster)
//   "*"       every node
//   "a, b"    the named nodes; a name the cluster does not know is refused,
//             so a typo is an UNKNOWN rather than an empty, green check
//
// Pure: the host name and the cluster's node names are passed in.

#include <boost/algorithm/string/trim.hpp>
#include <string>
#include <vector>

#include "pve_model.hpp"
#include "pve_settings.hpp"

namespace pve_checks {

struct node_scope {
  bool all = true;
  std::vector<std::string> nodes;  // the cluster's spelling of each selected node
  std::string how;                 // for messages and the docs: "all nodes", "node pve1 (this host)", ...

  bool contains(const std::string &node) const {
    if (all) return true;
    const std::string l = lower(node);
    for (const std::string &n : nodes) {
      if (lower(n) == l) return true;
    }
    return false;
  }
};

// Whether resolving the setting needs the cluster's node names (one request
// to /cluster/status). "*" does not.
inline bool scope_needs_node_list(const std::string &setting) {
  std::string s = setting;
  boost::algorithm::trim(s);
  return s != "*";
}

// The host name a PVE node goes by: the short name (pve1 out of
// pve1.example.com), compared case-insensitively.
inline std::string short_host_name(const std::string &hostname) {
  const auto dot = hostname.find('.');
  return lower(dot == std::string::npos ? hostname : hostname.substr(0, dot));
}

inline bool resolve_node_scope(const std::string &setting_in, const std::string &local_hostname, const std::vector<std::string> &cluster_nodes, node_scope &out,
                               std::string &error) {
  out = node_scope();
  std::string setting = setting_in;
  boost::algorithm::trim(setting);
  if (setting == "*") {
    out.how = "all nodes";
    return true;
  }
  const auto find = [&cluster_nodes](const std::string &wanted) -> std::string {
    const std::string l = lower(wanted);
    for (const std::string &n : cluster_nodes) {
      if (lower(n) == l) return n;
    }
    return "";
  };
  if (setting.empty()) {
    const std::string me = short_host_name(local_hostname);
    const std::string found = me.empty() ? std::string() : find(me);
    if (found.empty()) {
      out.how = "all nodes";
      return true;
    }
    out.all = false;
    out.nodes.push_back(found);
    out.how = "node " + found + " (this host)";
    return true;
  }
  out.all = false;
  std::string::size_type start = 0;
  while (start <= setting.size()) {
    const auto comma = setting.find(',', start);
    std::string item = setting.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    boost::algorithm::trim(item);
    if (!item.empty()) {
      const std::string found = find(item);
      if (found.empty()) {
        std::string known;
        for (const std::string &n : cluster_nodes) known += (known.empty() ? "" : ", ") + n;
        error = "Invalid `node` under " + std::string(settings_path()) + ": '" + item + "' is not a node of this cluster (nodes: " + known +
                "). Leave it empty for this host (or every node when the agent is not on one), or use * for every node";
        return false;
      }
      out.nodes.push_back(found);
    }
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  if (out.nodes.empty()) {
    out.all = true;
    out.how = "all nodes";
    return true;
  }
  out.how = std::string(out.nodes.size() == 1 ? "node " : "nodes ");
  for (std::size_t i = 0; i < out.nodes.size(); ++i) out.how += (i ? ", " : "") + out.nodes[i];
  return true;
}

}  // namespace pve_checks
