// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/nscapi_facts_helper.hpp>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/plugin.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <nscapi/settings/snapshot.hpp>
#include <set>
#include <string>

#include "pve_client.hpp"
#include "pve_facts.hpp"
#include "pve_metrics_refresher.hpp"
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
  // The guests' SMBIOS UUIDs read for `proxmox.vms`, so each VM's config is
  // read once a day rather than once a round. Cleared on every load.
  pve_facts::uuid_cache uuid_cache_;
  // The thread that walks the API for fetchMetrics, started by the first
  // fetchMetrics; null while `metrics` is off. Replaced (the old one stopped) on every load, so a reload's
  // interval, urls and scope take effect and no stale snapshot outlives it.
  std::mutex metrics_mutex_;
  std::shared_ptr<pve_metrics_refresher> metrics_;
  // How much of each section of the `proxmox` bundle fetchMetrics publishes
  // ([/settings/proxmox/metrics]). Rebuilt and swapped whole by every load
  // while the core's metrics thread may be reading it.
  nscapi::metrics_level::policy_holder metrics_levels_;

  // `user_agent` tells the metrics walk apart from the checks in pveproxy's
  // access log.
  pve_checks::fetcher make_api_fetcher(const pve_checks::target &target, const std::string &user_agent = "NSClient++ CheckProxmox");
  bool walk_for_metrics(pve_metrics::snapshot &out, std::string &error, const std::function<bool()> &stopping);
  std::shared_ptr<pve_metrics_refresher> metrics_refresher();
  void stop_metrics();
  pve_checks::fetcher_factory api_fetcher_factory() {
    return [this](const pve_checks::target &target) { return make_api_fetcher(target); };
  }
  std::shared_ptr<pve_checks::failover_memory> failover() const { return std::atomic_load(&failover_); }
  bool first_warning_for(const std::string &key);

 public:
  CheckProxmox() {}
  // The refresher's walk calls into this object: it is stopped before any
  // member it reads goes away.
  ~CheckProxmox() { stop_metrics(); }
  CheckProxmox(const CheckProxmox &) = delete;
  CheckProxmox &operator=(const CheckProxmox &) = delete;

  // Module calls
  bool loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode);
  bool unloadModule();

  // Metrics (module.json "metrics": "produce"): the last snapshot the
  // refresher took; never HTTP on the caller's thread.
  void fetchMetrics(PB::Metrics::MetricsMessage::Response *response);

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
