// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <cstddef>
#include <ctime>
#include <string>
#include <vector>

#include "pve_client.hpp"
#include "pve_model.hpp"
#include "pve_scope.hpp"
#include "pve_settings.hpp"

namespace nscapi {
namespace facts {
class response;
}
}  // namespace nscapi

// The `proxmox` fact set: which Proxmox VE release and cluster the agent
// watches, and the guests on the nodes in its scope.
//
// The inventory, not the monitoring: a guest is listed with what it is (its
// VMID, node, allocated vCPUs, memory and disk, tags, pool, whether it is a
// template or HA-managed), never with what it is doing. State, uptime, CPU,
// a lock and the HA state move from one round to the next, a value that moves
// every round bumps the document's revision every round for no new
// information, and check_proxmox_vms is where they live.
//
// The guests are scoped by the `node` setting exactly as check_proxmox_vms
// scopes them, and their record id is what that check calls `vm`, so a
// failing check finds its record.
namespace pve_facts {

// The fact set this module produces, and the three enableable ids in it. The
// ids are the settings keys under [/settings/proxmox/facts]: `proxmox` is the
// cluster record, `proxmox.vms` and `proxmox.containers` the two lists.
extern const char *const set_proxmox;
extern const char *const id_cluster;
extern const char *const id_vms;
extern const char *const id_containers;
extern const char *const key_vms;
extern const char *const key_containers;

// The most records either list will ship. The whole facts document lives
// inside `[/settings/facts] max size` (1 MiB by default) and a set that would
// push it past that is rejected whole by the core, so each list stops here
// and the set carries an error saying how many there were, as docker's lists
// do.
extern const std::size_t max_records;

// Which of the three an operator turned on. gather() fetches only what they
// need, and publish() writes only that.
struct selection {
  bool cluster = false;
  bool vms = false;
  bool containers = false;
  bool any() const { return cluster || vms || containers; }
};

// Everything one round collected. Gathered whole before anything is
// published: a round that read the version but could not list the guests
// must not replace a set that has both with one that has only the version.
struct snapshot {
  pve_checks::version_info version;
  pve_checks::cluster_status status;
  std::vector<std::string> nodes;             // the nodes in scope, in the cluster's spelling
  std::vector<pve_checks::guest> vms;         // qemu guests in scope, by VMID
  std::vector<pve_checks::guest> containers;  // lxc guests in scope, by VMID
};

// The record id of each guest, in the order given: its name - what
// check_proxmox_vms calls `vm` - or its VMID when it has none. Proxmox VE does
// not require names to be unique and an id has to be unique in its list, so a
// name (or bare VMID) shared by several guests has the VMID appended on every
// one of them: `web01 (100)`. A guest whose name is itself such an id
// ("web01 (100)" next to two web01) takes its own VMID too: `web01 (100) (107)`,
// and so on until every id in the list is unique.
std::vector<std::string> record_ids(const std::vector<pve_checks::guest> &guests);

// The tags as a list: the API joins them with ';'. Sorted, so a reorder in
// the guest's config is not a change.
std::vector<std::string> split_tags(const std::string &tags);

// Fetch what `what` needs through `client`: /version for the cluster record,
// /cluster/status for the record or to resolve the `node` setting, and
// /cluster/resources?type=vm for either list. False, with one redacted line
// in `error`, when any request or the scope fails; `out` is then not to be
// published.
bool gather(const selection &what, pve_checks::api_client &client, const pve_checks::settings &defaults, snapshot &out, std::string &error);

// Add the `proxmox` set, with the parts of `snap` that `what` selects, to
// `out`. `taken_at` stamps when the values were read.
void publish(const selection &what, const snapshot &snap, std::time_t taken_at, nscapi::facts::response &out);

}  // namespace pve_facts
