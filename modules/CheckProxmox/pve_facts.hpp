// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/json.hpp>
#include <cstddef>
#include <ctime>
#include <map>
#include <mutex>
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
  // The SMBIOS UUID of a qemu guest, by VMID, canonical (facts/smbios_uuid.hpp):
  // filled by resolve_smbios_uuids(), absent for a guest it could not read.
  std::map<long long, std::string> smbios_uuids;
  // Why some guests carry no smbios_uuid this round (a refused or failed
  // config request); one redacted line, "" when nothing went wrong.
  std::string smbios_uuid_note;
};

// --- smbios_uuid: the guest-to-VM join key -------------------------------------
//
// A QEMU guest's SMBIOS system UUID is the `uuid=` of its `smbios1` setting,
// which Proxmox VE writes when the VM is created and regenerates on a clone
// (qemu-server: create_vm, clone_vm). QEMU stores it in the guest's firmware
// so that the guest reads the same string back (facts/smbios_uuid.hpp), and
// CheckSystem inside the guest reports it as `hardware.smbios_uuid`. Publishing
// it here, as `proxmox.vms[].smbios_uuid`, is what lets a consumer join the
// two.
//
// /cluster/resources does not carry it: it is only in the VM's configuration,
// GET /nodes/{node}/qemu/{vmid}/config, one request per VM (VM.Audit on
// /vms/{vmid}, which PVEAuditor has; the API proxies it to the node the VM is
// on). That is N requests where the rest of the set is one, so they are made
// only in the facts path, never by a check or the metrics walk, and bounded:
//
//  - a UUID is cached per VMID for `uuid_ttl` and re-read after that, or when
//    the guest's name changes (a VMID reused for a new VM), or on a manual
//    refresh;
//  - at most `max_config_requests` configs are read per round, the never-tried
//    first, then the due re-reads, then the ones whose last read failed, so a
//    large cluster fills in over a few rounds and a guest whose config cannot
//    be read never holds up the others. A value that is past `uuid_ttl` only
//    because its turn has not come is still published;
//  - a guest on an offline node, and a template (it never runs, and a clone
//    gets a UUID of its own), is not asked for;
//  - a request that fails leaves that guest's key absent (a value read before
//    is kept until it is two `uuid_ttl` old) and is retried after
//    `uuid_retry`; a refused token (401/403), an unreachable API or three
//    failures in a row end the round's requests. None of it fails the set.
//
// LXC containers have no SMBIOS of their own (they see the node's), so they
// get no key at all.

// Per round, and between two re-reads of one guest.
extern const std::size_t max_config_requests;
extern const std::time_t uuid_ttl;
extern const std::time_t uuid_retry;

// The `uuid=` of an `smbios1` property string ("uuid=…,manufacturer=…"),
// canonical; "" when there is none or it is not a usable UUID.
std::string smbios1_uuid(const std::string &smbios1);

// The same from a /config answer's data object.
std::string config_smbios_uuid(const boost::json::value &config);

// What the module remembers between rounds. Shared by the scheduled and a
// manual round, which may overlap; nothing is held locked across a request.
class uuid_cache {
 public:
  struct entry {
    std::string name;          // the guest's name when it was read: a change means a new VM
    std::string uuid;          // "" when the config had none
    std::time_t read_at = 0;   // last successful read, 0 never
    std::time_t tried_at = 0;  // last attempt, successful or not
  };

  void clear();
  std::map<long long, entry> copy() const;
  void store(const std::map<long long, entry> &entries);

 private:
  mutable std::mutex mutex_;
  std::map<long long, entry> entries_;
};

// Which guests to read this round, in order, at most max_config_requests: the
// never-tried (or renamed) first, then the due re-reads, then the ones whose
// last read failed, oldest attempt first in each. Pure, exposed for tests.
std::vector<const pve_checks::guest *> config_candidates(const std::vector<pve_checks::guest> &vms, const std::map<long long, uuid_cache::entry> &cache,
                                                         std::time_t now, bool manual);

// Fill snap.smbios_uuids for snap.vms through `client`, as described above.
// Never fails: what could not be read is left out and said in
// snap.smbios_uuid_note.
void resolve_smbios_uuids(pve_checks::api_client &client, snapshot &snap, uuid_cache &cache, std::time_t now, bool manual);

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
