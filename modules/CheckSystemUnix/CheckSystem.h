// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <atomic>
#include <facts/host_facts.hpp>
#include <nscapi/nscapi_diagnostics_helper.hpp>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/nscapi_facts_helper.hpp>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/metrics.hpp>

#include "check_oom.h"
#include "diagnostics_thread.hpp"
#include "filter_config_object.hpp"
#include "realtime_thread.hpp"

class CheckSystem : public nscapi::impl::simple_plugin {
  // A reload replaces the collector while checks are running: the core calls
  // loadModuleEx(reloadStart) on the live module without waiting for the
  // threads that are inside handleCommand. Publishing the pointer atomically
  // and taking a copy in every check keeps the old instance alive until the
  // last check that observed it returns, instead of freeing its buffers under
  // a check that is reading them.
  std::shared_ptr<pdh_thread> collector_;
  // The services and journal diagnostics ([/settings/system/unix/diagnostics]
  // services, errors); null while both are off. Published and read
  // atomically, like the collector.
  std::shared_ptr<systemd_diagnostics::collector> diagnostics_;

  // Configured timezone for `check_uptime`, cached in loadModuleEx (issue #365).
  // See `include/nscp_time.hpp` for the supported value syntax.
  std::string timezone_;

  // Which fact sets this module is configured to produce
  // ([/settings/system/unix/facts]). Read by fetchFacts on the core's
  // schedule and written by loadModuleEx, which a reload runs on the live
  // module while that schedule is ticking - hence atomic rather than plain
  // bools.
  std::atomic<bool> facts_os_{false};
  std::atomic<bool> facts_hardware_{false};
  std::atomic<bool> facts_network_interfaces_{false};
  std::atomic<bool> facts_software_installed_{false};
  std::atomic<bool> facts_services_installed_{false};
  // The last gathered snapshot. These facts cannot change without the host
  // rebooting, so a scheduled round reports what this holds and says how old
  // it is; see host_facts::should_regather.
  host_facts::snapshot_cache facts_cache_;
  // How much of each metrics section fetchMetrics publishes
  // ([/settings/system/unix/metrics]). Rebuilt and swapped whole by every
  // load, a reload included, while the metrics thread may be reading it.
  nscapi::metrics_level::policy_holder metrics_levels_;
  // When the kernel's count of OOM kills was seen to grow, for check_oom. Kept
  // across a reload, which would otherwise forget the recent ones; does its own
  // locking.
  oom_check::kill_watch oom_watch_;

 public:
  CheckSystem() : simple_plugin() {}
  virtual ~CheckSystem() = default;

  virtual bool loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode);
  virtual bool unloadModule();

  void fetchMetrics(PB::Metrics::MetricsMessage::Response *response);

  // Host facts
  void fetchFacts(const nscapi::facts::request &request, nscapi::facts::response &response);
  // Discovery probes (module.json "discovery"): host.software and
  // host.services, what is installed and running here, which the
  // recommender reads. Run only when asked.
  void fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response);
  // Diagnostics ([/settings/system/unix/diagnostics]): copies the collector's
  // last ranked process sample and what the diagnostics thread last read
  // from systemctl and the journal; never walks /proc or runs a tool itself.
  void fetchDiagnostics(PB::Diagnostics::DiagnosticsMessage *response);

  void check_service(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_memory(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_process(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_cpu(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_load(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_cpu_utilization(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_kernel_stats(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_swap_io(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_pressure(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_oom(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_uptime(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_pagefile(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_os_version(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_os_updates(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_installed_software(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_hostname(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_pending_reboot(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_hardware(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_kernel_memory(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_cpu_frequency(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_temperature(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_sensors(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_battery(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_network(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_process_history(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_process_history_new(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

  // The collector as the check threads must read it. Never copy the member
  // directly from a check: a reload can replace it while the copy is taken.
  std::shared_ptr<pdh_thread> get_collector() const { return std::atomic_load(&collector_); }
};
