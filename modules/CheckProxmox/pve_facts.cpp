// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "pve_facts.hpp"

#include <algorithm>
#include <boost/algorithm/string/trim.hpp>
#include <boost/json.hpp>
#include <map>
#include <nscapi/nscapi_facts_helper.hpp>

#include "pve_query.hpp"

namespace pve_facts {

using pve_checks::guest;

const char *const set_proxmox = "proxmox";
const char *const id_cluster = "proxmox";
const char *const id_vms = "proxmox.vms";
const char *const id_containers = "proxmox.containers";
const char *const key_vms = "vms";
const char *const key_containers = "containers";
const std::size_t max_records = 2500;

std::vector<std::string> record_ids(const std::vector<guest> &guests) {
  std::map<std::string, int> seen;
  for (const guest &g : guests) seen[g.label()] += 1;
  std::vector<std::string> ids;
  ids.reserve(guests.size());
  std::vector<bool> suffixed;
  suffixed.reserve(guests.size());
  for (const guest &g : guests) {
    const std::string base = g.label();
    // VMIDs are unique across a cluster, so appending one settles a shared name.
    const bool dup = seen[base] > 1;
    ids.push_back(dup ? base + " (" + std::to_string(g.vmid) + ")" : base);
    suffixed.push_back(dup);
  }
  // A guest literally named like a suffixed id ("db01 (101)" next to two
  // "db01") still collides. Two suffixed ids cannot (the VMID is the tail),
  // so it is always a plain one that has to give way: it takes its VMID as
  // well. That can collide with yet another plain name, hence the loop; each
  // round suffixes at least one id, so it ends.
  for (bool changed = true; changed;) {
    changed = false;
    std::map<std::string, int> count;
    for (const std::string &id : ids) count[id] += 1;
    for (std::size_t i = 0; i < ids.size(); ++i) {
      if (suffixed[i] || count[ids[i]] < 2) continue;
      ids[i] += " (" + std::to_string(guests[i].vmid) + ")";
      suffixed[i] = true;
      changed = true;
    }
  }
  return ids;
}

std::vector<std::string> split_tags(const std::string &tags) {
  std::vector<std::string> out;
  std::string::size_type start = 0;
  while (start <= tags.size()) {
    const auto sep = tags.find(';', start);
    std::string tag = tags.substr(start, sep == std::string::npos ? std::string::npos : sep - start);
    boost::algorithm::trim(tag);
    if (!tag.empty()) out.push_back(tag);
    if (sep == std::string::npos) break;
    start = sep + 1;
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

bool gather(const selection &what, pve_checks::api_client &client, const pve_checks::settings &defaults, snapshot &out, std::string &error) {
  out = snapshot();
  if (!what.any()) return true;
  if (what.cluster) {
    boost::json::value v;
    if (!pve_checks::fetch_data(client, "/version", v, error)) return false;
    if (!pve_checks::parse_version(v, out.version, error)) {
      error = pve_checks::unexpected_answer(client, error);
      return false;
    }
  }
  // The record needs the cluster's name and nodes; the lists need the node
  // names to resolve the scope, unless it is "*". One request either way.
  pve_checks::node_scope scope;
  if (what.cluster || pve_checks::scope_needs_node_list(defaults.node)) {
    if (!pve_checks::fetch_cluster_status(client, out.status, error)) return false;
    if (!pve_checks::resolve_node_scope(defaults.node, defaults.local_hostname, out.status.names(), scope, error)) return false;
    out.nodes = scope.all ? out.status.names() : scope.nodes;
  }
  if (what.vms || what.containers) {
    boost::json::value r;
    if (!pve_checks::fetch_data(client, "/cluster/resources?type=vm", r, error)) return false;
    std::vector<guest> guests;
    if (!pve_checks::parse_guests(r, guests, error)) {
      error = pve_checks::unexpected_answer(client, error);
      return false;
    }
    // By VMID, so an unchanged set of guests is an unchanged document
    // whatever order the API listed them in.
    std::sort(guests.begin(), guests.end(), [](const guest &a, const guest &b) { return a.vmid < b.vmid; });
    for (const guest &g : guests) {
      if (!scope.contains(g.node)) continue;
      // parse_guests() keeps qemu and lxc entries only.
      if (g.type == "qemu") {
        out.vms.push_back(g);
      } else {
        out.containers.push_back(g);
      }
    }
  }
  return true;
}

namespace {

// One list, capped. Returns the truncation note, or "" when everything fit.
std::string publish_guests(nscapi::facts::section &set, const char *key, const std::vector<guest> &guests, const char *what) {
  // Written even when empty: a cluster with no containers has told us
  // something, and an absent list would read as "not collected".
  nscapi::facts::record_list list = set.list(key);
  const std::vector<std::string> ids = record_ids(guests);
  const std::size_t count = (std::min)(guests.size(), max_records);
  for (std::size_t n = 0; n < count; ++n) {
    const guest &g = guests[n];
    nscapi::facts::section record = list.record(ids[n]);
    record.value("vmid", g.vmid).value("name", g.name).value("node", g.node);
    // Zero is "not reported" (a guest on an offline node carries none of
    // these), and the builder writes a number as it is given.
    if (g.vcpus > 0) record.value("vcpus", g.vcpus);
    if (g.memory_max > 0) record.value("memory_bytes", g.memory_max);
    if (g.disk_max > 0) record.value("disk_bytes", g.disk_max);
    record.value("template", g.is_template);
    const std::vector<std::string> tags = split_tags(g.tags);
    if (!tags.empty()) record.strings("tags", tags);
    record.value("pool", g.pool);
    record.value("ha_managed", !g.ha_state.empty());
  }
  if (guests.size() <= count) return "";
  return "The nodes in scope have " + std::to_string(guests.size()) + " " + what + "; only the first " + std::to_string(count) + " are reported";
}

}  // namespace

void publish(const selection &what, const snapshot &snap, const std::time_t taken_at, nscapi::facts::response &out) {
  if (!what.any()) return;
  nscapi::facts::section set = out.set(set_proxmox);
  if (what.cluster) {
    set.value("version", snap.version.version).value("release", snap.version.release);
    set.value("clustered", snap.status.clustered);
    if (snap.status.clustered) set.value("cluster", snap.status.name);
    set.strings("nodes", snap.nodes);
  }
  // Where a list is cut short the set is still published: most of an
  // inventory, and the reason it is not all of it, beats the core rejecting
  // the whole set over the size budget. One error per set, so both share it.
  std::string truncated;
  if (what.vms) truncated = publish_guests(set, key_vms, snap.vms, "virtual machines");
  if (what.containers) {
    const std::string more = publish_guests(set, key_containers, snap.containers, "containers");
    if (!more.empty()) truncated += (truncated.empty() ? "" : "; ") + more;
  }
  if (!truncated.empty()) out.error(set_proxmox, truncated + ", to keep the facts document inside its size budget");
  out.gathered(set_proxmox, taken_at);
}

}  // namespace pve_facts
