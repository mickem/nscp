// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/nscapi_facts_helper.hpp>
#include <nscapi/plugin.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/settings/snapshot.hpp>
#include <set>
#include <string>

#include "pve_client.hpp"
#include "pve_settings.hpp"

class CheckProxmox : public nscapi::impl::simple_plugin {
  // The module's settings, swapped whole on every load and read whole by
  // every check (see nscapi/settings/snapshot.hpp).
  nscapi::settings_helper::snapshot<pve_checks::settings> defaults_;
  // Which endpoint answered last, so a node that is down costs one timeout
  // rather than one per check. Replaced on every load: a reload may have
  // reordered the urls.
  std::shared_ptr<pve_checks::failover_memory> failover_ = std::make_shared<pve_checks::failover_memory>();
  // Endpoints already warned about (verification switched off), so the
  // warning is logged once per endpoint rather than once per check.
  std::mutex warned_mutex_;
  std::set<std::string> warned_targets_;
  // Which parts of the `proxmox` fact set fetchFacts builds
  // ([/settings/proxmox/facts]). Read by fetchFacts on the core's scheduler
  // thread, written by loadModuleEx.
  std::atomic<bool> facts_cluster_{false};
  std::atomic<bool> facts_vms_{false};
  std::atomic<bool> facts_containers_{false};

  pve_checks::fetcher make_api_fetcher(const pve_checks::target &target);
  pve_checks::fetcher_factory api_fetcher_factory() {
    return [this](const pve_checks::target &target) { return make_api_fetcher(target); };
  }
  std::shared_ptr<pve_checks::failover_memory> failover() const { return std::atomic_load(&failover_); }
  bool first_warning_for(const std::string &key);

 public:
  CheckProxmox() {}

  // Module calls
  bool loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode);
  bool unloadModule();

  // Host facts
  void fetchFacts(const nscapi::facts::request &request, nscapi::facts::response &response);
  // Discovery probes (module.json "discovery"): proxmox.vms and
  // proxmox.storages, what the configured token sees on the nodes in scope.
  void fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response);

  // Check commands
  void check_proxmox(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_proxmox_vms(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_proxmox_nodes(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_proxmox_storage(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
};
