// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/program_options.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <string>

#include "mysql_client.hpp"

namespace mysql_options {

// Shared connection options for all CheckMySQL commands. `info` arrives
// pre-populated with the module's /settings/mysql defaults, so options only
// override what the user passes explicitly.
//
// Three connection parameters are deliberately NOT here, and are settable only
// through /settings/mysql (nsclient.ini, admin-only on the modern layout):
//
//   plugin-dir    - the directory libmariadb LoadLibrary/dlopen's client auth
//                   plugins from during connect (MySQL 8's caching_sha2_password
//                   is one). A per-request value is arbitrary code execution as
//                   the service account: `plugin-dir=\\attacker\share` loads and
//                   runs a DLL off an SMB share inside the (LocalSystem) agent.
//   socket        - a Windows named pipe can be a UNC path (\\host\pipe\x),
//                   making the service authenticate outbound over SMB - the
//                   credential-relay variant of the same problem.
//   defaults-file - an arbitrary file the connector reads as the service
//                   account (credential disclosure).
//
// None of the three is per-target the way host/port/database are; they are
// deployment properties. Because parse_options() rejects any option not
// registered here (boost throws unknown_option), leaving them out means a REST
// caller who sends plugin-dir=... gets "Invalid command line", not a silent
// load - the allowlist is the option table itself. See the CheckDocker
// is_local_docker_endpoint() guard for the same UNC/SMB reasoning.
//
// host, port and tls record that the request named them, which puts the
// request in inline mode: it must then bring its own user= and password=
// (see mysql_client::resolve_request_mode()). They deliberately have no
// default_value, which boost would report as named.
inline void add_connection_options(boost::program_options::options_description &desc, mysql_client::connection_info &info) {
  namespace po = boost::program_options;
  const auto named = [&info](const char *option) { return [&info, option](const auto &) { info.inline_options.push_back(option); }; };
  // clang-format off
  desc.add_options()
    ("target", po::value<std::string>(&info.target)->notifier([&info](const std::string &) { info.target_named = true; }),
      "A server listed in [/settings/mysql/targets] to connect to with the configured credentials, instead of the configured server.")
    ("host", po::value<std::string>(&info.host)->notifier(named("host")),
      "MySQL/MariaDB server to connect to (default: the one configured in /settings/mysql). Naming it requires user and password; for another server with the configured credentials, use target=.")
    ("port", po::value<int>(&info.port)->notifier(named("port")),
      "TCP port of the server (default: the configured port). Naming it requires user and password.")
    ("database", po::value<std::string>(&info.database), "Default database (schema) to connect to.")
    ("user", po::value<std::string>(&info.user)->notifier([&info](const std::string &) { info.user_from_request = true; }),
      "User to authenticate with. Without host, port or tls it logs in to the configured server; with any of them it is required.")
    ("password", po::value<std::string>(&info.password)->notifier([&info](const std::string &) { info.password_from_request = true; }),
      "Password to authenticate with.")
    ("tls", po::value<bool>(&info.tls)->implicit_value(true)->notifier(named("tls")),
      "Require TLS on the connection (default: the configured tls). Naming it requires user and password.")
    ("timeout", po::value<int>(&info.connect_timeout)->default_value(info.connect_timeout), "Connection timeout in seconds.")
    ("query-timeout", po::value<int>(&info.query_timeout)->default_value(info.query_timeout), "Query (read/write) timeout in seconds.")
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

// Connect via the factory and run `body(runner)` with the module's stable
// error contract, reporting a failure through `report(message)`: connect
// failures become "Failed to connect to MySQL server '<target>': ...", query
// failures "Query failed: ..." and anything else raised while running the
// body "Check failed: ...". The wording is the contract - the integration
// tests match on it - so a check and the facts producer both get it from
// here and only differ in where the message goes.
template <class TReport, class TBody>
void run_with_runner(const mysql_client::session_factory &factory, const mysql_client::connection_info &info, TReport report, TBody body) {
  try {
    mysql_client::query_runner run;
    try {
      run = factory(info);
    } catch (const mysql_client::mysql_exception &e) {
      return report("Failed to connect to MySQL server '" + info.display_target() + "': " + e.reason());
    }
    try {
      body(run);
    } catch (const mysql_client::mysql_exception &e) {
      return report("Query failed: " + e.reason());
    } catch (const std::exception &e) {
      // The connection succeeded, so this is a rendering/threshold failure,
      // not a connect failure; label it accordingly instead of misdirecting
      // the operator to the network.
      return report(std::string("Check failed: ") + e.what());
    }
  } catch (const std::exception &e) {
    // Only factory/session construction can reach here.
    return report(std::string("Failed to connect to MySQL server: ") + e.what());
  }
}

// The same, for a check: a failure becomes the response's UNKNOWN line.
// `info` is the configured defaults with the request's options applied; the
// request's connection mode is resolved here, before the factory is asked to
// connect.
template <class TBody>
void with_runner(const mysql_client::session_factory &factory, mysql_client::connection_info info, PB::Commands::QueryResponseMessage::Response *response,
                 TBody body) {
  const std::string refused = mysql_client::resolve_request_mode(info);
  if (!refused.empty()) return fail(response, refused);
  run_with_runner(factory, info, [response](const std::string &message) { fail(response, message); }, body);
}

}  // namespace mysql_options
