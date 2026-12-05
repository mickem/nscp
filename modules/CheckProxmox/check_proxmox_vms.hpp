// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <memory>
#include <nscapi/protobuf/command.hpp>

#include "pve_client.hpp"
#include "pve_settings.hpp"

namespace pve_checks {

// check_proxmox_vms: one row per QEMU VM and LXC container from
// GET /cluster/resources?type=vm, scoped by the `node` setting (which costs
// one GET /cluster/status unless it is "*").
void check_proxmox_vms(const settings &defaults, const PB::Commands::QueryRequestMessage::Request &request,
                       PB::Commands::QueryResponseMessage::Response *response, const fetcher_factory &make_fetcher,
                       const std::shared_ptr<failover_memory> &memory = std::shared_ptr<failover_memory>());

}  // namespace pve_checks
