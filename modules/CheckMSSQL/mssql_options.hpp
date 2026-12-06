// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/program_options.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <string>

#include "odbc_query.hpp"

namespace mssql_options {

// Shared connection options for all CheckMSSQL commands. `info` arrives
// pre-populated with the module's /settings/mssql defaults, so options only
// override what the user passes explicitly.
//
// target= picks a server from [/settings/mssql/targets], which the configured
// login may go to. The destination options (server, driver, encrypt,
// trust-cert) record that
// the request named them, which puts the request in inline mode: it must then
// bring its own user= and password= (see mssql_odbc::resolve_request_mode()).
// They deliberately have no default_value, which boost would report as named.
// `connection-string` is not a request option at all: a connection string
// picks its own authentication (Trusted_Connection=yes included), so it is
// configured only in /settings/mssql. Because parse_options() rejects any
// option not registered here, a request that sends one gets "Invalid command
// line".
inline void add_connection_options(boost::program_options::options_description &desc, mssql_odbc::connection_info &info) {
  namespace po = boost::program_options;
  const auto named = [&info](const char *option) { return [&info, option](const auto &) { info.inline_options.push_back(option); }; };
  // clang-format off
  desc.add_options()
    ("target", po::value<std::string>(&info.target)->notifier([&info](const std::string &) { info.target_named = true; }),
      "A server listed in [/settings/mssql/targets] to connect to with the configured login, instead of the configured server.")
    ("server", po::value<std::string>(&info.server)->notifier(named("server")),
      "SQL Server to connect to: host, host\\INSTANCE or host,port, over TCP (default: the server configured in /settings/mssql). Naming it requires user and password; for another server with the configured login, use target=.")
    ("database", po::value<std::string>(&info.database), "Database (initial catalog) to connect to (default: the login's default database).")
    ("user", po::value<std::string>(&info.user)->notifier([&info](const std::string &) { info.user_from_request = true; }),
      "SQL login to authenticate with, instead of the configured one; must not be empty. Required with server, driver, encrypt or trust-cert.")
    ("password", po::value<std::string>(&info.password)->notifier([&info](const std::string &) { info.password_from_request = true; }),
      "Password for the SQL login.")
    ("driver", po::value<std::string>(&info.driver)->notifier(named("driver")),
      "ODBC driver to use (default: the configured one, else the newest installed SQL Server driver). Naming it requires user and password.")
    ("timeout", po::value<int>(&info.login_timeout)->default_value(info.login_timeout), "Connection (login) timeout in seconds.")
    ("query-timeout", po::value<int>(&info.query_timeout)->default_value(info.query_timeout), "Query timeout in seconds.")
    ("trust-cert", po::value<bool>(&info.trust_server_cert)->implicit_value(true)->notifier(named("trust-cert")),
      "Trust the server certificate without validating it (TrustServerCertificate=yes, modern ODBC drivers only; default: the configured trust server certificate). Naming it requires user and password.")
    ("encrypt", po::value<std::string>(&info.encrypt)->notifier(named("encrypt")),
      "Connection encryption: yes, no, mandatory, optional or strict (ODBC Driver 11 and newer; strict needs 18). Naming it requires user and password.")
    ;
  // clang-format on
}

// set_response_bad appends, so a failure raised after post_process() has
// already written the result line would produce a garbled two-line UNKNOWN.
// Drop anything already rendered so the error is the only thing reported.
inline void fail(PB::Commands::QueryResponseMessage::Response *response, const std::string &message) {
  response->clear_lines();
  nscapi::protobuf::functions::set_response_bad(*response, message);
}

// Connect and run `body(session)` with the module's stable error contract,
// reporting a failure through `report(message)`: connect failures become
// "Failed to connect to SQL Server '<server>': ...", query failures "Query
// failed: ..." and anything else raised while running the body "Check
// failed: ...". The wording is the contract - the integration tests match on
// it - so a check and the facts producer both get it from here and only
// differ in where the message goes.
template <class TReport, class TBody>
void run_with_session(const mssql_odbc::connection_info &info, TReport report, TBody body) {
  try {
    mssql_odbc::session session(info);
    try {
      session.connect();
    } catch (const mssql_odbc::odbc_exception &e) {
      return report("Failed to connect to SQL Server '" + info.server + "': " + e.reason());
    }
    try {
      body(session);
    } catch (const mssql_odbc::odbc_exception &e) {
      return report("Query failed: " + e.reason());
    } catch (const std::exception &e) {
      // The connection succeeded, so this is a rendering/threshold failure, not
      // a connect failure; label it accordingly instead of misdirecting the
      // operator to the network.
      return report(std::string("Check failed: ") + e.what());
    }
  } catch (const std::exception &e) {
    // Only session construction (handle allocation) can reach here.
    return report(std::string("Failed to connect to SQL Server: ") + e.what());
  }
}

// The same, for a check: a failure becomes the response's UNKNOWN line.
// `info` is the configured defaults with the request's options applied; the
// request's connection mode is resolved here, before anything is contacted.
template <class TBody>
void with_session(mssql_odbc::connection_info info, PB::Commands::QueryResponseMessage::Response *response, TBody body) {
  // The mode first (it decides whether a configured connection string stays
  // in charge), then the values that will be emitted: one that can inject
  // connection-string attributes would otherwise turn a request's own login
  // into integrated authentication as the agent's account.
  std::string refused = mssql_odbc::resolve_request_mode(info);
  if (refused.empty()) refused = mssql_odbc::connection_option_error(info);
  if (!refused.empty()) return fail(response, refused);
  run_with_session(info, [response](const std::string &message) { fail(response, message); }, body);
}

}  // namespace mssql_options
