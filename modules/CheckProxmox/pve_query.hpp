// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// The requests more than one CheckProxmox producer makes the same way:
// /cluster/status, and the node scope resolved from it. Each comes in an
// error-string form (facts, discovery) and a check form that fails the
// response.

#include <boost/json.hpp>
#include <nscapi/protobuf/command.hpp>
#include <string>

#include "pve_client.hpp"
#include "pve_model.hpp"
#include "pve_scope.hpp"
#include "pve_settings.hpp"

namespace pve_checks {

inline std::string unexpected_answer(api_client &client, const std::string &error) {
  return "Unexpected answer from the Proxmox VE API at '" + client.current().address() + "': " + error;
}

inline bool fetch_cluster_status(api_client &client, cluster_status &status, std::string &error) {
  boost::json::value s;
  if (!fetch_data(client, "/cluster/status", s, error)) return false;
  if (!parse_cluster_status(s, status, error)) {
    error = unexpected_answer(client, error);
    return false;
  }
  return true;
}

// Resolve the `node` setting. Costs one GET /cluster/status unless it is "*".
inline bool fetch_scope(api_client &client, const settings &defaults, node_scope &scope, std::string &error) {
  scope = node_scope();
  if (!scope_needs_node_list(defaults.node)) {
    scope.how = "all nodes";
    return true;
  }
  cluster_status status;
  if (!fetch_cluster_status(client, status, error)) return false;
  return resolve_node_scope(defaults.node, defaults.local_hostname, status.names(), scope, error);
}

inline bool fetch_scope(api_client &client, const settings &defaults, node_scope &scope, PB::Commands::QueryResponseMessage::Response *response) {
  std::string error;
  if (fetch_scope(client, defaults, scope, error)) return true;
  fail(response, client.get_target(), error);
  return false;
}

}  // namespace pve_checks
