// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "pve_discovery.hpp"

#include <algorithm>
#include <boost/json.hpp>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <vector>

#include "pve_facts.hpp"
#include "pve_model.hpp"
#include "pve_query.hpp"
#include "pve_scope.hpp"

namespace pve_discovery {

const char *const probe_vms = "proxmox.vms";
const char *const probe_storages = "proxmox.storages";

bool describe_guests(pve_checks::api_client &client, const pve_checks::settings &defaults, nscapi::discovery::response &out, std::string &error) {
  pve_checks::node_scope scope;
  if (!pve_checks::fetch_scope(client, defaults, scope, error)) return false;
  boost::json::value r;
  if (!pve_checks::fetch_data(client, "/cluster/resources?type=vm", r, error)) return false;
  std::vector<pve_checks::guest> all;
  if (!pve_checks::parse_guests(r, all, error)) {
    error = pve_checks::unexpected_answer(client, error);
    return false;
  }
  std::vector<pve_checks::guest> guests;
  for (const pve_checks::guest &g : all) {
    if (scope.contains(g.node)) guests.push_back(g);
  }
  std::sort(guests.begin(), guests.end(), [](const pve_checks::guest &a, const pve_checks::guest &b) { return a.vmid < b.vmid; });
  // One id space across both types here (the facts keep two lists), so a VM
  // and a container sharing a name are told apart by their VMIDs.
  const std::vector<std::string> ids = pve_facts::record_ids(guests);
  for (std::size_t i = 0; i < guests.size(); ++i) {
    const pve_checks::guest &g = guests[i];
    out.record(ids[i]).value("vmid", g.vmid).value("type", g.type).value("node", g.node).value("status", g.state).value("template", g.is_template);
  }
  return true;
}

bool describe_storages(pve_checks::api_client &client, const pve_checks::settings &defaults, nscapi::discovery::response &out, std::string &error) {
  pve_checks::node_scope scope;
  if (!pve_checks::fetch_scope(client, defaults, scope, error)) return false;
  boost::json::value r;
  if (!pve_checks::fetch_data(client, "/cluster/resources?type=storage", r, error)) return false;
  std::vector<pve_checks::storage_entry> entries;
  if (!pve_checks::parse_storages(r, entries, error)) {
    error = pve_checks::unexpected_answer(client, error);
    return false;
  }
  for (const pve_checks::storage_row &row : pve_checks::group_storages(entries, [&scope](const std::string &node) { return scope.contains(node); })) {
    out.record(row.label)
        .value("storage", row.name)
        .value("type", row.type)
        .value("content", row.content)
        .value("shared", row.shared)
        .value("node", pve_checks::join_names(row.nodes))
        .value("status", row.state);
  }
  return true;
}

}  // namespace pve_discovery
