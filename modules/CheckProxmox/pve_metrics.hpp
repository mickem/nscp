// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <cstddef>
#include <nscapi/protobuf/metrics.hpp>
#include <string>
#include <vector>

#include "pve_client.hpp"
#include "pve_model.hpp"
#include "pve_settings.hpp"

// The `proxmox` metrics: the cluster, and its nodes, guests and storage in
// the scope of the `node` setting, as the checks scope them.
//
// One walk of the API - GET /version, /cluster/status and
// /cluster/resources?type=node|vm|storage - fills a snapshot, and publish()
// turns the last good snapshot into a bundle. The walk is HTTP and runs on
// the refresher's thread (pve_metrics_refresher.hpp), never on the core's
// metrics thread; publish() is what fetchMetrics calls.
//
// Keys are the wire format (/api/v2/metrics, the web UI, Graphite, ...), so
// they are chosen once:
//
//   proxmox.up                          1 when the last walk succeeded
//   proxmox.last_success_age            seconds since the last walk that did
//   proxmox.cluster.<name>              quorate, nodes, nodes_online, guests_unpublished,
//                                       version / release / cluster (strings)
//   proxmox.cluster.<type>.guests       per guest type (qemu, lxc), templates excluded,
//   proxmox.cluster.<type>.guests_running   labelled type=
//   proxmox.node.<node>.<name>          labelled node=
//   proxmox.guest.<vmid>.<name>         labelled vmid=, name=, node=, type=
//   proxmox.storage.<label>.<name>      labelled storage= (and node= for node-local storage)
//
// A guest is keyed by its VMID - unique in a cluster and stable across a
// rename - and carries its name as a label. A storage is keyed the way
// check_proxmox_storage labels it: the name for a shared storage, node/name
// for a node-local one.
namespace pve_metrics {

// What one walk read, already scoped by the `node` setting. Guests exclude
// templates and are sorted by VMID.
struct snapshot {
  pve_checks::version_info version;
  pve_checks::cluster_status status;
  std::vector<pve_checks::node_resource> nodes;
  std::vector<pve_checks::guest> guests;
  std::vector<pve_checks::storage_row> storages;
};

// The most guests published one by one. A cluster with more still counts
// every guest in the per-type totals, and says how many it left out in
// proxmox.cluster.guests_unpublished. The same limit as the fact lists.
extern const std::size_t max_guests;

// Walk the API. On failure `error` says why (redacted like the checks'
// messages) and `out` is unspecified.
bool gather(pve_checks::api_client &client, const pve_checks::settings &defaults, snapshot &out, std::string &error);

// What fetchMetrics knows when it publishes.
struct publication {
  // The snapshot to publish, or null to publish no cluster, node, guest or
  // storage values at all (no walk has succeeded, or the last success is too
  // old to stand for the cluster now).
  const snapshot *data = nullptr;
  // Whether the most recent walk succeeded and is recent enough to stand for
  // the cluster now (see pve_metrics_refresher::publication_of).
  bool up = false;
  // Publish nothing at all: the walks have only just started.
  bool silent = false;
  // Seconds since the most recent walk that succeeded; negative when none has.
  long long last_success_age = -1;
};

// Append the `proxmox` bundle to `response`.
void publish(const publication &what, PB::Metrics::MetricsMessage::Response *response);

}  // namespace pve_metrics
