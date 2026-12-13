// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "pve_facts.hpp"

#include <algorithm>
#include <boost/algorithm/string/trim.hpp>
#include <boost/json.hpp>
#include <cctype>
#include <facts/smbios_uuid.hpp>
#include <map>
#include <nscapi/nscapi_facts_helper.hpp>
#include <str/utf8.hpp>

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

// --- smbios_uuid ------------------------------------------------------------------

const std::size_t max_config_requests = 32;
const std::time_t uuid_ttl = 24 * 60 * 60;
const std::time_t uuid_retry = 60 * 60;

std::string smbios1_uuid(const std::string &smbios1) {
  // A property string: comma separated key=value pairs. The values qemu-server
  // allows here are a UUID, base64 or a boolean, none of which holds a comma.
  std::string::size_type start = 0;
  while (start <= smbios1.size()) {
    const std::string::size_type comma = smbios1.find(',', start);
    std::string item = smbios1.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    boost::algorithm::trim(item);
    if (item.compare(0, 5, "uuid=") == 0) return smbios_uuid::normalize(item.substr(5));
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return "";
}

std::string config_smbios_uuid(const boost::json::value &config) {
  if (!config.is_object()) return "";
  const boost::json::value *smbios1 = config.as_object().if_contains("smbios1");
  if (smbios1 == nullptr || !smbios1->is_string()) return "";
  return smbios1_uuid(std::string(smbios1->as_string().c_str()));
}

void uuid_cache::clear() {
  std::lock_guard<std::mutex> guard(mutex_);
  entries_.clear();
}

std::map<long long, uuid_cache::entry> uuid_cache::copy() const {
  std::lock_guard<std::mutex> guard(mutex_);
  return entries_;
}

void uuid_cache::store(const std::map<long long, entry> &entries) {
  std::lock_guard<std::mutex> guard(mutex_);
  entries_ = entries;
}

namespace {

// A node name goes into a request path. Proxmox VE node names are host names;
// anything else is not asked about rather than escaped.
bool usable_node(const std::string &node) {
  if (node.empty() || node.size() > 64) return false;
  for (const char c : node) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '.' && c != '_') return false;
  }
  return true;
}

bool known_as(const std::map<long long, uuid_cache::entry> &cache, const guest &g, const uuid_cache::entry **out) {
  const auto it = cache.find(g.vmid);
  if (it == cache.end() || it->second.name != g.name) return false;
  *out = &it->second;
  return true;
}

}  // namespace

std::vector<const guest *> config_candidates(const std::vector<guest> &vms, const std::map<long long, uuid_cache::entry> &cache, const std::time_t now,
                                             const bool manual) {
  struct candidate {
    const guest *g;
    // 0: never tried (or the VMID now names another guest), 1: due again and
    // its last read worked, 2: its last read failed. The failing ones go last:
    // they are the ones that end a round early, and ahead of the others they
    // would keep every healthy guest from ever being read again.
    int rank;
    std::time_t tried_at;
  };
  std::vector<candidate> due;
  for (const guest &g : vms) {
    // A template never runs, so no agent reports its UUID, and a clone of it
    // gets one of its own. A guest on an offline node cannot be asked: the
    // API proxies the request to that node.
    if (g.type != "qemu" || g.is_template || g.vmid <= 0 || g.state == "unknown" || !usable_node(g.node)) continue;
    const uuid_cache::entry *e = nullptr;
    if (!known_as(cache, g, &e)) {
      due.push_back({&g, 0, 0});
      continue;
    }
    if (!manual) {
      if (e->read_at > 0 && now - e->read_at < uuid_ttl) continue;
      if (e->tried_at > 0 && now - e->tried_at < uuid_retry) continue;
    }
    due.push_back({&g, e->tried_at > e->read_at ? 2 : (e->read_at > 0 ? 1 : 0), e->tried_at});
  }
  std::stable_sort(due.begin(), due.end(), [](const candidate &a, const candidate &b) {
    if (a.rank != b.rank) return a.rank < b.rank;
    return a.tried_at < b.tried_at;
  });
  std::vector<const guest *> out;
  for (std::size_t i = 0; i < due.size() && i < max_config_requests; ++i) out.push_back(due[i].g);
  return out;
}

void resolve_smbios_uuids(pve_checks::api_client &client, snapshot &snap, uuid_cache &cache, const std::time_t now, const bool manual) {
  const pve_checks::target &t = client.get_target();
  std::map<long long, uuid_cache::entry> entries = cache.copy();

  // Forget what is no longer listed: a VMID that comes back is a new VM.
  std::map<long long, uuid_cache::entry> listed;
  for (const guest &g : snap.vms) {
    const auto it = entries.find(g.vmid);
    if (it != entries.end()) listed.insert(*it);
  }
  entries.swap(listed);

  std::size_t failed = 0;
  std::size_t failed_in_a_row = 0;
  std::string first_error;
  for (const guest *g : config_candidates(snap.vms, entries, now, manual)) {
    const std::string path = "/nodes/" + g->node + "/qemu/" + std::to_string(g->vmid) + "/config?current=1";
    uuid_cache::entry &e = entries[g->vmid];
    if (e.name != g->name) e = uuid_cache::entry();
    e.name = g->name;
    e.tried_at = now;
    std::string error;
    bool stop = false;
    try {
      const boost::json::value root = boost::json::parse(client.get(path));
      const boost::json::value *data = root.is_object() ? root.as_object().if_contains("data") : nullptr;
      if (data != nullptr && data->is_object()) {
        e.uuid = config_smbios_uuid(*data);
        e.read_at = now;
        failed_in_a_row = 0;
        continue;
      }
      error = "Unexpected answer from the Proxmox VE API at '" + client.current().address() + "' to GET " + path + ": no \"data\" object";
    } catch (const pve_checks::pve_http_error &ex) {
      error = pve_checks::describe_http_error(t, client.current(), path, ex);
      // A token that is refused here is refused for every guest.
      stop = ex.status() == 401 || ex.status() == 403;
    } catch (const pve_checks::pve_unreachable &ex) {
      error = pve_checks::describe_unreachable(t, ex);
      stop = true;
    } catch (const pve_checks::pve_response_too_large &) {
      error = pve_checks::describe_too_large(t, client.current(), path);
    } catch (const std::exception &ex) {
      error = "Failed to read the configuration of VM " + std::to_string(g->vmid) + " from the Proxmox VE API: " + utf8::utf8_from_native(ex.what());
    }
    ++failed;
    ++failed_in_a_row;
    if (first_error.empty()) first_error = pve_checks::redact(t, error);
    // A few failures in a row say the API is not going to answer this round.
    // In a row: a broken config here and there is that guest's problem.
    if (stop || failed_in_a_row >= 3) break;
  }
  cache.store(entries);

  for (const guest &g : snap.vms) {
    if (g.is_template) continue;
    const uuid_cache::entry *e = nullptr;
    if (!known_as(entries, g, &e) || e->uuid.empty() || e->read_at == 0) continue;
    // A value whose re-read failed and that is two lifetimes old is no longer
    // vouched for. One that is merely waiting for its turn (more guests than
    // a day of rounds can read, a long facts interval) is kept: nothing says
    // it changed.
    if (e->tried_at > e->read_at && now - e->read_at >= 2 * uuid_ttl) continue;
    snap.smbios_uuids[g.vmid] = e->uuid;
  }
  if (!first_error.empty()) {
    snap.smbios_uuid_note = "The configuration of " + std::to_string(failed) + " virtual machine(s) could not be read, so smbios_uuid is missing where it " +
                            "was not known already: " + first_error;
  }
}

namespace {

// The VMIDs of guests that share an SMBIOS UUID: a VM restored from a backup
// as a new VMID without "unique", or a config copied by hand. Which of them
// an agent reporting that UUID is cannot be told from here, so none of them
// carries the key.
std::map<long long, bool> shared_uuids(const std::map<long long, std::string> &uuids, std::vector<long long> &shared) {
  std::map<std::string, std::vector<long long>> by_uuid;
  for (const auto &u : uuids) by_uuid[u.second].push_back(u.first);
  std::map<long long, bool> out;
  for (const auto &group : by_uuid) {
    if (group.second.size() < 2) continue;
    for (const long long vmid : group.second) {
      out[vmid] = true;
      shared.push_back(vmid);
    }
  }
  std::sort(shared.begin(), shared.end());
  return out;
}

// One list, capped. Returns the truncation note, or "" when everything fit.
std::string publish_guests(nscapi::facts::section &set, const char *key, const std::vector<guest> &guests, const char *what,
                           const std::map<long long, std::string> &uuids = std::map<long long, std::string>(),
                           const std::map<long long, bool> &ambiguous = std::map<long long, bool>()) {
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
    const auto uuid = uuids.find(g.vmid);
    if (uuid != uuids.end() && ambiguous.count(g.vmid) == 0) record.value("smbios_uuid", uuid->second);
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
  std::vector<long long> shared;
  if (what.vms) {
    const std::map<long long, bool> ambiguous = shared_uuids(snap.smbios_uuids, shared);
    truncated = publish_guests(set, key_vms, snap.vms, "virtual machines", snap.smbios_uuids, ambiguous);
  }
  if (what.containers) {
    const std::string more = publish_guests(set, key_containers, snap.containers, "containers");
    if (!more.empty()) truncated += (truncated.empty() ? "" : "; ") + more;
  }
  std::string notes;
  if (!truncated.empty()) notes = truncated + ", to keep the facts document inside its size budget";
  if (what.vms && !shared.empty()) {
    std::string list;
    for (std::size_t i = 0; i < shared.size() && i < 10; ++i) list += (list.empty() ? "" : ", ") + std::to_string(shared[i]);
    if (shared.size() > 10) list += ", ...";
    notes += (notes.empty() ? "" : "; ") + std::string("VMIDs ") + list +
             " share an SMBIOS UUID (a restore or a copied configuration), so none of them carries smbios_uuid: give each its own `uuid` in "
             "its SMBIOS settings (`smbios1`)";
  }
  if (what.vms && !snap.smbios_uuid_note.empty()) notes += (notes.empty() ? "" : "; ") + snap.smbios_uuid_note;
  if (!notes.empty()) out.error(set_proxmox, notes);
  out.gathered(set_proxmox, taken_at);
}

}  // namespace pve_facts
