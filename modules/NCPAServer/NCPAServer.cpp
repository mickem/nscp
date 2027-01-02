// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "NCPAServer.h"

#include <algorithm>
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/join.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/program_options.hpp>
#include <boost/thread/thread.hpp>
#include <cctype>
#include <list>
#include <net/connection_log_throttle.hpp>
#include <net/socket/allowed_hosts.hpp>
#include <net/socket/socket_helpers.hpp>
#include <net/web_server_logger.hpp>
#include <net/web_server_tls.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/settings_functions.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <nscp/password_hash.hpp>
#include <set>
#include <sstream>
#include <str/utf8.hpp>
#include <str/utils.hpp>
#include <str/xtos.hpp>
#include <vector>

#include "ncpa_controller.hpp"
#include "ncpa_nodes.hpp"
#include "ncpa_sources.hpp"

namespace sh = nscapi::settings_helper;

namespace {
const char *const kDefaultPort = "5693";
const char *const kSettingsPath = "/settings/NCPA/server";
// What a stock NCPA agent ships in ncpa.cfg (`default_units = Gi`), so a
// check written against one reads the same here.
const char *const kDefaultUnits = "Gi";
// The modules whose checks the built-in tree is answered by (modules/
// CheckSystemUnix registers under the same name off Windows), and where the
// system module's fact sets are switched on: system/* reads the `os` set.
const char *const kSystemModule = "CheckSystem";
const char *const kUsersModule = "CheckSecurity";
// check_drivesize, which answers disk.
const char *const kDiskModule = "CheckDisk";
#ifdef WIN32
const char *const kSystemPath = "/settings/system/windows";
const char *const kSystemFactsPath = "/settings/system/windows/facts";
#else
const char *const kSystemFactsPath = "/settings/system/unix/facts";
#endif
const char *const kDiskFactsPath = "/settings/disk/facts";

// `--web-user`: a WEBServer user whose password is the NCPA token, with a role
// of the same name. A monitoring server that polls the agent over NCPA already
// holds the token, so it can use the REST API without a second secret.
const char *const kWebModule = "WEBServer";
const char *const kWebServerPath = "/settings/WEB/server";
const char *const kWebDisableAdmin = "disable admin user";
const char *const kWebRolesPath = "/settings/WEB/server/roles";
const char *const kWebUsersSection = "/settings/WEB/server/users";
const char *const kWebUsersPath = "/settings/WEB/server/users/";
// What the token already allows over NCPA - run checks without arguments -
// plus reading the agent's state. settings.get answers with the secrets
// masked. Never settings.put: it writes any key, users and roles included, so
// a role holding it is an administrator whatever else it lacks. Nor
// discovery.run: its probes are for administrators (only the built-in `full`
// role holds it), so it waits for the level below.
const char *const kWebGrantsRead =
    "public,login.get,info.get,info.get.version,modules.list,modules.get,settings.get,logs.list,queries.list,queries.get,"
    "queries.execute.noargs,aliases.list";
// `--web-allow-changes`: also run checks with arguments, load, unload, enable
// and disable modules, save what that changed, and run the discovery probes
// that say which modules are worth enabling.
const char *const kWebGrantsChanges = "queries.execute,modules,modules.load,modules.unload,modules.enable,modules.disable,settings.save,discovery.run";

// The name becomes a settings path segment (/settings/WEB/server/users/<name>)
// and a role name, so it is held to letters, digits, '-', '_' and '.'.
bool valid_web_user(const std::string &name) {
  if (name.empty() || name.size() > 64) return false;
  for (const char c : name) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_' && c != '.') return false;
  }
  return true;
}

// The names WEBServer gives a meaning of its own: its administrator, the role
// of callers who are not logged in, and the roles it seeds. A `--web-user` of
// one of these names would rewrite that role's grants for everyone holding it.
bool reserved_web_name(const std::string &name) {
  const std::string lower = boost::algorithm::to_lower_copy(name);
  for (const char *reserved : {"admin", "anonymous", "legacy", "full", "client", "monitoring", "restricted", "metrics"}) {
    if (lower == reserved) return true;
  }
  return false;
}

// Whether a role's grants are one of the two sets `install --web-user` writes,
// in any order.
bool install_wrote_grants(const std::string &grants) {
  const auto as_set = [](const std::string &list) {
    std::set<std::string> ret;
    for (const std::string &grant : str::utils::split_lst(list, ",")) {
      const std::string trimmed = boost::algorithm::trim_copy(grant);
      if (!trimmed.empty()) ret.insert(trimmed);
    }
    return ret;
  };
  const std::set<std::string> have = as_set(grants);
  return have == as_set(kWebGrantsRead) || have == as_set(std::string(kWebGrantsRead) + "," + kWebGrantsChanges);
}
}  // namespace

NCPAServer::NCPAServer() : auth_(std::make_shared<ncpa_auth_state>()), tree_(std::make_shared<ncpa_tree_state>()) {}
NCPAServer::~NCPAServer() {
  try {
    stop_server();
    // A server released from one of its own threads is freed on a thread of
    // its own, which runs this module's controller destructor: the module's
    // code has to stay loaded until it is done.
    for (const auto &thread : retired_) {
      if (thread && thread->joinable() && thread->get_id() != boost::this_thread::get_id()) thread->join();
    }
  } catch (...) {
    // A destructor must not throw; unloadModule has normally stopped it already.
  }
}

void NCPAServer::stop_server() {
  // Safe from any thread, a request thread of this very server included: the
  // last reference is then dropped on a thread of its own, kept here until
  // the destructor can wait for it.
  // There is one only when a server is released from its own thread, the
  // rare backstop path, so the list is not pruned before then.
  if (auto releaser = Mongoose::stop_and_release(server_, NSC_THREAD_REPORTER)) retired_.push_back(releaser);
}

bool NCPAServer::loadModuleEx(std::string alias, const NSCAPI::moduleLoadMode mode) {
  // A settings reload re-enters here on the live module. The listener owns a
  // controller built from the previous settings, so it is stopped and a new
  // one started below rather than reconfigured in place.
  try {
    stop_server();
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("NCPA: failed to stop the running listener: " + utf8::utf8_from_native(e.what()));
    return false;
  } catch (...) {
    NSC_LOG_ERROR("NCPA: failed to stop the running listener");
    return false;
  }

  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
  settings.set_alias("NCPA", std::move(alias), "server");

  ncpa_config config;
  std::string allowed_hosts;
  bool cache_allowed_hosts = true;
  std::string bind_to;
  std::string port;
  std::string plugins;
  std::string certificate;
  std::string key;
  std::string tls_version;
  std::string allowed_ciphers;
  bool allow_insecure = false;
  int threads = 10;
  bool log_errors = true;
  bool log_info = false;
  bool log_debug = false;

  // clang-format off
  settings.alias().add_path_to_settings()
    ("NCPA server", "Section for the NCPA (NCPAServer) protocol: the Nagios NCPA HTTP API, polled with check_ncpa.py and the Nagios XI NCPA wizard.")
    ("log", "Log configuration", "Configure which messages from the NCPA listener are logged.")
  ;
  // clang-format on
  settings.alias()
      .add_key_to_settings()
      .add_string("port", sh::string_key(&port, kDefaultPort), "PORT NUMBER", "Port to listen on. 5693 is the port check_ncpa.py and the XI wizard default to.")
      .add_password("token", sh::string_key(&config.token, ""), "TOKEN",
                    "The NCPA token (NCPA's `community_string`), passed by check_ncpa.py as -t. There is no default: until one is set every request is "
                    "refused. Set it with `nscp ncpa token --set <token>`, which stores a hash (`pbkdf2-sha256$...`) rather than the token itself, so "
                    "reading the configuration does not give the token away. A clear-text value written by hand works too (compared in constant "
                    "time) and is never logged. The agent verifies either form.")
      .add_password("backup token", sh::string_key(&config.backup_token, ""), "BACKUP TOKEN",
                    "A second accepted token (NCPA's `backup_community_string`), so the token can be rotated without a window where pollers fail. "
                    "Empty (the default) accepts only `token`. Stored hashed by `nscp ncpa token --set <token> --backup`, or written in clear.")
      .add_bool("allow arguments", sh::bool_key(&config.allow_arguments, false), "ALLOW ARGUMENTS",
                "Whether a request to the plugins node may carry arguments - path segments after the query name (check_ncpa -a) or `args=` "
                "parameters. False (the default) runs only the commands the agent defines, exactly as the NRPE server's `allow arguments`; define an "
                "alias to give a check fixed arguments.")
      .add_string("plugins", sh::string_key(&plugins, "any"), "EXPOSED PLUGINS",
                  "Which queries the plugins node exposes: `any` (every registered query - checks, aliases and external scripts), `scripts` (only "
                  "the commands CheckExternalScripts registers) or a comma-separated list of query names. A query that is not exposed answers "
                  "exactly like one that does not exist.")
      .add_string("default units", sh::string_key(&config.default_units, kDefaultUnits), "DEFAULT UNITS",
                  "The `units` a request to the built-in tree gets when it names none (NCPA's `[general] default_units`): k, Ki, M, Mi, G, Gi, T or Ti, "
                  "scaling byte values such as memory/virtual. The default, Gi, is what a stock NCPA agent ships with. B reports whole bytes. "
                  "check_ncpa.py -u overrides it per check; the plugins node is not affected.")
      .add_bool("expose version", sh::bool_key(&config.tree.expose_version, true), "EXPOSE VERSION",
                "Whether system/agent_version reports the NSClient++ version. False answers `hidden`; the node stays, since the Nagios XI wizard "
                "reads it.")
      .add_int("auth rate limit max failures", sh::int_key(&config.auth_max_failures, auth_rate_limiter::kDefaultMaxFailures), "AUTH RATE LIMIT (FAILURES)",
               "How many consecutive wrong tokens from one address block it. Default 10; 0 disables the limiter.")
      .add_int("auth rate limit block seconds", sh::int_key(&config.auth_block_seconds, auth_rate_limiter::kDefaultBlockSeconds),
               "AUTH RATE LIMIT (BLOCK SECONDS)",
               "How long a blocked address stays blocked. Default 60 s, doubling for an address that keeps guessing at machine speed, up to an "
               "hour - the same limiter the WEB server uses.")
      .add_int("threads", sh::int_key(&threads, 10), "WORKER THREADS",
               "How many requests are answered at the same time. A check blocks the thread answering it until it returns, so a slow external "
               "script only delays the polls behind it once all threads are busy. Default 10.")
      .add_bool("allow insecure", sh::bool_key(&allow_insecure, false), "ALLOW INSECURE (CLEARTEXT HTTP)",
                "When false (the default) the listener refuses to start without a TLS certificate, rather than serve the token in clear. True "
                "covers a *missing* certificate only, as on the WEB server: a certificate that is there but does not load (no key, a key for "
                "another certificate, an unreadable file) stops the listener whatever this says, since serving in clear would turn a broken "
                "file into a leaked token. A missing default certificate is generated, so it never counts as missing: to serve plain HTTP - "
                "behind a TLS-terminating proxy, or on loopback - set `certificate` to empty as well as this to true. Note that check_ncpa.py "
                "always connects with https.");
  settings.alias()
      .add_key_to_settings()
      .add_string("certificate", sh::path_key(&certificate, "${certificate-path}/certificate.pem"), "TLS CERTIFICATE",
                  "The certificate the listener serves. The default is the same file the WEB server uses, so one certificate serves both; a default "
                  "one is generated when it is missing. check_ncpa.py only verifies it when run with -s.")
      .add_string("certificate key", sh::path_key(&key), "TLS PRIVATE KEY", "The private key for the certificate if it is not in the same file.")
      .add_string("tls version", sh::string_key(&tls_version, net::kDefaultWebTlsVersion), "TLS VERSION",
                  "Which TLS versions the listener negotiates, in the same vocabulary as the WEB server: an exact version (1.0, 1.1, 1.2, 1.3), a "
                  "trailing + for that version or later, or `any`. Honoured on builds using the beast web backend (all Linux packages).")
      .add_string("allowed ciphers", sh::string_key(&allowed_ciphers), "ALLOWED CIPHERS",
                  "OpenSSL cipher list the listener is restricted to. Empty (the default) leaves the library's own selection in place.");
  settings.alias()
      .add_key_to_settings("log")
      .add_bool("error", sh::bool_key(&log_errors, true), "LOG ERRORS", "Log errors from the HTTP listener.")
      .add_bool("info", sh::bool_key(&log_info, false), "LOG INFO", "Log informational messages from the HTTP listener.")
      .add_bool("debug", sh::bool_key(&log_debug, false), "LOG DEBUG", "Log debug messages from the HTTP listener.");
  settings.alias()
      .add_parent("/settings/default")
      .add_key_to_settings()
      // Same key, title and text as the other servers register under
      // /settings/default: they share one entry in the reference.
      .add_string("bind to", sh::string_key(&bind_to), "BIND TO ADDRESS",
                  "Allows you to bind server to a specific local address. This has to be a dotted ip address not a host name. Leaving this blank will bind "
                  "to all available IP addresses.")
      .add_string("allowed hosts", sh::string_key(&allowed_hosts, "127.0.0.1"), "Allowed hosts",
                  "A comma separated list of allowed hosts. You can use a /N prefix length (10.0.0.0/24) or * (10.0.0.*) to create ranges.")
      .add_bool("cache allowed hosts", sh::bool_key(&cache_allowed_hosts, true), "Cache list of allowed hosts",
                "If host names (DNS entries) should be cached, improves speed and security somewhat but won't allow you to have dynamic IPs for your "
                "Nagios server.");

  settings.register_all();
  settings.notify();

  if (mode != NSCAPI::normalStart && mode != NSCAPI::reloadStart) return true;

  {
    std::string error;
    if (!ncpa::plugin_policy::parse(plugins, config.plugins, error)) {
      NSC_LOG_ERROR("NCPA: " + error + ". The NCPA listener has NOT been started.");
      return true;
    }
  }
  // The core's string is "<version> <build date>"; NCPA answers the bare
  // version, which is what the Nagios XI wizard compares.
  const std::string version = get_core()->getApplicationVersionString();
  config.tree.agent_version = version.substr(0, version.find(' '));
  if (config.token.empty()) {
    // Started anyway, so the port answers and the log line below is what a
    // failing poller leads the operator to.
    NSC_LOG_ERROR("NCPA: no token is configured under /settings/NCPA/server: every request will be refused until one is set.");
  }

  // `bind to` limits the listener to one local address, as on the other
  // servers; empty means every interface. An IPv6 address goes in brackets.
  boost::algorithm::trim(bind_to);
  const std::string bind = bind_to.empty() ? "0.0.0.0:" + port : bind_to.find(':') != std::string::npos ? "[" + bind_to + "]:" + port : bind_to + ":" + port;

  try {
    // Inside the try: both touch the file system, and a certificate folder
    // that cannot be read throws. Escaping loadModuleEx, that had the plugin
    // manager unload the module for good, so no reload could bring it back.
    std::list<std::string> errors;
    socket_helpers::validate_certificate(certificate, errors);
    socket_helpers::check_certificate_expiry(certificate, errors);
    NSC_LOG_ERROR_LISTS(errors);
    boost::system::error_code probe;  // an untraversable parent reads as missing instead of failing the load
    const bool cert_missing = !boost::filesystem::is_regular_file(certificate, probe);

    Mongoose::WebLoggerPtr logger(new net::web_server_logger(log_errors, log_info, log_debug, "NCPA: "));
    server_.reset(Mongoose::Server::make_server(logger));
    net::apply_tls_options(*server_, tls_version, allowed_ciphers);
    // Both backends serve TLS exactly when a certificate *loaded*, so the file
    // existing is not enough: a missing key or an unreadable file would leave
    // the listener on plain HTTP. What decides is whether setSsl() succeeded.
    //
    // `allow insecure` covers a missing certificate only, as on the WEB
    // server. A certificate that is there but does not load is a broken file,
    // and a broken file must not turn into a cleartext listener - an operator
    // who set the flag for a proxied setup would otherwise find the token on
    // the wire the day the certificate was damaged.
    bool tls = false;
    if (!cert_missing) {
      tls = server_->setSsl(certificate, key);
      if (!tls) {
        NSC_LOG_ERROR("NCPA: the certificate at '" + certificate +
                      "' (or its key) could not be loaded: refusing to start the NCPA listener in cleartext HTTP, which would send the token in clear. "
                      "Fix the certificate, or remove it and set 'allow insecure = true' under /settings/NCPA/server to serve plain HTTP on purpose "
                      "('allow insecure' covers a missing certificate only). The NCPA listener has NOT been started.");
        server_.reset();
        return true;
      }
    } else if (!allow_insecure) {
      const std::string why = certificate.empty() ? std::string("no certificate is configured") : "no certificate at '" + certificate + "'";
      NSC_LOG_ERROR("NCPA: " + why +
                    ": refusing to start the NCPA listener in cleartext HTTP, which would send the token in clear. Configure a "
                    "certificate, or set 'allow insecure = true' under /settings/NCPA/server. The NCPA listener has NOT been started.");
      server_.reset();
      return true;
    } else {
      const std::string why = certificate.empty() ? std::string("no certificate is configured") : "no certificate at '" + certificate + "'";
      NSC_LOG_ERROR("NCPA: " + why + " and 'allow insecure = true' is set: serving UNENCRYPTED HTTP on port " + port + ". The token travels in clear.");
    }
    // `allowed hosts` decides who may connect at all, so it is applied as a
    // connection is accepted - before the TLS handshake, before a worker is
    // spent on it, and whatever the request turns out to be. The same check
    // as the other socket servers: names resolved here, and again on every
    // connection with `cache allowed hosts = false`.
    auto hosts = std::make_shared<socket_helpers::allowed_hosts_manager>();
    hosts->cached = cache_allowed_hosts;
    // Where the list is read from, so a rejection can say where to fix it.
    hosts->set_settings_path(settings.alias().get_settings_path(""));
    hosts->set_source(allowed_hosts);
    {
      std::list<std::string> host_errors;
      hosts->refresh(host_errors);
      NSC_LOG_ERROR_LISTS(host_errors);
    }
    // Any host that reaches the port can make it refuse a connection, so the
    // refusals are logged through a throttle: one line per address per
    // minute, counting the ones left out.
    auto refusals = std::make_shared<net::connection_log_throttle>();
    server_->setAcceptFilter([hosts, refusals](const std::string &remote) {
      std::list<std::string> host_errors;
      bool allowed = false;
      // The same line as the other listeners (rejection_message: who, why,
      // what the list holds and where to change it), under this module's
      // prefix. Only an address that does not parse gets a line of its own.
      std::string why;
      try {
        const boost::asio::ip::address address = boost::asio::ip::make_address(remote);
        allowed = hosts->is_allowed(address, host_errors);
        if (!allowed) why = hosts->rejection_message(address, host_errors);
      } catch (const std::exception &e) {
        why = "Rejected connection from: " + remote + ", unparsable peer address: " + e.what();
      }
      std::size_t suppressed = 0;
      if (!allowed && refusals->should_log(remote, suppressed)) {
        NSC_LOG_ERROR("NCPA: " + why + (suppressed == 0 ? std::string() : "; " + str::xtos(suppressed) + " more refused since the last report, not logged"));
      }
      return allowed;
    });
    // Checks run on a pool, so one slow check (an external script near its
    // timeout) does not hold up every other poll and TLS handshake.
    server_->setWorkerThreads(static_cast<std::size_t>(threads < 1 ? 1 : threads));
    // Its own thread name, so "Thread 'ncpa server': terminated ..." says
    // which listener died, and the guard line goes to the log unchanged.
    server_->setThreadReporting("ncpa server", NSC_THREAD_REPORTER);
    // No error sink is installed: it is process-global and the WEB server owns
    // it. The controller catches and logs its own failures.
    server_->registerController(new ncpa_controller(config, std::make_shared<ncpa_sources>(get_core(), get_id(), config.plugins.needs_module()), auth_, tree_));
    if (!server_->start(bind)) {
      NSC_LOG_ERROR("NCPA: the NCPA listener has NOT been started on port " + port + " (" + bind + "; see the error above). Fix the configuration and reload.");
      server_.reset();
      return true;
    }
    NSC_DEBUG_MSG("NCPA: listening on " + bind + (tls ? " (https" : " (http") + ", plugins = " + config.plugins.to_string() + ")");
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("NCPA: the listener failed to start (the module stays loaded; fix the configuration and reload): " + utf8::utf8_from_native(e.what()));
    server_.reset();
  } catch (...) {
    NSC_LOG_ERROR("NCPA: the listener failed to start (the module stays loaded; fix the configuration and reload)");
    server_.reset();
  }
  return true;
}

void NCPAServer::prepareShutdown() {
  // Stop accepting and drain the request threads while every other module is
  // still loaded, so a query in flight can finish.
  try {
    if (server_) server_->stop();
  } catch (...) {
    NSC_LOG_ERROR_EX("prepare_shutdown");
  }
}

bool NCPAServer::unloadModule() {
  try {
    stop_server();
  } catch (...) {
    NSC_LOG_ERROR_EX("unload");
    return false;
  }
  return true;
}

bool NCPAServer::stage_token(nscapi::protobuf::functions::settings_query &query, const std::string &key, const std::string &token, std::string &how,
                             std::string &error, std::string *stored_out) {
  std::string stored = token;
  if (!password_hash::is_hashed(token)) {
    stored = password_hash::hash_password(token);
    if (stored.empty()) {
      error = "Failed to hash the token (RNG / KDF failure)";
      return false;
    }
  }
  query.set(kSettingsPath, key, stored);
  if (stored_out != nullptr) *stored_out = stored;
  // Without OpenSSL hash_password() hands back the clear text; say what was
  // actually written rather than claim a hash this build cannot make.
  how = password_hash::is_hashed(stored) ? "stored hashed" : "stored in clear text: this build has no password hashing";
  return true;
}

std::string NCPAServer::read_setting(const std::string &path, const std::string &key) {
  nscapi::protobuf::functions::settings_query q(get_id());
  q.get(path, key, "");
  get_core()->settings_query(q.request(), q.response());
  if (!q.validate_response()) return "";
  for (const nscapi::protobuf::functions::settings_query::key_values &val : q.get_query_key_response()) {
    if (val.matches(path, key)) return val.get_string();
  }
  return "";
}

std::string NCPAServer::configured_token() { return read_setting(kSettingsPath, "token"); }

bool NCPAServer::web_user_exists(const std::string &name) {
  return !read_setting(kWebUsersPath + name, "role").empty() || !read_setting(kWebUsersPath + name, "password").empty();
}

bool NCPAServer::web_user_is_token_user(const std::string &name, std::string &error) {
  if (reserved_web_name(name)) {
    error = "--web-user: '" + name + "' is a name WEBServer uses itself (its administrator or a built-in role). Pick another, such as 'nagiosxi'.";
    return false;
  }
  if (!web_user_exists(name)) {
    error = "--web-user: there is no web user '" + name + "'. Add it with `nscp ncpa install --web-user " + name + "`.";
    return false;
  }
  // The pair `install --web-user` writes is a user whose role carries its own
  // name. Anyone else's password - a `full` user's above all - is not the
  // token's to replace.
  const std::string role = read_setting(kWebUsersPath + name, "role");
  if (role != name) {
    error = "--web-user: the web user '" + name + "' has the role '" + role +
            "', so it is not one `nscp ncpa install --web-user` added. Its password is not replaced.";
    return false;
  }
  // The name alone is not proof: a hand-made `backup` user with a `backup` role
  // has it too. Either the token already opens the account, or the token gets
  // no more from it than install would have given.
  const std::string password = read_setting(kWebUsersPath + name, "password");
  const bool has_token = !password.empty() && (password == configured_token() || password == read_setting(kSettingsPath, "backup token"));
  if (!has_token && !install_wrote_grants(read_setting(kWebRolesPath, name))) {
    error = "--web-user: the web user '" + name +
            "' has a password that is not the NCPA token and a role with grants `nscp ncpa install --web-user` does not give, so it is not one it added. Its "
            "password is not replaced.";
    return false;
  }
  return true;
}

bool NCPAServer::web_server_enabled(std::string &alias) {
  // The core reads a /modules line both ways (plugin_manager::parse_plugin):
  // `WEBServer = enabled`, and `<alias> = WEBServer`. `WEBServer = web` is the
  // second form too, and asks for a module named `web`. The name is matched
  // whatever its case, as the core finds the module file (find_file).
  const auto is_web = [](std::string name) {
    if (boost::algorithm::iends_with(name, ".dll")) name = name.substr(0, name.length() - 4);
    return boost::algorithm::iequals(name, kWebModule);
  };
  const auto is_on = [](const std::string &value) { return value == "enabled" || value == "1" || value == "true"; };
  const auto is_off = [](const std::string &value) { return value == "disabled" || value == "0" || value == "false"; };
  std::list<std::string> keys = nscapi::settings_proxy::create(get_id(), get_core())->get_keys("/modules");
  // The two plain spellings are read by name as well, for a store that does
  // not list a key it holds.
  keys.push_back(kWebModule);
  keys.push_back(std::string(kWebModule) + ".dll");
  bool enabled = false;
  for (const std::string &key : keys) {
    const std::string value = read_setting("/modules", key);
    if (value.empty()) continue;
    if ((is_web(key) && is_on(value)) || (is_web(value) && is_on(key)))
      enabled = true;
    else if (is_web(value) && !is_off(key))
      alias = key;
  }
  return enabled;
}

bool NCPAServer::web_user_available(const std::string &name, const std::string &token, std::string &error) {
  if (reserved_web_name(name)) {
    error = "--web-user: '" + name + "' is a name WEBServer uses itself (its administrator or a built-in role). Pick another, such as 'nagiosxi'.";
    return false;
  }
  if (web_user_exists(name)) {
    // Ours to update only when it is the pair this command writes: a user
    // whose role carries its own name and whose password is the token. The
    // name alone is not proof - a hand-made `backup` user with a `backup`
    // role has it too, and a password and grants of its own.
    const std::string role = read_setting(kWebUsersPath + name, "role");
    if (role != name) {
      error = "--web-user: there already is a web user '" + name + "', with the role '" + role +
              "'. Pick another name: that user's password and role are not replaced.";
      return false;
    }
    if (token.empty() || read_setting(kWebUsersPath + name, "password") != token) {
      error = "--web-user: there already is a web user '" + name +
              "' whose password is not the NCPA token. Pick another name: that user's password and role are not replaced.";
      return false;
    }
    return true;
  }
  if (!read_setting(kWebRolesPath, name).empty()) {
    error = "--web-user: there already is a web role '" + name + "', which the user's role would replace. Pick another name.";
    return false;
  }
  return true;
}

std::vector<std::string> NCPAServer::web_users_with_password(const std::string &password) {
  std::vector<std::string> ret;
  if (password.empty()) return ret;
  for (const std::string &name : nscapi::settings_proxy::create(get_id(), get_core())->get_sections(kWebUsersSection)) {
    if (name.empty() || name.find('/') != std::string::npos) continue;
    if (read_setting(kWebUsersPath + name, "password") == password) ret.push_back(name);
  }
  return ret;
}

std::vector<std::string> NCPAServer::other_web_users(const std::string &name) {
  std::vector<std::string> ret;
  for (const std::string &user : nscapi::settings_proxy::create(get_id(), get_core())->get_sections(kWebUsersSection)) {
    if (user.empty() || user.find('/') != std::string::npos || user == name || user == "admin") continue;
    // WEBServer refuses every login to a user without a password.
    if (read_setting(kWebUsersPath + user, "password").empty()) continue;
    const std::string role = read_setting(kWebUsersPath + user, "role");
    ret.push_back("'" + user + "' (" + (role.empty() ? std::string("no role") : "role '" + role + "'") + ")");
  }
  return ret;
}

bool NCPAServer::cli_install(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::variables_map vm;
  po::options_description desc;

  std::string token, allowed_hosts, port, default_units, web_user;
  bool web_allow_changes = false;
  // clang-format off
  desc.add_options()
      ("help", "Show help.")
      ("token,t", po::value<std::string>(&token),
       "The NCPA token (what check_ncpa.py passes as -t). Stored hashed. Left as it is when not given; until one is set every request is refused.")
      ("allowed-hosts,h", po::value<std::string>(&allowed_hosts),
       "Which hosts may connect, written to /settings/default like `nscp web install` does (so it applies to the other servers too). Left as it is "
       "when not given.")
      ("port", po::value<std::string>(&port), "Port to listen on. Left as it is (default 5693) when not given.")
      ("default-units", po::value<std::string>(&default_units),
       "The `units` a request gets when it names none: k, Ki, M, Mi, G, Gi, T or Ti. Left as it is (default Gi, as a stock NCPA agent) when not given.")
      ("web-user", po::value<std::string>(&web_user),
       "Also add a REST API (WEBServer) user of this name whose password is the NCPA token, so a monitoring server that holds the token (such "
       "as Nagios XI) can use the REST API without a second secret. Its role, of the same name, reads the agent's state and runs checks "
       "without arguments. Enables WEBServer. Uses --token, or the token already set.")
      ("web-allow-changes", po::bool_switch(&web_allow_changes),
       "With --web-user: the user may also run checks with arguments, load, unload, enable and disable modules, save the settings and run "
       "discovery probes.")
      ;
  // clang-format on
  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);
    po::store(cmd.run(), vm);
    po::notify(vm);
    if (vm.count("help")) {
      pf::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response);
    return true;
  }

  if (vm.count("token") && token.empty()) {
    // An empty token would be hashed and stored like any other, leaving an
    // agent that looks configured and a web user nobody can log in as.
    pf::set_response_bad(*response, "--token cannot be empty.");
    return true;
  }
  if (web_allow_changes && web_user.empty()) {
    pf::set_response_bad(*response, "--web-allow-changes needs --web-user.");
    return true;
  }
  if (!web_user.empty() && !valid_web_user(web_user)) {
    pf::set_response_bad(*response, "--web-user: use letters, digits, '-', '_' and '.' (at most 64).");
    return true;
  }
  const std::string old_token = configured_token();
  bool web_server_was_enabled = false;
  std::string web_alias;
  if (!web_user.empty()) {
    std::string error;
    if (!web_user_available(web_user, old_token, error)) {
      pf::set_response_bad(*response, error);
      return true;
    }
    web_server_was_enabled = web_server_enabled(web_alias);
    if (!web_server_was_enabled && !web_alias.empty()) {
      // It reads neither the user written here nor `disable admin user`, and
      // enabling WEBServer beside it starts a second one on the same port.
      pf::set_response_bad(*response, "--web-user: WEBServer is loaded under the alias '" + web_alias + "' ('" + web_alias +
                                          " = WEBServer' under /modules), so it reads its users from /settings/WEB/" + web_alias + "/users and not from " +
                                          kWebUsersSection +
                                          ". Nothing was changed. Add the user and its role there by hand, or load it as 'WEBServer = enabled' and move "
                                          "its settings to " +
                                          kWebServerPath + ".");
      return true;
    }
  }
  std::string web_password;
  if (!web_user.empty() && !vm.count("token")) {
    web_password = old_token;
    if (web_password.empty()) {
      pf::set_response_bad(*response, "--web-user logs in with the NCPA token, and none is set: pass --token.");
      return true;
    }
  }
  // Web users whose password is the token being replaced: they follow it, or
  // the old token would go on opening the REST API after the rotation.
  std::vector<std::string> followers;
  if (vm.count("token")) followers = web_users_with_password(old_token);

  std::stringstream result;
  pf::settings_query s(get_id());
  s.set("/modules", "NCPAServer", "enabled");
  result << "Enabled NCPAServer." << std::endl;
  // The built-in tree is answered by the system module's checks (cpu, memory,
  // interface, services, processes, system/uptime), the drive check (disk),
  // the users check (user), the system module's `os` facts (the rest of
  // system) and CheckDisk's volume facts (a disk's options and limits).
  s.set("/modules", kSystemModule, "enabled");
  s.set("/modules", kUsersModule, "enabled");
  s.set("/modules", kDiskModule, "enabled");
  const std::string modules = std::string(kSystemModule) + ", " + kDiskModule + " and " + kUsersModule;
  s.set(kSystemFactsPath, "os", "true");
  result << "Enabled " << modules << ", and the 'os' facts under " << kSystemFactsPath
         << ": the NCPA cpu, memory, disk, interface, services, processes, system and user nodes are answered from them." << std::endl;
  s.set(kDiskFactsPath, "storage.volumes", "true");
  result << "Enabled the 'storage.volumes' facts under " << kDiskFactsPath << ": the disks' mount options and name limits come from them." << std::endl;
#ifdef WIN32
  // The processes' CPU use is the collector's there, and it samples it only
  // when told to. Off Windows the check measures it itself.
  s.set(kSystemPath, "process cpu", "true");
  result << "Enabled 'process cpu' under " << kSystemPath << ": the processes node shows each process' CPU use." << std::endl;
#endif
  if (vm.count("token")) {
    std::string how, error;
    if (!stage_token(s, "token", token, how, error, &web_password)) {
      pf::set_response_bad(*response, error);
      return true;
    }
    result << "Token set (" << how << ")." << std::endl;
    for (const std::string &follower : followers) {
      if (follower == web_user) continue;
      s.set(kWebUsersPath + follower, "password", web_password);
      result << "The web user '" << follower << "' logged in with the old token: its password is now the new one." << std::endl;
    }
  } else {
    result << "No token given: every request is refused until one is set (`nscp ncpa token --set <token>`)." << std::endl;
  }
  if (vm.count("allowed-hosts")) {
    s.set("/settings/default", "allowed hosts", allowed_hosts);
    result << "Allowed hosts: " << allowed_hosts << std::endl;
  }
  if (vm.count("port")) {
    s.set(kSettingsPath, "port", port);
    result << "Port: " << port << std::endl;
  }
  if (vm.count("default-units")) {
    s.set(kSettingsPath, "default units", default_units);
    result << "Default units: " << default_units << std::endl;
  }
  if (!web_user.empty()) {
    s.set("/modules", kWebModule, "enabled");
    s.set(kWebRolesPath, web_user, web_allow_changes ? std::string(kWebGrantsRead) + "," + kWebGrantsChanges : std::string(kWebGrantsRead));
    s.set(kWebUsersPath + web_user, "password", web_password);
    s.set(kWebUsersPath + web_user, "role", web_user);
    result << "Enabled WEBServer, with a user '" << web_user << "' that logs in with the NCPA token. Its role '" << web_user
           << "' reads the agent's state and runs checks without arguments"
           << (web_allow_changes ? "; it may also pass arguments, load, unload, enable and disable modules, save the settings and run discovery" : "")
           << ". Allow TCP 8443 (the WEBServer port) from the monitoring server too." << std::endl;
    // A WEBServer that starts for the first time adds its administrator, with
    // the password every server shares. Nobody asked for that one here.
    if (!web_server_was_enabled) {
      const std::string disabled = read_setting(kWebServerPath, kWebDisableAdmin);
      if (disabled.empty() && !web_user_exists("admin")) {
        s.set(kWebServerPath, kWebDisableAdmin, "true");
        result << "WEBServer was not enabled before, so its built-in administrator is kept out ('" << kWebDisableAdmin << " = true' under " << kWebServerPath
               << "). To use it, give it a password with `nscp web password --set <password> --only-web` first, then set that to false." << std::endl;
      } else if (disabled != "true" && disabled != "1") {
        result << "WARNING: WEBServer was not enabled before, and its administrator 'admin' can now log in too. Set '" << kWebDisableAdmin << " = true' under "
               << kWebServerPath << " unless you use it." << std::endl;
      }
      // The users somebody added while WEBServer was in use come back with it.
      const std::vector<std::string> others = other_web_users(web_user);
      if (!others.empty()) {
        result << "WARNING: WEBServer was not enabled before, and these web users that were already configured can now log in too: "
               << boost::algorithm::join(others, ", ") << ". Remove the ones you do not use from " << kWebUsersSection << "." << std::endl;
      }
    }
  }
  s.save();
  get_core()->settings_query(s.request(), s.response());
  if (!s.validate_response()) {
    pf::set_response_bad(*response, s.get_response_error());
    return true;
  }
  result << "Restart NSClient++ for the change to take effect.";
  pf::set_response_good(*response, result.str());
  return true;
}

bool NCPAServer::cli_token(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::variables_map vm;
  po::options_description desc;

  std::string token, web_user;
  bool backup = false;

  const std::string set_help = "Set the token. It is stored hashed (pbkdf2-sha256$...) under " + std::string(kSettingsPath) +
                               ", so reading the configuration does not give the token away; the agent verifies the clear text check_ncpa.py "
                               "sends (-t) against the hash. A value that already carries the hash prefix (copied from another agent) is stored "
                               "as it is.";
  // clang-format off
  desc.add_options()
      ("help", "Show help.")
      ("set,s", po::value<std::string>(&token), set_help.c_str())
      ("backup", po::bool_switch(&backup),
       "Set `backup token` instead of `token`: the second accepted token, for rotating without a window where pollers fail.")
      ("web-user", po::value<std::string>(&web_user),
       "Also make this the password of the REST API user `nscp ncpa install --web-user` added, so it keeps logging in with the token. Not "
       "with --backup: a web user has one password.")
      ;
  // clang-format on
  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);
    po::parsed_options parsed = cmd.allow_unregistered().run();
    po::store(parsed, vm);
    po::notify(vm);
    if (vm.count("help")) {
      pf::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response);
    return true;
  }
  if (token.empty()) {
    pf::set_response_bad(*response, nscapi::program_options::help(desc));
    return true;
  }
  if (!web_user.empty() && backup) {
    pf::set_response_bad(*response, "--web-user cannot follow the backup token: a web user has one password. Set it when the token is set.");
    return true;
  }
  if (!web_user.empty() && !valid_web_user(web_user)) {
    pf::set_response_bad(*response, "--web-user: use letters, digits, '-', '_' and '.' (at most 64).");
    return true;
  }
  if (!web_user.empty()) {
    // Writing the password of a user that is not there would create one
    // without a role and report it as done; writing that of any other user
    // would hand its account - the administrator's included - to whoever
    // holds the token.
    std::string error;
    if (!web_user_is_token_user(web_user, error)) {
      pf::set_response_bad(*response, error);
      return true;
    }
  }
  const std::string key = backup ? "backup token" : "token";
  // Web users whose password is the token being replaced follow it without
  // being named, or the old token would go on opening the REST API. The
  // backup token is nobody's password, so setting it moves nobody.
  std::vector<std::string> web_users;
  if (!backup) web_users = web_users_with_password(configured_token());
  if (!web_user.empty() && std::find(web_users.begin(), web_users.end(), web_user) == web_users.end()) web_users.push_back(web_user);
  pf::settings_query s(get_id());
  std::string how, error, stored;
  if (!stage_token(s, key, token, how, error, &stored)) {
    pf::set_response_bad(*response, error);
    return true;
  }
  std::string moved;
  for (const std::string &name : web_users) {
    s.set(kWebUsersPath + name, "password", stored);
    moved += "The web user '" + name + "' logs in with it too.\n";
  }
  s.save();
  get_core()->settings_query(s.request(), s.response());
  if (!s.validate_response()) {
    pf::set_response_bad(*response, s.get_response_error());
    return true;
  }
  pf::set_response_good(*response, "The " + key + " under " + kSettingsPath + " has been updated (" + how + ")." + "\n" +
                                       moved +
                                       "Reload the NCPA server or restart NSClient++ for the change to take effect.");
  return true;
}
