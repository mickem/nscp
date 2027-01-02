// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <atomic>
#include <map>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nsclient/logger/logger.hpp>
#include <service/system_service.hpp>

#include "fact_repository.hpp"
#include "diagnostics_snapshot.hpp"
#include "check_state_store.hpp"
#include "failed_check_store.hpp"
#include "metrics_snapshot.hpp"
#include "nsclient_core_interface.hpp"
#include "plugins/plugin_cache.hpp"
#include "plugins/plugin_manager.hpp"
#include "scheduler_handler.hpp"
#include "storage_manager.hpp"
#include "tag_repository.hpp"

class NSClientT;
typedef service_helper::impl<NSClientT>::system_service NSClient;

#ifdef HAVE_ONBOARDING
class fleet_sync;
#endif

/**
 * Main NSClient++ core class. This is the service core and as such is responsible for pretty much everything.
 * It also acts as a broker for all plugins and other sub threads and such.
 *
 * @version 1.0
 * first version
 *
 * @date 02-12-2005
 *
 * @todo Plugininfy the socket somehow ?
 * It is technically possible to make the socket a plug-in but would it be a good idea ?
 */

class NSClientT : public nsclient::core::core_interface {
 private:
  boost::timed_mutex internalVariables;

  std::string context_;

  std::string service_name_;
  nsclient::logging::logger_instance log_instance_;
  nsclient::core::path_instance path_;
  nsclient::core::plugin_mgr_instance plugins_;
  nsclient::core::storage_manager_instance storage_manager_;
  // Host tags contributed by modules (via NSAPISetTag) and consumed by the
  // web UI and the fleet sync. Created in the constructor and never replaced,
  // so handing the shared_ptr to other threads is safe.
  nsclient::core::tag_repository_instance tags_;
  // The host inventory (facts): produced by modules through fetchFacts on the
  // core's schedule, served on /api/v2/facts and hashed into the fleet state
  // report. Empty until an operator enables a fact set in [/settings/facts].
  // Created in the constructor and never replaced, like tags_.
  nsclient::core::fact_repository_instance facts_;
  // The failed-check log: the last N non-OK check results, recorded by the
  // plugin manager on every dispatch and served through NSAPIFailuresQuery.
  // Created in the constructor and never replaced, like tags_ and facts_.
  nsclient::core::failed_check_store_instance failures_;
  // System health: the current state of every check the agent sees, recorded by
  // the plugin manager and served through NSAPIHealthQuery. Created in the
  // constructor and never replaced, like tags_.
  nsclient::core::check_state_store_instance health_;
  // The latest metrics snapshot, kept after every metrics round while the
  // failed-check log captures metrics, so a failure can be recorded with what
  // the system looked like at the time. Created in the constructor and never
  // replaced.
  nsclient::core::metrics_snapshot_store_instance snapshots_;
  // The latest diagnostics snapshot, assembled by the diagnostics round while
  // `capture diagnostics` is on and served on /api/v2/diagnostics. Created in
  // the constructor and never replaced, like snapshots_.
  nsclient::core::diagnostics_snapshot_store_instance diagnostics_;
  // True when `diagnostics interval` is empty: the diagnostics round then runs
  // at the end of every metrics round instead of on a task of its own.
  bool diagnostics_with_metrics_ = true;
  // [/settings/core/metrics]: whether the core publishes its own `workers`
  // bundle. Swapped whole on every reload while the metrics round may be
  // reading it.
  nscapi::metrics_level::policy_holder own_metrics_level_;
  // How many tables the last diagnostics round left out for size, so the
  // warning about it is logged when that changes and not every round.
  std::atomic<std::size_t> diagnostics_oversized_{0};
  // Path overrides supplied via --path-override on the command line. Applied to
  // path_ inside load_configuration_1, after init_settings has loaded
  // boot.ini's [paths] section, so CLI wins over boot.ini.
  std::map<std::string, std::string> cli_path_overrides_;

  task_scheduler::scheduler scheduler_;

#ifdef HAVE_ONBOARDING
  // Fleet configuration sync (see service/fleet_sync.hpp). Only running when
  // the enrollment manifest (agent-state.json, written by `nscp enroll`)
  // exists; survives configuration reloads. Guarded because the scheduler
  // thread reads it (to hand over metrics) while boot/shutdown writes it.
  std::shared_ptr<fleet_sync> fleet_sync_;
  mutable boost::mutex fleet_sync_mutex_;
  std::shared_ptr<fleet_sync> get_fleet_sync() const;
#endif

 public:
  typedef std::multimap<std::string, std::string> plugin_alias_list_type;
  // c-tor, d-tor
  NSClientT();
  virtual ~NSClientT();

  // Startup/Shutdown
  bool load_configuration_1();
  bool load_configuration_2(const bool override_log = false);
  bool boot_load_active_plugins();
  void boot_load_all_plugin_files();
  bool boot_load_single_plugin(const std::string& plugin);
  bool boot_start_plugins(bool boot);

  bool stop_nsclient();
  void set_settings_context(std::string context) { context_ = context; }
  void set_cli_path_overrides(std::map<std::string, std::string> overrides) { cli_path_overrides_ = std::move(overrides); }

  NSCAPI::errorReturn reload(const std::string module);
  // Runs a reload and records that it finished, and how
  // (nsclient::core::reload_status).
  bool do_reload(const std::string module);

  // Service API
  static NSClient* get_global_instance();
  void handle_startup(std::string service_name);
  void handle_shutdown(std::string service_name);
#ifdef _WIN32
  void handle_session_change(unsigned long dwSessionId, bool logon);
#endif

  // Core API interface (get modules)
  nsclient::logging::logger_instance get_logger() { return log_instance_; }
  nsclient::core::plugin_mgr_instance get_plugin_manager() { return plugins_; }
  nsclient::core::path_instance get_path() { return path_; }
  nsclient::core::plugin_cache* get_plugin_cache() { return plugins_->get_plugin_cache(); }
  nsclient::core::storage_manager_instance get_storage_manager() override { return storage_manager_; }
  nsclient::core::tag_repository_instance get_tag_repository() { return tags_; }
  nsclient::core::fact_repository_instance get_fact_repository() { return facts_; }
  nsclient::core::failed_check_store_instance get_failed_check_store() { return failures_; }
  nsclient::core::check_state_store_instance get_check_state_store() { return health_; }
  nsclient::core::diagnostics_snapshot_store_instance get_diagnostics_store() { return diagnostics_; }

  struct service_controller {
    std::string service;
    service_controller(std::string service) : service(service) {}
    service_controller(const service_controller& other) : service(other.service) {}
    service_controller& operator=(const service_controller& other) {
      service = other.service;
      return *this;
    }
    void stop();
    void start();
    std::string get_service_name() { return service; }
    bool is_started();
  };

  service_controller get_service_control();

  void process_metrics();
  // Run one facts round. `reason` is what producers see: startup, scheduled,
  // reload or manual (the console verb and POST /api/v2/facts/refresh).
  // `reread_max_size`: apply [/settings/facts] max size inside the round (a
  // reload), so what it drops is published with what the round stores.
  void process_facts(const std::string &reason, bool reread_max_size = false);
  // Run one diagnostics round: ask every producer for its sections, add the
  // core's own, cap and keep the result as the latest snapshot. A no-op
  // (which also forgets the last snapshot) while `capture diagnostics` is off.
  void process_diagnostics();
  // Drop the checks that have stopped reporting, and tell whoever listens
  // that the overall status changed since the last round.
  void process_health();

 private:
  void reloadPlugins();
  // The reload itself; do_reload() is the only caller.
  bool run_reload(const std::string &module);
  void unloadPlugins();
  // Start the fleet sync thread when the enrollment manifest exists (no-op
  // otherwise, and in builds without OpenSSL).
  // Declare [/settings/core], [/settings/facts] and [/settings/core/failed
  // checks]. Reads nothing, so it also runs when the agent is not booted
  // (`nscp settings --validate`, `--generate`).
  void register_core_settings();
  // Apply [/settings/facts] and, when a fact set is enabled, schedule the
  // refresh round. Done at boot, before the first round runs.
  void boot_facts();
  // Apply [/settings/core/failed checks].
  void boot_failed_checks();
  // Re-read [/settings/core/failed checks] and apply it to the store. Called at
  // boot and on every settings reload.
  void read_failed_check_settings();
  // The same for [/settings/core/health].
  void read_health_settings();
  // Log what `nscp settings --validate` would report: a warning per section or
  // key that is certainly wrong, debug lines for the ones that only nothing
  // loaded happens to use. Runs once every module has registered its settings.
  void report_settings_problems();
  void read_facts_max_size();
  // Re-read [/settings/core/metrics]. Called at boot and on every reload.
  void read_metrics_level();
  // Build the `agent` fact set (or drop it, when [/settings/facts] agent is
  // off) ahead of every facts round.
  void collect_agent_facts();
  bool is_enrolled();
  void boot_fleet_sync();
  void stop_fleet_sync();

  PB::Metrics::MetricsBundle ownMetricsFetcher();
};
