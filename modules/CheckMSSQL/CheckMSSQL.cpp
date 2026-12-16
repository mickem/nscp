// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckMSSQL.h"

#include <chrono>
#include <ctime>
#include <nscapi/macros.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <str/utf8.hpp>
#include <string>
#include <vector>

#include "check_mssql.hpp"
#include "check_mssql_availability_groups.hpp"
#include "check_mssql_backup.hpp"
#include "check_mssql_blocking.hpp"
#include "check_mssql_counters.hpp"
#include "check_mssql_databases.hpp"
#include "check_mssql_integrity.hpp"
#include "check_mssql_jobs.hpp"
#include "check_mssql_query.hpp"
#include "check_mssql_sessions.hpp"
#include "check_mssql_tempdb.hpp"
#include "check_mssql_transactions.hpp"
#include "check_mssql_waits.hpp"
#include "mssql_facts.hpp"
#include "mssql_instances.hpp"
#include "mssql_metrics.hpp"
#include "mssql_options.hpp"

namespace sh = nscapi::settings_helper;

namespace {
const int kDefaultMetricsInterval = 60;
const int kMinMetricsInterval = 10;
// The last good sample stands for the server for this many intervals.
const int kStaleAfterIntervals = 3;
// A metrics read is bounded however the checks' timeouts are set: a reload
// and unload both join the read in flight, so `timeout = 0` (ODBC: wait for
// ever) must not reach it. The bounds are the settings' defaults, so a
// metrics read never gives up sooner than a check does on an install that
// has not touched them.
const int kMaxMetricsLoginTimeout = 10;
const int kMaxMetricsQueryTimeout = 30;

int bounded_timeout(const int configured, const int limit) { return configured <= 0 || configured > limit ? limit : configured; }
}  // namespace

CheckMSSQL::CheckMSSQL() {}

bool CheckMSSQL::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode) {
  try {
    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias(alias, "mssql");

    // Bound to a fresh struct rather than the live one: the checks and the
    // facts round read the current snapshot on their own threads while this
    // runs, and it is swapped in whole once notify() has filled it.
    mssql_odbc::connection_info fresh;
    // clang-format off
    settings.alias().add_key_to_settings()
      .add_string("hostname", sh::string_key(&fresh.server, "localhost"),
        "SQL SERVER", "Default SQL Server to connect to: host, host\\INSTANCE or host,port.")
      .add_string("driver", sh::string_key(&fresh.driver, ""),
        "ODBC DRIVER", "ODBC driver used to connect; leave empty to auto-detect the newest installed SQL Server driver.")
      .add_string("user", sh::string_key(&fresh.user, ""),
        "SQL USER", "SQL login used to authenticate; leave user and password empty to use Windows integrated authentication.")
      .add_password("password", sh::string_key(&fresh.password, ""),
        "SQL PASSWORD", "Password for the SQL login.")
      .add_string("database", sh::string_key(&fresh.database, ""),
        "DATABASE", "Default database (initial catalog) to connect to.")
      .add_string("connection string", sh::string_key(&fresh.raw_connection_string, ""),
        "CONNECTION STRING", "Raw ODBC connection string; overrides all other connection settings.", true)
      .add_int("timeout", sh::int_key(&fresh.login_timeout, 10),
        "LOGIN TIMEOUT", "Connection (login) timeout in seconds.", true)
      .add_int("query timeout", sh::int_key(&fresh.query_timeout, 30),
        "QUERY TIMEOUT", "Query timeout in seconds.", true)
      .add_bool("trust server certificate", sh::bool_key(&fresh.trust_server_cert, true),
        "TRUST SERVER CERTIFICATE",
        "Accept the server's TLS certificate without validating it (TrustServerCertificate=yes; modern ODBC drivers only). On by default because "
        "ODBC Driver 18 encrypts by default and SQL Server's self-generated certificate does not validate; turn it off once the instance has a "
        "certificate the agent trusts, so a host impersonating the server cannot collect the login. A request that sets trust-cert= describes its own connection and "
        "must bring its own user and password.", true)
      .add_string("encrypt", sh::string_key(&fresh.encrypt, ""),
        "ENCRYPT",
        "Connection encryption (Encrypt=; modern ODBC drivers only): yes, no, mandatory, optional or, for ODBC Driver 18, strict. Empty leaves the driver's default. "
        "A request that sets encrypt= must bring its own user and password.", true)
      ;
    // clang-format on

    bool metrics_enabled = false;
    int metrics_interval = kDefaultMetricsInterval;
    // clang-format off
    settings.alias().add_key_to_settings()
      .add_bool("metrics", sh::bool_key(&metrics_enabled, false),
        "PUBLISH METRICS",
        "Publish the `mssql` metrics - the engine counters check_mssql_counters reports (buffer cache hit ratio, page life expectancy, batch, "
        "compilation, lazy write, deadlock and lock wait rates, average latch wait) for the server configured here - to the agent's metrics "
        "consumers: /api/v2/metrics, /api/v2/openmetrics, the web UI and any metrics submitter. The core collects every module's "
        "metrics on every `metrics interval` under [/settings/core] whether or not anything reads them, so while this is on the module logs in "
        "with the connection configured here and reads sys.dm_os_performance_counters every `metrics interval` below, on a thread of its own, "
        "for as long as the agent runs; a server that cannot be read is retried less and less often, up to every 15 minutes. Needs VIEW SERVER "
        "STATE, as the check does. Nothing connects while this is off.")
      .add_int("metrics interval", sh::int_key(&metrics_interval, kDefaultMetricsInterval),
        "METRICS INTERVAL",
        "Seconds between two reads of the engine counters for the `mssql` metrics, while `metrics` is on. At least 10. A rate is the average over "
        "the interval between two reads. The metrics publish the last read; when reads fail they keep publishing it for up to three intervals, "
        "then only `mssql.up` (0) and `mssql.last_success_age`.", true)
      ;
    // clang-format on

    // clang-format off
    settings.alias().add_path_to_settings()
      ("targets", sh::fun_values_path([&fresh](const auto &key, const auto &value) { fresh.targets[key] = value; }),
        "SQL SERVER TARGETS", "Other SQL Servers the checks may connect to with the connection configured above, as <name> = <server> (host, "
        "host\\INSTANCE or host,port). A request selects one with target=<name>; the login - the configured SQL login, or Windows integrated "
        "authentication as the agent's account - driver and certificate settings are the ones configured above. A request that names a server= "
        "of its own instead has to bring its own user and password.",
        "SQL SERVER TARGET", "A server the configured login may connect to, selected with target=<name>.")
      ;
    // clang-format on

    bool facts_server = false;
    bool facts_databases = false;
    // clang-format off
    settings.alias().add_key_to_settings("facts")
      .add_bool(mssql_facts::id_server, sh::bool_key(&facts_server, false),
        "MSSQL SERVER FACTS",
        "Collect the server record of the `mssql` fact set: the instance name (the same value check_mssql calls `server_name`), the machine and "
        "instance it is, the version, patch level, update level and edition, the engine edition, the server collation, the authentication mode "
        "and whether it is clustered or has Always On enabled. Not its uptime: that is monitoring, and it lives in check_mssql. One connection "
        "and one SERVERPROPERTY query per facts round, made with the connection configured in this section's parent (Windows authentication, "
        "or the user and password): a facts round has no request to take them from. Nothing is collected while this is off.")
      .add_bool(mssql_facts::id_databases, sh::bool_key(&facts_databases, false),
        "MSSQL DATABASES FACTS",
        "Collect the `mssql.databases` fact set: one record per database the login may see, system databases included - its name (the record id, "
        "the same value check_mssql_databases calls `name`), its recovery model, collation, compatibility level, creation date and whether it is "
        "read-only. Not its state or size: those are monitoring, and they live in check_mssql_databases. One query of sys.databases per facts "
        "round, over the same connection as the server record. Nothing is collected while this is off.")
      ;
    // clang-format on

    // [/settings/mssql/metrics]: one section, the server's engine counters.
    nscapi::metrics_level::settings_values metrics_levels;
    // clang-format off
    settings.alias().add_key_to_settings("metrics")
      .add_string("default", sh::string_key(&metrics_levels.default_value, "full"), nscapi::metrics_level::default_key_title(),
        nscapi::metrics_level::default_key_description("none here: the engine counters describe the server as a whole, so summary publishes the same as full") +
        " Applies while `metrics` under [/settings/mssql] is on; the server is read at every level, off included, so to stop the reads turn "
        "`metrics` off.")
      .add_string("counters", sh::string_key(&metrics_levels.sections["counters"], ""),
        "ENGINE COUNTER METRICS",
        "Level for mssql.counters: the engine counters of the configured server (hit ratio, page life expectancy, batch, compilation, lazy "
        "write, deadlock and lock wait rates, latch wait). They describe the server as a whole and have no per-instance samples, so summary "
        "publishes the same as full. Empty (the default) inherits 'default'.")
      ;
    // clang-format on

    settings.register_all();
    settings.notify();
    defaults_.set(fresh);

    // Re-read on every load, a reload included, and swapped whole - before the
    // early return below, so turning `metrics` off and on again never leaves
    // an older level in force.
    std::vector<std::string> metrics_errors;
    metrics_levels_.set(nscapi::metrics_level::make_policy(metrics_levels, settings.alias().get_settings_path("metrics"), metrics_errors));
    for (const std::string &e : metrics_errors) NSC_LOG_ERROR(e);

    // Which parts of the set fetchFacts builds is configuration, so it is
    // re-read on every load, a reload included: the core drops a set a
    // producer stops returning, and that is what turning it off means.
    facts_server_.store(facts_server);
    facts_databases_.store(facts_databases);

    // Off (the default) or turned off by this reload: the old refresher, if any, is
    // stopped and none replaces it, so fetchMetrics publishes nothing and no
    // thread connects.
    if (!metrics_enabled) {
      stop_metrics();
      return true;
    }
    if (metrics_interval < kMinMetricsInterval) {
      NSC_LOG_ERROR("CheckMSSQL: `metrics interval` under [/settings/mssql] is " + std::to_string(metrics_interval) + "s; using the minimum, " +
                    std::to_string(kMinMetricsInterval) + "s");
      metrics_interval = kMinMetricsInterval;
    }
    // A reload replaces the refresher rather than re-tuning it: the new one
    // starts on the next fetchMetrics with the new interval and an empty
    // sampler, so no rate is computed across two different servers. The old
    // one is stopped outside the lock: fetchMetrics only ever holds it for a
    // pointer copy.
    const std::shared_ptr<mssql_metrics::sampler> state = std::make_shared<mssql_metrics::sampler>();
    auto next = std::make_shared<mssql_metrics_refresher>(
        std::chrono::seconds(metrics_interval),
        [this, state](mssql_metrics_refresher::snapshot &out, std::string &error) { return sample_for_metrics(*state, out, error); }, NSC_THREAD_REPORTER,
        [](const bool problem, const std::string &message) {
          if (problem) {
            NSC_LOG_ERROR(message);
          } else {
            NSC_LOG_MESSAGE(message);
          }
        });
    std::shared_ptr<mssql_metrics_refresher> old;
    {
      std::lock_guard<std::mutex> guard(metrics_mutex_);
      old.swap(metrics_);
      metrics_ = next;
    }
    if (old) old->stop();
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("loading: ", e);
    return false;
  } catch (...) {
    NSC_LOG_ERROR_EX("loading: ");
    return false;
  }
  return true;
}

bool CheckMSSQL::unloadModule() {
  stop_metrics();
  return true;
}

std::shared_ptr<mssql_metrics_refresher> CheckMSSQL::metrics_refresher() {
  std::lock_guard<std::mutex> guard(metrics_mutex_);
  return metrics_;
}

void CheckMSSQL::stop_metrics() {
  std::shared_ptr<mssql_metrics_refresher> old;
  {
    std::lock_guard<std::mutex> guard(metrics_mutex_);
    old.swap(metrics_);
  }
  if (old) old->stop();
}

// One read, on the refresher's thread, over the configured connection read
// afresh every time - a metrics round has no request to take a server= or a
// user= from, as a facts round has none. A failure is worded as the checks
// word theirs.
bool CheckMSSQL::sample_for_metrics(mssql_metrics::sampler &state, mssql_metrics_refresher::snapshot &out, std::string &error) {
  mssql_odbc::connection_info info = *defaults_.get();
  const int login_timeout = bounded_timeout(info.login_timeout, kMaxMetricsLoginTimeout);
  const int query_timeout = bounded_timeout(info.query_timeout, kMaxMetricsQueryTimeout);
  // Said with the failure when a setting was overridden: the operator who
  // raised `query timeout` would otherwise look for the limit in SQL Server.
  const bool bounded = login_timeout != info.login_timeout || query_timeout != info.query_timeout;
  info.login_timeout = login_timeout;
  info.query_timeout = query_timeout;
  bool ok = false;
  mssql_options::run_with_session(
      info,
      [&error, bounded, login_timeout, query_timeout](const std::string &message) {
        error = message;
        if (bounded) {
          error += " (a metrics read waits at most " + std::to_string(login_timeout) + "s for the login and " + std::to_string(query_timeout) +
                   "s for the query, whatever `timeout` and `query timeout` are set to)";
        }
      },
      [&](mssql_odbc::session &session) {
        const check_mssql_counters_command::counter_sample sample = check_mssql_counters_command::read_sample(session);
        if (sample.empty()) {
          error = "No performance counters found in sys.dm_os_performance_counters";
          return;
        }
        out = state.next(sample, std::chrono::steady_clock::now());
        ok = true;
      });
  return ok;
}

// The core's one metrics thread calls this for every module on every metrics
// interval, whether or not anything reads the result: it takes the last
// sample and never waits on SQL Server. With `metrics` off there is no
// refresher and nothing is published. The first call starts the refresher,
// so before its first read has finished nothing is published (not even `up`,
// which would claim a failure that has not happened) - unless that read is
// still not done after the stale window, which is a failure.
void CheckMSSQL::fetchMetrics(PB::Metrics::MetricsMessage::Response *response) {
  const std::shared_ptr<mssql_metrics_refresher> refresher = metrics_refresher();
  if (!refresher) return;
  refresher->ensure_started();
  // Two failed reads in a row are tolerated without a gap in the series; a
  // third means the numbers no longer describe the server, so they go and
  // only `up` (0) and the age remain. The same window turns `up` to 0 when
  // reads stop finishing at all (a hung read, a dead thread).
  const std::chrono::seconds stale_after = refresher->interval() * kStaleAfterIntervals;
  // Held until publish() is done: the publication points into the status's
  // snapshot, and this copy is what keeps that snapshot alive when the
  // refresher finishes its next read and replaces its own.
  const mssql_metrics_refresher::status status = refresher->get();
  const mssql_metrics::publication what = mssql_metrics_refresher::publication_of(status, std::chrono::steady_clock::now(), stale_after);
  // The level only decides what is published: the sampling above goes on at off.
  if (!what.silent) mssql_metrics::publish(what, response, *metrics_levels_.get());
}

void CheckMSSQL::fetchFacts(const nscapi::facts::request &request, nscapi::facts::response &response) {
  mssql_facts::selection what;
  what.server = facts_server_.load();
  what.databases = facts_databases_.load();
  if (!what.any()) return;

  // The startup round runs on the boot thread, and every producer after this
  // one in the round waits for it. A stopped instance, or a host that drops
  // the packets, holds the service start for the full login timeout - so, as
  // CheckHyperV does, the set is claimed at startup and collected on the
  // first scheduled, reload or manual round, which run on their own threads.
  if (request.reason() == "startup") {
    response.error(mssql_facts::set_mssql,
                   "Not collected during startup: the SQL Server instance is read on the first scheduled round, or now with a manual refresh");
    return;
  }

  // Every other round, whatever its reason: databases are created and
  // dropped and instances patched under a running agent, and a round costs
  // one connection and at most two queries. The connection is the configured
  // one - a facts round has no request to take a server= or a user= from -
  // and a failure is worded as the checks word theirs, named against the set
  // rather than failing the round: the core keeps the databases it already
  // holds and reports why they are stale, so an instance that is down for a
  // minute never blanks the inventory.
  const std::shared_ptr<const mssql_odbc::connection_info> info = defaults_.get();
  mssql_options::run_with_session(
      *info, [&response](const std::string &message) { response.error(mssql_facts::set_mssql, message); },
      [&](mssql_odbc::session &session) {
        const mssql_facts::snapshot snap = mssql_facts::gather(what, [&session](const std::string &sql) { return session.execute(sql); });
        mssql_facts::publish(what, snap, std::time(nullptr), response);
      });
}

void CheckMSSQL::fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response) {
  if (request.probe() == "mssql.instances") {
    // What is installed here, from the registry: no connection and no login,
    // so it answers before the module is configured at all.
    mssql_instances::describe(mssql_instances::installed(), response);
  } else if (request.probe() == "mssql.databases") {
    // The configured connection only: a probe takes no server= or user=, so
    // it reads what the checks reach without overriding anything, and a
    // failure is the checks' own wording.
    const std::shared_ptr<const mssql_odbc::connection_info> info = defaults_.get();
    mssql_facts::selection what;
    what.databases = true;
    mssql_options::run_with_session(
        *info, [&response](const std::string &message) { response.failed(message); },
        [&](mssql_odbc::session &session) {
          mssql_facts::describe_databases(mssql_facts::gather(what, [&session](const std::string &sql) { return session.execute(sql); }).databases,
                                          response);
        });
  }
}

void CheckMSSQL::check_mssql(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_query(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_query_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_databases(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_databases_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_backup(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_backup_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_jobs(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_jobs_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_sessions(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_sessions_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_blocking(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_blocking_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_counters(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_counters_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_availability_groups(const PB::Commands::QueryRequestMessage::Request &request,
                                                 PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_availability_groups_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_waits(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_waits_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_tempdb(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_tempdb_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_integrity(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_integrity_command::check(*defaults_.get(), request, response);
}

void CheckMSSQL::check_mssql_transactions(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mssql_transactions_command::check(*defaults_.get(), request, response);
}
