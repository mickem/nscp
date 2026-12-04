// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>

#include "pve_client.hpp"
#include "pve_settings.hpp"

namespace nscapi {
namespace discovery {
class response;
}
}  // namespace nscapi

// The CheckProxmox discovery probes (module.json "discovery"): what the
// configured API token sees on the nodes in scope, asked at once and kept
// nowhere. A probe takes no arguments - the urls, the token and the `node`
// scope are the saved settings, exactly as for the checks - so it cannot be
// pointed at another cluster or credential.
namespace pve_discovery {

extern const char *const probe_vms;
extern const char *const probe_storages;

// proxmox.vms: one record per guest (QEMU VM and LXC container) on the nodes
// in scope, templates included, by the id check_proxmox_vms and the
// proxmox.vms / proxmox.containers facts give it. False, with one redacted
// line in `error`, when a request fails; nothing is written then.
bool describe_guests(pve_checks::api_client &client, const pve_checks::settings &defaults, nscapi::discovery::response &out, std::string &error);

// proxmox.storages: one record per row check_proxmox_storage reports - a
// node-local storage per node, a shared storage once - by its `label`.
bool describe_storages(pve_checks::api_client &client, const pve_checks::settings &defaults, nscapi::discovery::response &out, std::string &error);

}  // namespace pve_discovery
