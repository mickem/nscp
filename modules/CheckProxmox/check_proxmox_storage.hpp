// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <memory>
#include <nscapi/protobuf/command.hpp>

#include "pve_client.hpp"
#include "pve_settings.hpp"

namespace pve_checks {

// check_proxmox_storage: one row per node-local storage per node and one per
// shared storage, from GET /cluster/resources?type=storage, scoped by the
// `node` setting (which costs one GET /cluster/status unless it is "*").
void check_proxmox_storage(const settings &defaults, const PB::Commands::QueryRequestMessage::Request &request,
                           PB::Commands::QueryResponseMessage::Response *response, const fetcher_factory &make_fetcher,
                           const std::shared_ptr<failover_memory> &memory = std::shared_ptr<failover_memory>());

}  // namespace pve_checks
