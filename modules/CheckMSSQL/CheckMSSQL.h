// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/nscapi_facts_helper.hpp>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <nscapi/settings/snapshot.hpp>

#include "mssql_metrics_refresher.hpp"
#include "odbc_query.hpp"

class CheckMSSQL : public nscapi::impl::simple_plugin {
 public:
  CheckMSSQL();
  // The metrics sampler's read calls into this object: it is stopped before
  // any member goes.
  virtual ~CheckMSSQL() { stop_metrics(); }

  // Module calls
  bool loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode);
  bool unloadModule();

  // Host facts
  void fetchFacts(const nscapi::facts::request &request, nscapi::facts::response &response);

  // Metrics (module.json "metrics": "produce"): the last sample the
  // refresher took; never a connection on the caller's thread.
  void fetchMetrics(PB::Metrics::MetricsMessage::Response *response);

  // Discovery probes (module.json "discovery"): mssql.instances (what is
  // installed here, from the registry) and mssql.databases (what the
  // configured login sees on the configured server). Run only when asked.
  void fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response);

  // Check commands
  void check_mssql(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_query(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_databases(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_backup(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_jobs(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_sessions(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_blocking(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_counters(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_availability_groups(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_waits(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_tempdb(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_integrity(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mssql_transactions(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

 private:
  // The module's connection defaults, swapped whole on every load and read
  // whole by every check and facts round (see nscapi/settings/snapshot.hpp).
  nscapi::settings_helper::snapshot<mssql_odbc::connection_info> defaults_;
  // Which parts of the `mssql` fact set this module is configured to produce
  // ([/settings/mssql/facts]). Read by fetchFacts on the core's scheduler
  // thread, written by loadModuleEx on every load, hence atomic.
  std::atomic<bool> facts_server_{false};
  std::atomic<bool> facts_databases_{false};

  // The thread that samples the engine counters for fetchMetrics; null while
  // `metrics` is off. Replaced (the old one stopped) on every load, so a
  // reload's interval and connection take effect.
  std::mutex metrics_mutex_;
  std::shared_ptr<mssql_metrics_refresher> metrics_;
  // How much of the `mssql` bundle fetchMetrics publishes
  // ([/settings/mssql/metrics]). Rebuilt and swapped whole by every load
  // while the core's metrics thread may be reading it.
  nscapi::metrics_level::policy_holder metrics_levels_;
  bool sample_for_metrics(mssql_metrics::sampler &state, mssql_metrics_refresher::snapshot &out, std::string &error);
  std::shared_ptr<mssql_metrics_refresher> metrics_refresher();
  void stop_metrics();
};
