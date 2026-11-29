// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckMSSQL.h"

#include <ctime>
#include <nscapi/macros.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <str/utf8.hpp>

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
#include "mssql_options.hpp"

namespace sh = nscapi::settings_helper;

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
        "certificate the agent trusts, so a host impersonating the server cannot collect the login. A request cannot turn this on when it is off "
        "unless `allow host override` is set.", true)
      .add_string("encrypt", sh::string_key(&fresh.encrypt, ""),
        "ENCRYPT",
        "Connection encryption (Encrypt=; modern ODBC drivers only): yes, no, mandatory, optional or, for ODBC Driver 18, strict. Empty leaves the driver's default. "
        "A request cannot change this unless `allow host override` is set.", true)
      .add_bool("allow host override", sh::bool_key(&fresh.allow_host_override, false),
        "ALLOW HOST OVERRIDE",
        "Let a check request (REST, NRPE arguments or `nscp client`) connect with the credentials configured here - the user and password, or, "
        "with none, Windows integrated authentication as the account the agent runs as - to a destination the request names. Off by default: "
        "when a request changes `server`, `driver`, `connection-string`, `encrypt` or turns `trust-cert` on, and does not bring its own `user` "
        "and `password`, the check is refused, since otherwise anyone able to run the module's checks could have the agent authenticate to a "
        "host of their choosing (and relay the machine account's NTLM authentication). A request that supplies its own SQL login, and one that "
        "changes none of those, is unaffected; a request-supplied `connection-string` always needs this, since it can select integrated "
        "authentication itself.", true)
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

    settings.register_all();
    settings.notify();
    defaults_.set(fresh);

    // Which parts of the set fetchFacts builds is configuration, so it is
    // re-read on every load, a reload included: the core drops a set a
    // producer stops returning, and that is what turning it off means.
    facts_server_.store(facts_server);
    facts_databases_.store(facts_databases);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("loading: ", e);
    return false;
  } catch (...) {
    NSC_LOG_ERROR_EX("loading: ");
    return false;
  }
  return true;
}

bool CheckMSSQL::unloadModule() { return true; }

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
