// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "WEBServer.h"

#include <boost/filesystem/operations.hpp>
#include <boost/json.hpp>
#include <boost/program_options.hpp>
#include <cmath>
#include <cstdint>
#include <limits>
#include <metrics/metrics_json.hpp>
#include <net/socket/socket_helpers.hpp>
#include <net/web_server_limits.hpp>
#include <net/web_server_logger.hpp>
#include <net/web_server_tls.hpp>
#include <nscapi/nscapi_common_options.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/functions_status.hpp>
#include <nscapi/protobuf/functions_submit.hpp>
#include <nscapi/protobuf/settings.hpp>
#include <nscapi/protobuf/settings_functions.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscp/password_hash.hpp>
#include <str/format.hpp>
#include <str/saturate.hpp>
#include <utility>
#include <vector>

#include "alias_controller.hpp"
#include "api_controller.hpp"
#include "error_handler.hpp"
#include "events_controller.hpp"
#include "discovery_controller.hpp"
#include "facts_controller.hpp"
#include "diagnostics_controller.hpp"
#include "failures_controller.hpp"
#include "info_controller.hpp"
#include "legacy_command_controller.hpp"
#include "legacy_controller.hpp"
#include "log_controller.hpp"
#include "login_controller.hpp"
#include "metadata_controller.hpp"
#include "metrics_controller.hpp"
#include "modules_controller.hpp"
#include "exporters_controller.hpp"
#include "openmetrics_controller.hpp"
#include "openmetrics_renderer.hpp"
#include "query_controller.hpp"
#include "results_controller.hpp"
#include "scripts_controller.hpp"
#include "settings_controller.hpp"
#include "static_controller.hpp"
#include "tags_controller.hpp"
#include "token_store.hpp"
#include "web_cli_handler.hpp"
#include "web_installer.hpp"

namespace json = boost::json;

namespace sh = nscapi::settings_helper;

using namespace std;
using namespace Mongoose;


namespace {
// Where the web sessions are kept in the core's store: one row, holding the
// whole table in session_persistence's format, replaced at every clean
// shutdown.
constexpr const char *kSessionStorageContext = "web.sessions";
constexpr const char *kSessionStorageKey = "sessions";
// The row is stored transient, with this TTL: the store deletes it once it
// has been neither written nor read for that long. Every session in the row
// was issued before the row was written, and a session is only valid for
// TOKEN_EXPIRATION_HOURS from its login, so a row that old can hold nothing
// that would still be restored. The hour on top covers the boundary second
// and a clock that is set a little between runs. So an agent that stops
// running WEBServer (or is down for longer than that) does not keep a table
// of dead session hashes in its store for good.
constexpr long long kSessionStorageTtlSeconds = HOURS_TO_SECONDS(TOKEN_EXPIRATION_HOURS + 1);

// True if a WEB role's comma-separated grant string confers the bare `legacy`
// permission - the token the deprecated /query/{name} query-dispatch route
// checks for. What matters is the permission, not the
// role name: a custom role (e.g. `cucumber = legacy,login.get`) that includes
// this grant is exactly as powerful as the built-in `legacy` role. We match
// the literal token and deliberately not `*`, because a wildcard role
// (`full`) is self-evidently all-powerful and does not need this warning.
bool grant_confers_legacy(const std::string &grant) {
  for (const std::string &g : str::utils::split<std::list<std::string> >(grant, ",")) {
    const std::size_t b = g.find_first_not_of(" \t");
    if (b == std::string::npos) continue;
    const std::size_t e = g.find_last_not_of(" \t");
    if (g.compare(b, e - b + 1, "legacy") == 0) return true;
  }
  return false;
}
}  // namespace

WEBServer::WEBServer()
    : simple_plugin(),
      session(new session_manager_interface()),
      events_(new event_store()),
      results_(new result_store()),
      openmetrics_legacy_(false) {}
WEBServer::~WEBServer() {
  try {
    if (releaser_ && releaser_->joinable() && releaser_->get_id() != boost::this_thread::get_id()) releaser_->join();
  } catch (...) {
    // A destructor must not throw.
  }
  // The sink lives in nscp_mongoose.dll but the callable in it was built here,
  // so its vtable is in this DLL. Left installed, it outlives the module: the
  // static's atexit destructor then calls through a vtable in an unloaded image
  // and the agent dies on its way out. Every server thread is gone by now
  // (stop_and_release joined them, or the releaser above did).
  try {
    Mongoose::Controller::setErrorSink(nullptr);
  } catch (...) {
    // A destructor must not throw.
  }
}

bool WEBServer::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode) {
  // Construct once: neither object depends on settings, and a reload would
  // otherwise destroy the client under the metrics task's push_metrics().
  if (!client) {
    log_handler.reset(new error_handler());
    client.reset(new client::cli_client(std::make_shared<web_cli_handler>(log_handler, get_core(), get_id())));
  }

  // A reload can change the keys a module publishes, so let the renderer's
  // collision reports be said again rather than staying silenced by a run that
  // is no longer the current configuration.
  {
    const boost::mutex::scoped_lock lock(openmetrics_problem_mutex_);
    reported_openmetrics_problems_.clear();
  }

  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
  settings.set_alias("WEB", std::move(alias), "server");

  std::string port;
  std::string certificate;
  std::string key;
  std::string tls_version;
  std::string allowed_ciphers;
  std::string admin_password;
  std::string max_request_size;
  std::string exporters_module;
  int threads;
  bool allow_insecure = false;
  bool log_errors = true;
  bool log_info = false;
  bool log_debug = false;
  // When true, the built-in `admin` user is suppressed: it is not seeded on
  // first boot, any pre-existing `admin` entry in [/settings/WEB/server/users]
  // is dropped at load time, and the belt-and-braces fallback that re-adds
  // admin when no users are defined is skipped. The intended use case is a
  // monitoring-only WEB exposure: operators want metrics / queries
  // accessible but do NOT want remote reconfiguration to be possible even if
  // an attacker recovers credentials. Combine with explicit read-only users
  // (or `allow anonymous access = true` with a tightly scoped `anonymous`
  // role) to leave something callable.
  bool disable_admin_user = false;

  // Passive-result cache, off unless the operator asks for it. When enabled,
  // `channel` is the submission channel the WEB server registers so that other
  // modules (Scheduler, CheckHelpers' check_and_forward, any NSCA/NRPE relay
  // pointed at it) can push results into the agent for a monitoring system to
  // poll back out over /api/v2/results.
  bool result_enabled = false;
  std::string result_channel;
  std::string result_index;
  std::string result_mode;
  bool result_clear_on_poll = true;
  int result_max_entries = static_cast<int>(result_store::kDefaultMaxEntries);
  int result_max_age = 0;

  role_map roles = nscapi::settings::make_string_kvp_map();

  std::string role_path = settings.alias().get_settings_path("roles");
  std::string user_path = settings.alias().get_settings_path("users");
  roles.set_path(role_path);

  users_.set_path(settings.alias().get_settings_path("users"));

  // clang-format off
  settings.alias().add_path_to_settings()
    ("Web server", "Section for WEB (WEBServer.dll) (check_WEB) protocol options.")
    ("log", "Log configuration", "Configure which messages from the web server are logged.")
    ("results", "Passive result cache", "Configure the channel the web server listens on for passive check results and how long they are kept.")
    ("users", sh::fun_values_path([this] (auto key, auto value) { this->add_user(key, value); }),
    "Web server users", "Users which can access the REST API",
    "REST USER", "")
    ("roles", sh::fun_values_path([&roles] (auto key, auto value) { roles.add(key, value); })
    , "Web server roles", "A list of roles and with coma separated list of access rights.")
  ;
  // clang-format on
  settings.alias()
      .add_key_to_settings()
      .add_string("port", sh::string_key(&port, "8443"), "Server port", "Port to use for WEB server.")
      .add_int("threads", sh::int_key(&threads, 10), "Server threads",
               "How many requests the WEB server serves at once. A request holds its thread until the check it runs returns, so this is "
               "how many slow checks can be in flight over REST before the next request waits.")
      .add_string("max request size", sh::string_key(&max_request_size, net::kDefaultWebMaxRequestSize), "MAX REQUEST SIZE",
                  "The largest request body the server accepts, as a byte count with an optional k, m or g unit (`512k`, `3MiB`). A request "
                  "declaring more is answered 413 and logged, and nothing of its body is kept. The default, 3MiB, is what the server has always "
                  "buffered on Windows; raise it for a script upload or a bulk result submission that is larger. A value the server cannot read "
                  "is logged and the default used. On the mongoose web backend (Windows) values above 3MiB are capped at 3MiB by the backend's "
                  "receive buffer.")
      .add_bool(
          "allow anonymous access", nscapi::settings_helper::bool_fun_key([this](auto value) { this->session->set_allow_anonymous(value); }, false),
          "ALLOW ANONYMOUS ACCESS",
          "When false (the default) any role named `anonymous` registered via /settings/WEB/server/roles is ignored and the WEB server never answers an "
          "unauthenticated request. Set to true only if you intentionally want to expose endpoints (via the `anonymous` role grants) without authentication.")
      .add_bool("persist sessions", nscapi::settings_helper::bool_fun_key([this](auto value) { this->persist_sessions_ = value; }, true), "PERSIST SESSIONS",
                "When true (the default) the sessions handed out by /api/v2/login are kept in ${storage-path}/nsclient.sqlite3 and restored at the next "
                "start, so a restart does not log every web user out. Only the SHA-256 of each session key is stored, a session is only restored "
                "while the user's password and role are unchanged, and logging one out removes it from the file straight away. Set to false to keep "
                "sessions in memory only: every restart then ends every session, which is also the way to invalidate all of them at once without "
                "rotating passwords.")
      .add_bool("disable admin user", sh::bool_key(&disable_admin_user, false), "DISABLE ADMIN USER",
                "When true, suppress the built-in `admin` user entirely. The default admin is not seeded on first boot, any pre-existing `admin` entry in "
                "/settings/WEB/server/users is ignored at load time, and the fallback that auto-creates admin when no users are configured is skipped. "
                "Use this when you want the WEB server up for monitoring (queries, metrics, anonymous endpoints) but do NOT want any account that can "
                "remotely reconfigure the host - even if credentials are compromised. Define your own read-only users under /settings/WEB/server/users "
                "(or rely on `allow anonymous access` with a tightly-scoped `anonymous` role) so something remains callable.")
      .add_bool("allow insecure", sh::bool_key(&allow_insecure, false), "ALLOW INSECURE (CLEARTEXT HTTP)",
                "When false (the default) the WEB server refuses to start if the TLS certificate is missing, rather than silently serving HTTP in clear. "
                "Set to true to explicitly accept unencrypted HTTP when no certificate is present - session tokens and Basic-auth credentials will then be "
                "transmitted unencrypted, so only do this behind a TLS-terminating proxy or on a trusted loopback interface.")
      .add_int("auth rate limit max failures",
               nscapi::settings_helper::int_fun_key([this](auto value) { this->session->set_auth_rate_limit_max_failures(value); },
                                                    auth_rate_limiter::kDefaultMaxFailures),
               "AUTH RATE LIMIT (FAILURES)",
               "How many consecutive failed authentication attempts from one client IP trigger the block. Default 10. Set to 0 to disable the limiter entirely "
               "(useful for integration test harnesses that intentionally probe failed auth).")
      .add_int("auth rate limit block seconds",
               nscapi::settings_helper::int_fun_key([this](auto value) { this->session->set_auth_rate_limit_block_seconds(value); },
                                                    auth_rate_limiter::kDefaultBlockSeconds),
               "AUTH RATE LIMIT (BLOCK SECONDS)",
               "How long an IP stays blocked when it hits `auth rate limit max failures` consecutive failures. Default 60 s. A further block doubles the "
               "wait - up to an hour - only when that IP burned its whole failure budget at machine speed (faster than one attempt every two seconds on "
               "average); a slower run, such as a monitoring client retrying a stale password, keeps the base delay however long it goes on, so one broken "
               "client cannot lock everyone sharing its address (behind NAT or a proxy) out for hours. The escalation resets on a successful "
               "authentication, or after an hour of quiet. A value of an hour or more is already longer than any escalated block and is used as configured, "
               "without doubling.")
      .add_string("legacy query auth user agents",
                  nscapi::settings_helper::string_fun_key([this](auto value) { this->session->set_legacy_query_auth_user_agents(value); },
                                                          session_manager_interface::kDefaultLegacyQueryAuthUserAgents),
                  "LEGACY QUERY-STRING AUTH ALLOWLIST",
                  "Comma-separated list of User-Agent substrings (case-insensitive) for clients allowed to authenticate via the legacy "
                  "`?password=...` / `?TOKEN=...` query-string mechanism. The fallback was removed for security in 340b8db1 because URL parameters "
                  "leak into browser history, proxy logs and Referer headers. Defaults to 'Icinga/check_nscp_api' so Icinga's bundled check_nscp_api "
                  "plugin keeps working without admitting any other client that happens to mention Icinga in its User-Agent. Set to empty string to "
                  "disable the fallback entirely.")
      .add_string("openmetrics format", nscapi::settings_helper::string_fun_key([this](auto value) { this->set_openmetrics_format(value); }, "openmetrics"),
                  "OPENMETRICS EXPOSITION FORMAT",
                  "Which exposition /api/v2/openmetrics serves. `openmetrics` (the default) emits a conformant OpenMetrics document: metric names are "
                  "rewritten to the `[a-zA-Z_][a-zA-Z0-9_]*` grammar (`system.mem.physical.%` becomes `system_mem_physical_percent`), every family "
                  "carries a `# TYPE` line, the body ends with `# EOF` and values keep their full precision. `legacy` reproduces the previous body byte "
                  "for byte - `<name> <value>` lines with dots, spaces and colons left in the names, and values truncated to six significant digits - "
                  "for a dashboard or recording rule that has not been migrated yet. The legacy format is deprecated and will be removed in a future release.");
  settings.alias().add_key_to_settings().add_string(
      "exporters module", sh::string_key(&exporters_module, ""), "Exporters module",
      "Which PrometheusExporters module /api/v2/exporters serves. Empty (the default) is the module under its own name, which is the one to "
      "use unless that module is loaded under an alias: then this is the alias, so that a second web server can front a second set of "
      "exporters.",
      true);
  settings.alias()
      .add_key_to_settings()
      // path_key, not string_key + a post-notify expand_path: notify() runs each
      // key's post-processing inside a try/catch that logs and skips just that
      // key, which is what the upgrade note promises for an unknown token.
      // Expanding afterwards put the throw outside every catch in this module,
      // so the generated glue caught it and failed the load - one typo in a
      // certificate path took the whole REST API down.
      .add_string("certificate", sh::path_key(&certificate, "${certificate-path}/certificate.pem"), "TLS Certificate",
                  "Ssl certificate to use for the ssl server")
      .add_string("certificate key", sh::path_key(&key), "TLS private key", "The private key for the certificate if not in the same file")
      .add_string("tls version", sh::string_key(&tls_version, net::kDefaultWebTlsVersion), "TLS version to use",
                  "Which TLS versions the listener will negotiate, in the same vocabulary as the NRPE and NSCA listeners: an exact version (1.0, 1.1, "
                  "1.2, 1.3), a trailing + for that version or later, or `any`. The default 1.2+ allows TLS 1.2 and TLS 1.3. `sslv3` is the one "
                  "spelling those listeners take that this one does not: the web listener never serves SSL 3.0, so pinning the range to it would accept no "
                  "handshake at all and is refused at startup (`sslv3+`, a floor rather than a pin, is accepted). A version this listener cannot honour "
                  "stops it starting rather than falling back to a default. Honoured on builds using the beast web backend (all Linux packages); the "
                  "mongoose backend drives TLS through its own stack and logs that it is ignoring a value you set.")
      .add_string("allowed ciphers", sh::string_key(&allowed_ciphers), "ALLOWED CIPHERS",
                  "OpenSSL cipher list the listener is restricted to. Empty (the default) leaves the library's own selection in place. Same backend "
                  "caveat as `tls version`.");
  settings.alias()
      .add_key_to_settings("results")
      .add_bool("enabled", sh::bool_key(&result_enabled, false), "ENABLE THE PASSIVE RESULT CACHE",
                "When false (the default) the web server registers no submission channel, caches nothing and answers the /api/v2/results endpoints with "
                "503. Set to true to have the agent accept passive results and hold them for a monitoring system to poll. Read when the web server "
                "starts: turning the cache on needs a service restart, since a submission channel cannot be registered by a settings reload. Turning "
                "it off does take effect on a reload (and empties the cache).")
      .add_string("channel", sh::string_key(&result_channel, "WEB"), "PASSIVE RESULT CHANNEL",
                  "The submission channel the web server registers and caches results from. Anything submitted here (by the Scheduler, by "
                  "check_and_forward, by a relaying client, ...) is kept in memory and served by the /api/v2/results REST endpoints, so a monitoring "
                  "system that cannot be reached from this host can poll the results out instead. Set to an empty string to register no channel and "
                  "disable the cache entirely. Read when the web server starts: a channel cannot be registered or moved by a settings reload, so "
                  "changing this needs a service restart.")
      .add_string("primary index", sh::string_key(&result_index, result_key_formatter::kDefaultExpression), "PASSIVE RESULT CACHE KEY",
                  "The key each cached result is stored under: a new result replaces the previous result carrying the same key. Can be any string, "
                  "optionally including ${host} (the submitting host), ${source} (the raw sender id), ${channel}, ${command}, ${alias} and "
                  "${alias-or-command} (alias if set, otherwise command).")
      .add_string("mode", sh::string_key(&result_mode, result_store::mode_name(result_store::mode_last)), "WHICH RESULT TO KEEP PER KEY",
                  "Only one result is kept per key, and this decides which one when a second arrives. `last` (the default) keeps the newest, so a "
                  "recovery replaces the problem before it. `worst` keeps the most severe, so a CRITICAL that recovers before the next poll is still "
                  "reported (an equally severe result still replaces it, keeping the message current). Severity is ordered as elsewhere in "
                  "NSClient++: OK < WARNING < CRITICAL < UNKNOWN.")
      .add_bool("clear on poll", sh::bool_key(&result_clear_on_poll, true), "DRAIN THE CACHE ON A POLL",
                "When true (the default) GET /api/v2/results removes the results it returns, so the next poll reports what has happened since this "
                "one rather than repeating it - this is what makes `mode = worst` mean \"worst since the last poll\". Only what a poll actually "
                "returns is dropped, so a filtered poll cannot discard results its caller never saw. Set to false when several consumers poll the "
                "same agent, or for a dashboard that must not consume what it displays; results then stay until they are replaced, expire or are "
                "deleted. Fetching a single result by key is a lookup rather than a poll and never drains.")
      .add_int("max entries", sh::int_key(&result_max_entries, static_cast<int>(result_store::kDefaultMaxEntries)), "PASSIVE RESULT CACHE SIZE",
               "How many distinct keys to keep. Since a repeat result for a key replaces the previous one, this only bites when results arrive under "
               "ever-changing keys; the least recently updated entry is then dropped. 0 is treated as 1.")
      .add_int("max age", sh::int_key(&result_max_age, 0), "PASSIVE RESULT CACHE MAX AGE",
               "Drop cached results that have not been updated for this many seconds. 0 (the default) keeps them until they are replaced or the "
               "service restarts. Note that results are never hidden merely for being stale - every result carries an `age` field - so this is about "
               "bounding memory, not about deciding what counts as current.");
  settings.alias()
      .add_key_to_settings("log")
      .add_bool("error", sh::bool_key(&log_errors, true), "Log errors", "Enable logging of errors from the web server.")
      .add_bool("info", sh::bool_key(&log_info, false), "Log info", "Enable logging of info messages from the web server.")
      .add_bool("debug", sh::bool_key(&log_debug, false), "Log debug", "Enable logging of debug messages from the web server.");

  session->set_allowed_hosts_settings_path(settings.alias().get_settings_path(""));
  settings.alias()
      .add_parent("/settings/default")
      .add_key_to_settings()
      .add_string("allowed hosts", nscapi::settings_helper::string_fun_key([this](auto value) { this->session->set_allowed_hosts(value); }, "127.0.0.1"),
                  "Allowed hosts", "A comma separated list of allowed hosts. You can use a /N prefix length (10.0.0.0/24) or * (10.0.0.*) to create ranges.")
      .add_bool(
          "cache allowed hosts", nscapi::settings_helper::bool_fun_key([this](auto value) { this->session->set_allowed_hosts_cache(value); }, true),
          "Cache list of allowed hosts",
          "If host names (DNS entries) should be cached, improves speed and security somewhat but won't allow you to have dynamic IPs for your Nagios server.")
      .add_password("password", nscapi::settings_helper::string_key(&admin_password), DEFAULT_PASSWORD_NAME, DEFAULT_PASSWORD_DESC);

  settings.register_all();
  settings.notify();
  // Both certificate keys are path_keys, so notify() has already expanded them.

  results_->set_max_entries(result_max_entries < 0 ? 0 : static_cast<std::size_t>(result_max_entries));
  results_->set_max_age(result_max_age);
  results_->set_clear_on_poll(result_clear_on_poll);
  {
    result_store::cache_mode parsed_mode = result_store::mode_last;
    if (!result_store::parse_mode(result_mode, parsed_mode)) {
      NSC_LOG_ERROR("Invalid value for /settings/WEB/server/results/mode: '" + result_mode + "' (expected 'last' or 'worst'), using 'last'.");
    }
    results_->set_mode(parsed_mode);
  }
  {
    // Results submitted by a local producer (the Scheduler, check_and_forward
    // without an explicit source) carry no sender in their header. Filing them
    // under this machine's name is both more useful and more accurate than
    // leaving the host blank.
    const std::string hostname = socket_helpers::expand_hostname("auto");
    std::string error;
    {
      const boost::mutex::scoped_lock lock(result_config_mutex_);
      local_hostname_ = hostname;
      result_key_.parse(result_index, error);
    }
    if (!error.empty()) {
      NSC_LOG_ERROR(error + " (falling back to '" + result_key_formatter::kDefaultExpression + "')");
    }
  }

  // The store only accepts submissions while the channel that feeds it is
  // registered, and registering one only happens on a full start (see below):
  // the core has no way to unregister a channel, so a settings reload can
  // neither start listening on one nor move to another. Enabling the store
  // without its channel would leave endpoints answering 200 with an empty
  // list for ever, with nothing in the log to say why - so the store follows
  // the channel we actually have, and a reload that cannot be honoured says
  // so.
  const bool want_results = result_enabled && !result_channel.empty();
  if (mode == NSCAPI::normalStart) {
    registered_result_channel_ = want_results ? result_channel : std::string();
  } else if (want_results && registered_result_channel_ != result_channel) {
    NSC_LOG_ERROR(
        "Passive result cache: 'enabled' and 'channel' under /settings/WEB/server/results are read when the web server starts, not on a "
        "settings reload. The cache stays off until the service is restarted.");
  }
  results_->set_enabled(want_results && registered_result_channel_ == result_channel);

  users_.add_samples(nscapi::settings_proxy::create(get_id(), get_core()));

  // `legacy` deliberately does NOT include `console.exec` (which is
  // RCE-equivalent). Operators who want to expose the console must grant
  // `console.exec` explicitly, normally only under the `full` role (which is
  // already a wildcard).
  // `legacy` is registered but NOT seeded (seed=false): it unlocks the
  // deprecated /query/{name} route, which dispatches through the
  // same command registry as the versioned query API, so a `legacy` token can
  // run any registered check/command (including configured external scripts).
  // Fresh installs should not carry it unless an operator adds it on purpose;
  // existing installs already have it in their config and keep working.
  ensure_role(roles, settings, role_path, "legacy", "legacy,login.get", "legacy API", false);
  ensure_role(roles, settings, role_path, "full", "*", "Full access");
  ensure_role(roles, settings, role_path, "client",
              "public,info.get,info.get.version,queries.list,queries.get,queries.execute,aliases.list,login.get,modules.list",
              "read + run checks (queries.execute can run side-effecting commands)");
  // `metrics.get` used to stand in for "may read metrics" here, but it opens
  // nothing: the endpoints are gated by `metrics.list` (/api/v2/metrics) and
  // `openmetrics.list` (/api/v2/openmetrics), and grants match per
  // dot-separated segment (grant_store::validate_grants), so `metrics.get`
  // matched neither. A monitoring server is expected to scrape, so the role
  // now carries the two grants that actually do it.
  // `facts.get` reads the inventory a monitoring server builds its checks from
  // (which volumes, interfaces and services the host has). It does not carry
  // `facts.refresh`, which makes every producer collect at once.
  ensure_role(roles, settings, role_path, "monitoring",
              "public,queries.execute,aliases.list,login.get,metrics.list,openmetrics.list,facts.get,exporters.get", "checks, queries, metrics and facts");
  // `queries.execute.noargs` runs a query only when the request carries no
  // arguments at all - the REST twin of the NRPE server's
  // `allow arguments = false`. The caller can run the checks the agent
  // defines (including aliases, which is how you give it a check with
  // arguments baked in) but cannot shape what they do. It does not imply
  // `queries.execute`, so this role can never widen into the full privilege.
  ensure_role(roles, settings, role_path, "restricted", "public,queries.execute.noargs,aliases.list,login.get", "checks and queries only, without arguments");
  // A Prometheus scraper needs neither checks nor aliases: it reads the two
  // metrics endpoints and nothing else. Handing it `monitoring` would give it
  // `queries.execute` - the ability to run any registered command - for no
  // reason, so scraping gets a role of its own.
  // `exporters.get` reads the metrics of the Prometheus exporters the agent
  // fronts (/api/v2/exporters/<name>/metrics). It is the same scraper asking
  // for the same kind of data, and there is nothing to read until an exporter
  // has been configured. `exporters.list` - which says what is configured and
  // where each exporter listens - stays out of both roles.
  ensure_role(roles, settings, role_path, "metrics", "public,metrics.list,openmetrics.list,login.get,exporters.get", "reading metrics only");

  // A password that comes from an environment variable (NSCP_SETTINGS_...) is
  // not seeded into a row of its own. The row would be a stored copy of a
  // value the environment is meant to keep out of the store, and it would
  // win from then on: changing the variable would no longer change the
  // login. Without a row the admin is added to the session from the resolved
  // password on every start (below), which follows the variable.
  const bool admin_password_from_environment =
      password_is_overridden(settings.alias().get_settings_path(""), "/settings/default");
  if (disable_admin_user) {
    NSC_LOG_ERROR("WEB admin user is disabled via 'disable admin user = true'. The built-in admin will not be seeded or activated.");
  } else if (admin_password_from_environment) {
    NSC_DEBUG_MSG("The admin password is set from the environment; the admin user is not written to the configuration.");
  } else {
    ensure_user(settings, user_path, "admin", "full", admin_password, "Administrator");
  }

  if (mode == NSCAPI::normalStart) {
    std::list<std::string> errors = session->boot();

    for (const web_server::user_config_instance &o : users_.get_object_list()) {
      // Honour `disable admin user` even when a stale `admin` row survives
      // in the INI from a previous install. Dropping it here means an
      // attacker cannot get the admin grant back by editing the file -
      // they would have to first flip the setting back to false.
      if (disable_admin_user && o->get_alias() == "admin") {
        NSC_LOG_ERROR("Ignoring 'admin' entry in [/settings/WEB/server/users] because 'disable admin user = true'.");
        continue;
      }
      session->add_user(o->get_alias(), o->role, o->password);
    }
    roles.for_each([this](const std::string &name, const std::string &grant) {
      session->add_grant(name, grant);
      // Warn on the dangerous *permission*, not the role name: any role whose
      // grant includes the `legacy` token unlocks the query-dispatch routes.
      if (grant_confers_legacy(grant)) {
        NSC_LOG_ERROR("SECURITY: WEB role '" + name +
                      "' grants the 'legacy' permission, which unlocks the deprecated /query/{name} "
                      "endpoint. Any user with this role can run ANY registered check or command (including configured "
                      "CheckExternalScripts commands) even without 'queries.execute'. Only grant 'legacy' to roles for "
                      "trusted legacy systems that cannot use the versioned /api/v2/queries endpoints.");
      }
    });

    socket_helpers::validate_certificate(certificate, errors);
    socket_helpers::check_certificate_expiry(certificate, errors);
    NSC_LOG_ERROR_LISTS(errors);
    std::string path = get_core()->expand_path("${web-path}");
    if (!boost::filesystem::is_directory(path)) {
      const std::string fallback = get_core()->expand_path("${exe-path}/web");
      if (boost::filesystem::is_directory(fallback)) {
        NSC_DEBUG_MSG("Web folder " + path + " not found, using " + fallback + " instead.");
        path = fallback;
      } else {
        // Phase 3 of the web-bundle-installer rollout: the .deb/.rpm no
        // longer ship a web/ directory by default. Boot the WEB server
        // anyway — the REST API doesn't depend on the bundle, and the
        // static controller will serve a placeholder page that tells the
        // operator how to install the UI.
        NSC_LOG_MESSAGE("Web bundle not installed at " + path + " (also tried " + fallback +
                        "). The REST API will work; the UI is served as a "
                        "placeholder. Run `nscp web install-ui` to install it.");
      }
    }
    // Silent HTTPS->HTTP downgrade is dangerous: a missing certificate used to
    // flip the agent to cleartext HTTP with no signal beyond a log line, which
    // also affected operator-chosen non-default ports. We now refuse to start
    // in the clear unless the operator explicitly opts in via `allow insecure`.
    boost::system::error_code probe;  // an untraversable parent reads as missing rather than throwing out of module load
    const bool cert_missing = !boost::filesystem::is_regular_file(certificate, probe);
    // The trailing "s" only denotes TLS intent; strip it before binding.
    if (boost::ends_with(port, "s")) {
      port = port.substr(0, port.length() - 1);
    }
    if (cert_missing) {
      if (!allow_insecure) {
        NSC_LOG_ERROR("WEB certificate not found at '" + certificate +
                      "': refusing to start the WEB server in cleartext HTTP. Provide a valid certificate, or set 'allow insecure = true' to explicitly accept "
                      "unencrypted HTTP (session tokens and Basic-auth credentials will then travel in clear - only safe behind a TLS-terminating proxy or on "
                      "loopback). The WEB server has NOT been started.");
        return true;
      }
      // Operator explicitly accepted cleartext. Move off the TLS default port so
      // a plain-HTTP listener does not masquerade on the conventional HTTPS port.
      if (port == "8443") {
        port = "8080";
      }
      NSC_LOG_ERROR(
          "WEB certificate not found at '" + certificate + "' and 'allow insecure = true' is set: serving UNENCRYPTED HTTP on port " + port +
          ". Session tokens / Basic-auth credentials will be transmitted in clear - only use this behind a TLS-terminating proxy or on a trusted network.");
    }

    if (!disable_admin_user && !session->has_user("admin")) {
      session->add_user("admin", "full", admin_password);
    }
    if (!disable_admin_user) {
      // An account without a password is refused at login like a wrong
      // password is, which gives the operator nothing to go on. Two ways to
      // get here: no /settings/default/password to seed the admin from, or an
      // admin section that carries no password of its own - which is what
      // agents before this check left behind when the module was enabled
      // ahead of the password (see ensure_user). Such a row is not filled in
      // from the shared password here: it is on disk, an operator may have
      // put it there, and turning an account that cannot log in into one that
      // can is theirs to do.
      const web_server::user_config_instance admin_row = users_.find_object("admin");
      const bool has_password = admin_row ? !admin_row->password.empty() : !admin_password.empty();
      if (!has_password) {
        NSC_LOG_ERROR(std::string("WEB user 'admin' has no password and cannot log in") +
                      (admin_row ? " ([/settings/WEB/server/users/admin] has no password key)" : " (/settings/default/password is not set)") +
                      ". Set one with: nscp web password --set <password>");
      }
    }

    // Every user and role is in place now, so the sessions persisted at the
    // last clean shutdown can be vetted against the current configuration and
    // put back. Restarting the agent used to log every web user out; it no
    // longer does. Only the SHA-256 of each token was ever written, and a row
    // is only accepted when the user still exists and their credential
    // fingerprint still matches - so a password or role change invalidates a
    // stored session exactly as it invalidates a live one.
    // With `persist sessions = false` whatever an earlier run left is
    // ignored, and persist_sessions() blanks it at the next shutdown.
    // sessions_loaded_ is what lets persist_sessions() write at all: this is
    // the one place the table is taken over, so this is the one kind of run
    // that may hand it back (see the member's comment for what happens when
    // a CLI run writes).
    sessions_loaded_ = true;
    if (persist_sessions_) {
      try {
        nscapi::core_helper core(get_core(), get_id());
        nscapi::core_helper::storage_map stored;
        if (core.read_storage(kSessionStorageContext, stored)) {
          const auto row = stored.find(kSessionStorageKey);
          if (row != stored.end()) {
            session->import_sessions(session_persistence::parse_sessions(row->second));
          }
        } else {
          // Not the same as no stored sessions. The table was not taken over,
          // so it is not this run's to hand back: written at the next logout
          // or shutdown, the empty table of this run would replace the one
          // that could not be read. Users log in again for now, and the
          // stored sessions are there for the next start.
          sessions_loaded_ = false;
          NSC_LOG_ERROR(
              "Failed to restore web sessions: the stored sessions could not be read. They are left as they are, and sessions of this run are not kept.");
        }
      } catch (const std::exception &e) {
        NSC_LOG_ERROR("Failed to restore web sessions: " + utf8::utf8_from_native(e.what()));
      } catch (...) {
        NSC_LOG_ERROR_EX("restoring web sessions");
      }
    }
    // Revoking has to outlive this process, not just this run: a session
    // logged out now must not come back because the agent was killed before
    // it could write the table at shutdown. So every revocation writes the
    // remaining table straight to disk. The handler is installed only after
    // the import above, so nothing can write the empty table over the stored
    // one, and it is cleared in unloadModule before this object goes away.
    session->set_sessions_revoked_handler([this]() {
      try {
        persist_sessions(true);
      } catch (const std::exception &e) {
        NSC_LOG_ERROR("Failed to persist web sessions after a revocation: " + utf8::utf8_from_native(e.what()));
      } catch (...) {
        NSC_LOG_ERROR_EX("persisting web sessions after a revocation");
      }
    });

    WebLoggerPtr logger(new net::web_server_logger(log_errors, log_info, log_debug));
    // Where an unhandled handler exception goes. The client gets a bare 500;
    // the reason ends up here, in the agent log, rather than being echoed to
    // a caller that need not have authenticated.
    //
    // Installed once. The sink is a process-global std::function and a settings
    // reload re-enters loadModuleEx on the live module while the previous
    // server's worker threads may still be inside internalErrorFromException
    // reading it; reassigning it under them is the reload hazard CLAUDE.md
    // warns about, and Controller.h documents the sink as installed once. The
    // lambda captures nothing and logs through the plugin singleton, so the one
    // installed first stays correct. The destructor uninstalls it.
    //
    // Not gated on normalStart alone: a module first enabled *during* a reload
    // arrives here with reloadStart, and that agent would then have no sink at
    // all - handler exceptions would be answered but never logged.
    if (mode == NSCAPI::normalStart || !Mongoose::Controller::hasErrorSink()) {
      Mongoose::Controller::setErrorSink([](const std::string &message) { NSC_LOG_ERROR(message); });
    }
    server.reset(Server::make_server(logger));
    // The guard line of a dying server thread reaches the log as written.
    server->setThreadReporting("web server", NSC_THREAD_REPORTER);
    // Requests run on a pool, so one slow check over REST does not hold up
    // every other request, the web UI and the metrics endpoint.
    server->setWorkerThreads(static_cast<std::size_t>(threads < 1 ? 1 : threads));
    net::apply_tls_options(*server, tls_version, allowed_ciphers);
    {
      // Falls back rather than refusing to start: the default is the safe
      // side of this setting, and a REST API that is down over a typo in a
      // size would cost more than a cap the operator did not get.
      std::size_t max_request_bytes = Mongoose::Server::kDefaultBodyLimit;
      std::string size_error;
      if (!net::parse_request_size(max_request_size, max_request_bytes, size_error)) {
        // The number the servers hold, not the setting's string parsed again:
        // this path exists because a parse failed.
        max_request_bytes = Mongoose::Server::kDefaultBodyLimit;
        NSC_LOG_ERROR("Ignoring 'max request size = " + max_request_size + "': " + size_error + "; using the default " + net::kDefaultWebMaxRequestSize + ".");
      }
      server->setBodyLimit(max_request_bytes);
    }
    if (cert_missing) {
      NSC_LOG_ERROR("Certificate not found (disabling SSL): " + certificate);
    } else {
      NSC_DEBUG_MSG("Using certificate: " + certificate);
      // A certificate that is present but does not load (no key, a key for
      // another certificate, an unreadable file) must not leave the REST API
      // on plain HTTP: the server refuses to start after a failed setSsl(),
      // and this says why. `allow insecure` covers a *missing* certificate
      // only.
      if (!server->setSsl(certificate, key)) {
        NSC_LOG_ERROR("WEB certificate at '" + certificate +
                      "' (or its key) could not be loaded: refusing to serve the WEB server in cleartext HTTP. Fix the certificate, or remove it and "
                      "set 'allow insecure = true' to accept unencrypted HTTP. The WEB server has NOT been started.");
        // Said once, and nothing built for a server that will not start:
        // start() would refuse the same way after every controller had been
        // registered, and the caller would log a third line pointing at the
        // other two. As NCPAServer does.
        server.reset();
        return true;
      }
    }

    server->registerController(new StaticController(session, path));

    server->registerController(new modules_controller(2, session, get_core(), get_id()));
    server->registerController(new query_controller(2, session, get_core(), get_id()));
    server->registerController(new alias_controller(2, session, get_core(), get_id()));
    server->registerController(new scripts_controller(2, session, get_core(), get_id()));
    server->registerController(new log_controller(2, session, get_core(), get_id()));
    server->registerController(new info_controller(2, session, get_core(), get_id()));
    server->registerController(new tags_controller(2, session, get_core(), get_id()));
    server->registerController(new facts_controller(2, session, get_core(), get_id()));
    server->registerController(new discovery_controller(2, session, get_core(), get_id()));
    server->registerController(new failures_controller(2, session, get_core(), get_id()));
    server->registerController(new diagnostics_controller(2, session, get_core(), get_id()));
    server->registerController(new settings_controller(2, session, get_core(), get_id()));
    server->registerController(new login_controller(2, session));
    server->registerController(new metrics_controller(2, session, get_core(), get_id()));
    server->registerController(new openmetrics_controller(2, session, get_core(), get_id()));
    server->registerController(new exporters_controller(2, session, get_core(), get_id(), exporters_module));
    server->registerController(new metadata_controller(2, session, get_core(), get_id()));
    server->registerController(new metadata_controller(1, session, get_core(), get_id()));
    server->registerController(new events_controller(2, session, events_));
    server->registerController(new events_controller(1, session, events_));
    server->registerController(new results_controller(2, session, results_));
    server->registerController(new results_controller(1, session, results_));

    server->registerController(new modules_controller(1, session, get_core(), get_id()));
    server->registerController(new query_controller(1, session, get_core(), get_id()));
    server->registerController(new alias_controller(1, session, get_core(), get_id()));
    server->registerController(new scripts_controller(1, session, get_core(), get_id()));
    server->registerController(new log_controller(1, session, get_core(), get_id()));
    server->registerController(new info_controller(1, session, get_core(), get_id()));
    server->registerController(new settings_controller(1, session, get_core(), get_id()));
    server->registerController(new login_controller(1, session));

    server->registerController(new api_controller(session));

    server->registerController(new legacy_controller(session, get_core(), get_id(), client));
    server->registerController(new legacy_command_controller(session, get_core(), get_id(), client));

    // Subscribe to every emitted event. Without this the event_store stays
    // empty and the core logs "No handler for event" because the dispatcher
    // routes by exact event name. The wildcard "*" subscription is handled
    // in plugins_list_with_listener::get and gives us a generic drain.
    nscapi::core_helper(get_core(), get_id()).register_event("*");

    // Listen for passive results, but only when asked to. Registering the
    // channel is what makes the agent a submission target for the rest of the
    // daemon; while the cache is off we register nothing, so a submission is
    // refused by the core ("No handler for channel") instead of silently
    // disappearing into a cache nobody can read.
    if (want_results) {
      nscapi::core_helper(get_core(), get_id()).register_channel(result_channel);
      NSC_DEBUG_MSG("Caching passive results submitted to channel " + result_channel + " (mode=" + result_store::mode_name(results_->mode()) + ").");
    } else if (result_enabled) {
      NSC_LOG_ERROR("Passive result cache is enabled but no channel is configured; set channel under /settings/WEB/server/results.");
    } else {
      NSC_DEBUG_MSG("Passive result cache disabled (set enabled=true under /settings/WEB/server/results to turn it on).");
    }

    try {
      if (!server->start("0.0.0.0:" + port)) {
        NSC_LOG_ERROR("The WEB server has NOT been started on port " + port + " (see the error above).");
        return true;
      }
    } catch (const std::exception &e) {
      NSC_LOG_ERROR("Failed to start server: " + utf8::utf8_from_native(e.what()));
      return true;
    } catch (const std::string &e) {
      NSC_LOG_ERROR("Failed to start server: " + e);
      return true;
    }
    NSC_DEBUG_MSG("Loading webserver on port: " + port);
  }
  return true;
}

void WEBServer::prepareShutdown() {
  // Stop the HTTP polling thread (which closes the listening socket) while
  // every peer plugin is still loaded, so any in-flight request that calls
  // into another module can finish cleanly before unloadModule runs.
  try {
    if (server) {
      server->stop();
    }
  } catch (...) {
    NSC_LOG_ERROR_EX("prepare_shutdown");
  }
}

bool WEBServer::unloadModule() {
  bool ok = true;
  try {
    if (auto releaser = Mongoose::stop_and_release(server, NSC_THREAD_REPORTER)) releaser_ = releaser;
  } catch (...) {
    NSC_LOG_ERROR_EX("unload");
    ok = false;
  }
  // Nothing may revoke through the handler from here on: the server is down,
  // and the callback holds `this`.
  session->set_sessions_revoked_handler(nullptr);
  // Persist regardless of how the server stop went - a failure to close the
  // listener is no reason to throw away everybody's session. Like
  // CheckEventLog / CheckLogFile this writes from unloadModule because the
  // core saves nsclient.db right after unloadPlugins() returns
  // (NSClientT::stop_nsclient), so this is the last point at which anything
  // can be handed to it - no flush needed here, that save is the flush.
  // Unlike them, whose per-key rows make an export from an empty map a no-op,
  // the one-row table here makes it a wipe - hence the sessions_loaded_ gate
  // inside persist_sessions().
  try {
    persist_sessions(false);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("Failed to persist web sessions: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    NSC_LOG_ERROR_EX("persisting web sessions");
  }
  return ok;
}

void WEBServer::persist_sessions(const bool flush) {
  // Only a run that took the table over at boot may hand it back. A CLI run,
  // or a load that returned early, never did, and its (empty) table says
  // nothing about the sessions of the service that is still running.
  if (!sessions_loaded_) return;
  // Serialised: a logout writes from the thread serving the request, and two
  // of them at once could otherwise interleave so that the older snapshot is
  // the one left on disk - with the session that was just revoked back in it.
  const boost::mutex::scoped_lock lock(persist_sessions_mutex_);
  // The whole table is one row, replaced wholesale: a session that was
  // revoked (logout, password change) or expired is simply not in the
  // snapshot, so it is not written back, and there is no per-session row left
  // behind to tombstone. With persistence switched off the row is blanked, so
  // a table written by an earlier run does not outlive the setting. The row is
  // bounded by the token cap, and in practice holds a handful of entries: only
  // sessions handed out by /api/v2/login are in it.
  const std::string value = persist_sessions_ ? session_persistence::serialize_sessions(session->export_sessions()) : std::string();
  // private_data: the row binds sessions to users. Hashes only, so not a
  // credential, but not something to hand out either. Transient: see
  // kSessionStorageTtlSeconds.
  nscapi::core_helper core(get_core(), get_id());
  core.put_storage(kSessionStorageContext, kSessionStorageKey, value, true, false, flush,
                   nscapi::core_helper::storage_lifetime::transient(kSessionStorageTtlSeconds));
}

void WEBServer::handleLogMessage(const PB::Log::LogEntry::Entry &message) {
  using namespace boost::posix_time;
  using namespace boost::gregorian;

  error_handler_interface::log_entry entry;
  // The index is assigned by the store, under its lock: numbering here, on
  // whichever thread logged, let two concurrent lines take their numbers in
  // one order and land in the store in the other, and the UI's live log -
  // which asks for "everything after the highest index I have seen" -
  // skipped the lower one for good.
  entry.line = message.line();
  entry.file = message.file();
  entry.message = message.message();
  entry.date = to_simple_string(second_clock::local_time());

  switch (message.level()) {
    case PB::Log::LogEntry_Entry_Level_LOG_CRITICAL:
      entry.type = "critical";
      break;
    case PB::Log::LogEntry_Entry_Level_LOG_DEBUG:
      entry.type = "debug";
      break;
    case PB::Log::LogEntry_Entry_Level_LOG_ERROR:
      entry.type = "error";
      break;
    case PB::Log::LogEntry_Entry_Level_LOG_INFO:
      entry.type = "info";
      break;
    case PB::Log::LogEntry_Entry_Level_LOG_WARNING:
      entry.type = "warning";
      break;
    default:
      entry.type = "unknown";
  }
  session->add_log_message(message.level() == PB::Log::LogEntry_Entry_Level_LOG_CRITICAL || message.level() == PB::Log::LogEntry_Entry_Level_LOG_ERROR, entry);
}

void WEBServer::onEvent(const PB::Commands::EventMessage &request, const std::string & /*buffer*/) {
  if (!events_) return;
  for (const PB::Commands::EventMessage::Request &line : request.payload()) {
    std::map<std::string, std::string> data;
    for (const PB::Common::KeyValue &kv : line.data()) {
      data[kv.key()] = kv.value();
    }
    events_->add(line.event(), data);
  }
}

namespace {
// The submitting host as the header describes it. The sender identifies
// itself by id and lists the hosts it knows about; the interesting name is
// the one matching that id. Not every producer fills in the name (relayed
// submissions often carry only an address), so fall back through address to
// the raw id - an entry must never end up with an empty host, which would
// collapse every sender into one cache key.
std::string resolve_host(const PB::Common::Header &header) {
  const std::string sender = header.sender_id();
  for (const PB::Common::Host &h : header.hosts()) {
    if (h.id() != sender) continue;
    if (!h.host().empty()) return h.host();
    if (!h.address().empty()) return h.address();
  }
  return sender;
}
}  // namespace

void WEBServer::handleNotification(const std::string &channel, const PB::Commands::QueryResponseMessage::Response &request,
                                   PB::Commands::SubmitResponseMessage::Response *response, const PB::Commands::SubmitRequestMessage &request_message) {
  if (!results_ || !results_->is_enabled()) {
    // Unreachable in practice - the channel is only registered while the
    // cache is on - but a submission must never be reported as cached when
    // the store is going to drop it.
    nscapi::protobuf::functions::append_simple_submit_response_payload(response, request.command(), false, "Passive result cache is disabled");
    return;
  }

  result_store::result_entry entry;
  entry.channel = channel;
  entry.host = resolve_host(request_message.header());
  entry.source = request_message.header().sender_id();
  entry.command = request.command();
  entry.alias = request.alias();
  entry.status = nscapi::protobuf::functions::gbp_to_nagios_status(request.result());
  for (const PB::Commands::QueryResponseMessage::Response::Line &line : request.lines()) {
    if (!entry.message.empty()) entry.message += "\n";
    entry.message += line.message();
    if (line.perf_size() > 0) {
      const std::string perf = nscapi::protobuf::functions::build_performance_data(line, nscapi::protobuf::functions::no_truncation);
      if (!perf.empty()) {
        if (!entry.perf.empty()) entry.perf += " ";
        entry.perf += perf;
      }
    }
  }
  {
    const boost::mutex::scoped_lock lock(result_config_mutex_);
    if (entry.host.empty()) entry.host = local_hostname_;
    entry.key = result_key_.format(entry);
  }
  if (entry.key.empty()) {
    // Nothing to file it under: a result with neither alias nor command from
    // a sender that did not name itself. Caching it would silently overwrite
    // the previous such result, so say so instead.
    nscapi::protobuf::functions::append_simple_submit_response_payload(response, request.command(), false, "Result has no cache key, ignoring it");
    return;
  }

  if (!results_->submit(entry)) {
    // The store refused it: switched off between the check above and here, or
    // - far more likely - the lock was still held after the deadline because
    // an HTTP worker is wedged. Either way the result is gone, and saying it
    // was cached would have the submitter believe otherwise.
    NSC_LOG_ERROR("Failed to cache passive result (the result cache is busy or disabled): " + entry.key);
    nscapi::protobuf::functions::append_simple_submit_response_payload(response, request.command(), false, "Result was not cached");
    return;
  }
  NSC_DEBUG_MSG("Cached passive result: " + entry.key);
  nscapi::protobuf::functions::append_simple_submit_response_payload(response, request.command(), true, "Result has been cached");
}

bool WEBServer::cli_add_user(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::variables_map vm;
  po::options_description desc;
  std::string user, password, role;

  desc.add_options()("help", "Show help.")

      ("user", po::value<std::string>(&user), "The username to login as")

          ("password", po::value<std::string>(&password), "The password to login with")

              ("role", po::value<std::string>(&role), "The role to grant to the user")

      ;

  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);

    po::parsed_options parsed = cmd.run();
    po::store(parsed, vm);
    po::notify(vm);

    if (vm.count("help")) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }

    const std::string path = "/settings/WEB/server/users/" + user;

    pf::settings_query q(get_id());
    q.get(path, "password", "");
    q.get(path, "role", "");

    get_core()->settings_query(q.request(), q.response());
    if (!q.validate_response()) {
      nscapi::protobuf::functions::set_response_bad(*response, q.get_response_error());
      return true;
    }
    // Track whether we actually have a fresh plaintext to display to the
    // operator. We never echo a stored hash (it's useless to copy) and we
    // never display an existing on-disk plaintext we didn't change either.
    const bool password_from_cli = vm.count("password") > 0;
    bool password_was_supplied = password_from_cli;
    for (const pf::settings_query::key_values &val : q.get_query_key_response()) {
      if (val.matches(path, "password") && password.empty())
        password = val.get_string();
      else if (val.matches(path, "role") && role.empty())
        role = val.get_string();
    }

    std::stringstream result;
    std::string password_for_display;
    if (password.empty()) {
      result << "WARNING: No password specified using a generated password" << std::endl;
      password = token_store::generate_token(32);
      if (password.empty()) {
        // The CSPRNG failed. Seeding an empty password would be far worse
        // than refusing - it would leave an account whose password is "".
        nscapi::protobuf::functions::set_response_bad(*response, "Failed to generate a password (RNG failure)");
        return true;
      }
      password_for_display = password;
    } else if (password_hash::is_hashed(password)) {
      // Existing on-disk hash; nothing to migrate, nothing to show.
      password_for_display = "(unchanged)";
    } else if (password_was_supplied) {
      // Operator supplied plaintext on the CLI - show it back, then hash.
      password_for_display = password;
    } else {
      // Legacy plaintext sitting on disk - migrate to a hash. We don't echo
      // it back (the operator already has it; rotating it isn't this command's
      // job).
      password_for_display = "(migrated to hash)";
    }
    if (role.empty()) {
      result << "WARNING: No role specified using client" << std::endl;
      role = "client";
    }
    // Warn on the dangerous *permission*, not the role name: resolve the
    // assigned role's grants and warn if it confers `legacy` (a custom role
    // that includes that grant is exactly as powerful as the built-in one).
    {
      const std::string roles_path = "/settings/WEB/server/roles";
      pf::settings_query rq(get_id());
      rq.get(roles_path, role, "");
      get_core()->settings_query(rq.request(), rq.response());
      if (rq.validate_response()) {
        for (const pf::settings_query::key_values &val : rq.get_query_key_response()) {
          if (val.matches(roles_path, role) && grant_confers_legacy(val.get_string())) {
            result << "WARNING: role '" << role
                   << "' grants the 'legacy' permission, which unlocks the deprecated /query/{name} "
                      "endpoint. A user with it can run any registered check or command (including any configured "
                      "external scripts) even without 'queries.execute'. Only use it for a trusted legacy system that "
                      "cannot use the versioned /api/v2/queries endpoints."
                   << std::endl;
          }
        }
      }
    }

    // Hash the per-user password before persisting. The shared
    // /settings/default password is not this command's business; `nscp web
    // password --set` is what rotates (and hashes) that one.
    if (!password_hash::is_hashed(password)) {
      const std::string hashed = password_hash::hash_password(password);
      if (hashed.empty()) {
        nscapi::protobuf::functions::set_response_bad(*response, "Failed to hash password (RNG / KDF failure)");
        return true;
      }
      password = hashed;
    }

    nscapi::protobuf::functions::settings_query s(get_id());
    result << "User " << user << " authenticated by " << password_for_display << " as " << role << std::endl;
    s.set(path, "password", password);
    s.set(path, "role", role);
    s.save();
    get_core()->settings_query(s.request(), s.response());
    if (!s.validate_response()) {
      nscapi::protobuf::functions::set_response_bad(*response, s.get_response_error());
      return true;
    }
    nscapi::protobuf::functions::set_response_good(*response, result.str());
    return true;
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response);
    return true;
  }
}

bool WEBServer::cli_add_role(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::variables_map vm;
  po::options_description desc;
  std::string role, grant;

  desc.add_options()("help", "Show help.")

      ("role", po::value<std::string>(&role), "The role to update grants for")

          ("grant", po::value<std::string>(&grant), "The grants to give to the role")

      ;

  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);

    po::parsed_options parsed = cmd.run();
    po::store(parsed, vm);
    po::notify(vm);

    if (vm.count("help")) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }

    if (role.empty()) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }

    std::stringstream result;

    const std::string path = "/settings/WEB/server/roles";

    pf::settings_query q(get_id());
    q.get(path, role, "");

    get_core()->settings_query(q.request(), q.response());
    if (!q.validate_response()) {
      nscapi::protobuf::functions::set_response_bad(*response, q.get_response_error());
      return true;
    }
    for (const pf::settings_query::key_values &val : q.get_query_key_response()) {
      if (val.matches(path, role) && grant.empty()) {
        grant = val.get_string();
      }
    }

    nscapi::protobuf::functions::settings_query s(get_id());
    result << "Role " << role << std::endl;
    for (const std::string &g : str::utils::split<std::list<std::string> >(grant, ",")) {
      result << " " << g << std::endl;
    }
    if (grant_confers_legacy(grant)) {
      result << "WARNING: this role grants the 'legacy' permission, which unlocks the deprecated "
                "/query/{name} endpoint. A user with it can run any registered check or command (including any "
                "configured external scripts) even without 'queries.execute'. Only use it for trusted legacy systems."
             << std::endl;
    }
    s.set(path, role, grant);
    s.save();
    get_core()->settings_query(s.request(), s.response());
    if (!s.validate_response()) {
      nscapi::protobuf::functions::set_response_bad(*response, s.get_response_error());
      return true;
    }
    nscapi::protobuf::functions::set_response_good(*response, result.str());
    return true;
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response);
    return true;
  }
}

namespace {
// The password comes first: with the key set back and none of its own, the
// admin logs in with the shared password from /settings/default.
const char *const kEnableAdminHint =
    "To use it, give it a password with `nscp web password --set <password> --only-web` first, then run "
    "`nscp settings --path /settings/WEB/server --key \"disable admin user\" --set false`.";
}  // namespace

bool WEBServer::cli_install(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::options_description desc;
  std::string allowed_hosts, cert, key, port, password, existing_admin_password;
  bool was_insecure = false;
  bool admin_was_disabled = false;
  const std::string path = "/settings/WEB/server";
  const std::string admin_path = path + "/users/admin";

  pf::settings_query q(get_id());
  q.get("/settings/default", "allowed hosts", "127.0.0.1");
  q.get("/settings/default", "password", "");
  q.get(path, "certificate", "${certificate-path}/certificate.pem");
  q.get(path, "certificate key", "");
  q.get(path, "port", "8443");
  q.get(path, "allow insecure", false);
  q.get(path, "disable admin user", "");
  // Whether there is an admin row already, which decides whether a re-run that
  // was given no password may write one (see below).
  q.get(admin_path, "password", "");

  get_core()->settings_query(q.request(), q.response());
  if (!q.validate_response()) {
    nscapi::protobuf::functions::set_response_bad(*response, q.get_response_error());
    return true;
  }
  for (const pf::settings_query::key_values &val : q.get_query_key_response()) {
    if (val.matches("/settings/default", "allowed hosts"))
      allowed_hosts = val.get_string();
    else if (val.matches("/settings/default", "password"))
      password = val.get_string();
    else if (val.matches(path, "certificate"))
      cert = val.get_string();
    else if (val.matches(path, "certificate key"))
      key = val.get_string();
    else if (val.matches(path, "port"))
      port = val.get_string();
    else if (val.matches(path, "allow insecure"))
      was_insecure = val.get_bool();
    else if (val.matches(path, "disable admin user"))
      // As the server reads it at start, which takes `yes` too: get_bool() does not.
      admin_was_disabled = nscapi::settings::settings_value::to_bool(val.get_string());
    else if (val.matches(admin_path, "password"))
      existing_admin_password = val.get_string();
  }
  // HTTPS is what install sets up unless the operator asks for cleartext with
  // --insecure. It used to hinge on a `--https` bool_switch, and a bool_switch
  // is stored as false when the flag is absent: a plain `nscp web install`
  // therefore blanked `certificate`, never generated one, and (since the
  // server stopped downgrading to cleartext on its own) left a WEB server that
  // refused to start. The flag is still accepted so scripts keep working.
  bool https_flag = false;
  bool insecure = false;

  bool disable_admin = false;

  // clang-format off
  desc.add_options()("help", "Show help.")
      ("allowed-hosts,h", po::value<std::string>(&allowed_hosts)->default_value(allowed_hosts), "Set which hosts are allowed to connect")
      ("certificate", po::value<std::string>(&cert)->default_value(cert),
        "TLS certificate (PEM) the WEB server presents. The default, ${certificate-path}/certificate.pem, is generated as a "
        "self-signed certificate (key and certificate in the one file) when it does not exist yet.")
      ("certificate-key", po::value<std::string>(&key)->default_value(key),
        "Private key for the certificate, when it is not in the same file as the certificate.")
      ("port", po::value<std::string>(&port)->default_value(port), "Port to use")
      ("password", po::value<std::string>(&password)->default_value(password), "Password to use to authenticate (if none a generated password will be set)")
      ("https", boost::program_options::bool_switch(&https_flag),
        "Serve HTTPS. This is the default, the flag is kept for existing scripts; use --insecure for cleartext HTTP.")
      ("insecure", boost::program_options::bool_switch(&insecure),
        "Serve cleartext HTTP instead of HTTPS: writes `allow insecure = true` and no certificate, and moves the port from "
        "8443 to 8080 when it is the default. Session keys and passwords then travel in clear, so only use this on loopback "
        "or behind a TLS-terminating proxy.")
      ("disable-admin", boost::program_options::bool_switch(&disable_admin),
        "Lock out the built-in admin user. Sets `disable admin user = true` under [/settings/WEB/server] so the "
        "admin account is never seeded and the REST script-upload endpoint has no caller. Does NOT create any user "
        "and is mutually exclusive with --password: add the monitoring user separately with `nscp web add-user`. "
        "Use this when you want WEB metrics / queries exposed but do not want remote reconfiguration to be possible.")
      ;
  // clang-format on

  try {
    po::variables_map vm;
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);

    po::parsed_options parsed = cmd.run();
    po::store(parsed, vm);
    po::notify(vm);

    if (vm.count("help")) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }

    if (https_flag && insecure) {
      nscapi::protobuf::functions::set_response_bad(*response, "--https and --insecure are mutually exclusive.");
      return true;
    }

    // --disable-admin and --password are mutually exclusive: the install
    // command with --disable-admin does not create any user, so a password
    // would have nowhere to go. Refuse explicitly rather than silently
    // dropping the value - an operator who supplied both probably expected
    // one of them to take effect. `defaulted()` is true when the value
    // came from default_value() (which is pre-populated from
    // /settings/default/password); we only error on an explicit user override.
    if (disable_admin && vm.count("password") && !vm["password"].defaulted()) {
      nscapi::protobuf::functions::set_response_bad(
          *response,
          "--password cannot be combined with --disable-admin: the install command does not create a user when admin is disabled. "
          "Run the install without --password, then create a user separately with `nscp web add-user <name> --role monitoring --password <pwd>`.");
      return true;
    }

    std::stringstream result;

    // `--password` is pre-populated from /settings/default/password by
    // default_value() above, so the flag being present says nothing on its
    // own; `defaulted()` is what separates a value the operator typed from
    // the one already on disk.
    const bool password_was_supplied = vm.count("password") && !vm["password"].defaulted();
    bool password_was_generated = false;

    // An earlier --disable-admin, or an `nscp ncpa install --web-user`, stays
    // in force: only the operator setting the key back turns the admin on. So
    // there is no login to generate a password for, and generating one would
    // change the password check_nt and others share.
    if (password.empty() && !disable_admin && !admin_was_disabled) {
      result << "WARNING: No password specified using a generated password" << std::endl;
      password = token_store::generate_token(32);
      if (password.empty()) {
        nscapi::protobuf::functions::set_response_bad(*response, "Failed to generate a password (RNG failure)");
        return true;
      }
      password_was_generated = true;
    }

    nscapi::protobuf::functions::settings_query s(get_id());
    result << "Enabling WEB access from " << allowed_hosts << std::endl;
    s.set("/settings/default", "allowed hosts", allowed_hosts);
    s.set("/modules", "WEBServer", "enabled");
    boost::replace_all(port, "s", "");
    if (insecure) {
      cert = "";
      key = "";
      // Mirror what the server does at start-up with `allow insecure` and no
      // certificate: it moves off the TLS default port so a plain-HTTP
      // listener does not masquerade on the conventional HTTPS port. Writing
      // 8443 here would make the "point your browser to" line below wrong.
      if (port == "8443") {
        port = "8080";
        result << "Using port 8080 instead of the HTTPS default 8443 for cleartext HTTP." << std::endl;
      }
      s.set(path, "allow insecure", "true");
      result << "WARNING: Serving UNENCRYPTED HTTP (allow insecure = true): session keys and passwords are transmitted in clear. "
                "Only use this on loopback or behind a TLS-terminating proxy."
             << std::endl;
      result << "Point your browser to http://localhost:" << port << std::endl;
    } else {
      // An earlier install may have left `certificate` blank (the pre-fix
      // behaviour of this very command, or an --insecure run): HTTPS needs a
      // certificate, so fall back to the default and generate it below. The
      // generated file carries its own key, so a `certificate key` left over
      // from whatever certificate used to be configured would make the server
      // load a key that does not match - the same "installed fine, never
      // starts" symptom by another route. Drop it, and say so.
      if (cert.empty()) {
        cert = "${certificate-path}/certificate.pem";
        if (!key.empty()) {
          result << "Ignoring certificate key " << get_core()->expand_path(key)
                 << ": no certificate was configured, and the default certificate carries its own key." << std::endl;
          key = "";
        }
      }
      // Undo the port move of an earlier --insecure install (8443 -> 8080, see
      // above) when going back to HTTPS, unless --port asked for it: TLS on
      // the conventional cleartext port is not what the operator chose.
      if (was_insecure && port == "8080" && vm["port"].defaulted()) {
        port = "8443";
        result << "Restoring the HTTPS default port 8443 (8080 was set by an earlier --insecure install)." << std::endl;
      }
      const std::string certificate = get_core()->expand_path(cert);
      const std::string certificate_key = get_core()->expand_path(key);
      if (cert == key || key.empty()) {
        result << "Certificate & key: " << certificate << "." << std::endl;
      } else {
        result << "Certificate: " << certificate << std::endl;
        result << "Certificate key: " << certificate_key << std::endl;
      }
      // Generates a self-signed certificate (key and certificate in the one
      // file, readable only by its owner) when the path is the default
      // `.../certificate.pem` and the file does not exist. This command runs
      // under sudo on a packaged Linux host while the service runs as
      // `nsclient`, so a generated file is handed to the owner of the state
      // directory - the service account - or the server would find the
      // certificate unreadable at the next start and refuse to come up.
      std::list<std::string> messages;
      socket_helpers::validate_certificate(certificate, messages, get_core()->expand_path("${data-path}"));
      for (const auto &e : messages) {
        result << "Certificate validation: " << e << std::endl;
      }
      // error_code overloads: a parent this process cannot traverse is a
      // "does not exist" to report, not a filesystem_error to throw.
      boost::system::error_code probe;
      if (!boost::filesystem::is_regular_file(certificate, probe)) {
        result << "WARNING: The certificate " << certificate
               << " does not exist. The WEB server refuses to start without it: place a certificate there, "
                  "point --certificate at the default ${certificate-path}/certificate.pem to have one generated, "
                  "or run `nscp web install --insecure` to accept cleartext HTTP."
               << std::endl;
      } else if (!key.empty() && cert != key && !boost::filesystem::is_regular_file(certificate_key, probe)) {
        result << "WARNING: The certificate key " << certificate_key
               << " does not exist. The WEB server will fail to load its certificate until it does (leave --certificate-key "
                  "empty when the key is in the certificate file, as it is for a generated one)."
               << std::endl;
      }
      // A stale `allow insecure = true` from an earlier --insecure install
      // would silently turn a lost certificate into a cleartext listener.
      s.set(path, "allow insecure", "false");
      result << "Point your browser to https://localhost:" << port << std::endl;
    }
    s.set(path, "certificate", cert);
    s.set(path, "certificate key", key);

    s.set(path, "port", port);

    if (disable_admin) {
      // Monitoring-only install: lock out admin and stop. We do NOT create
      // any user here - the operator must do that explicitly with
      // `nscp web add-user`. Pairing "disable admin" with "auto-create a
      // user" muddles the semantics of the flag, and rejecting --password
      // (above) is part of that: install with --disable-admin only flips
      // the flag, never touches /settings/default/password (which is
      // shared with NRPE/NSCA and may already hold an intentional value),
      // and never writes a user row.
      s.set(path, "disable admin user", "true");

      result << "Admin user disabled (disable admin user = true)." << std::endl;
      result << "No user was created. The WEB server will reject all logins until you add one, e.g.:" << std::endl;
      result << "  nscp web add-user monitoring --role monitoring --password <pwd>" << std::endl;
      result << "Available roles: restricted (checks without arguments, tightest), metrics (scraping only), "
                "monitoring (checks and metrics, recommended), client (adds query listing), full (admin)."
             << std::endl;
    } else if (admin_was_disabled && (!password_was_supplied || password.empty())) {
      // Nothing to log in with, so neither the shared password nor the admin
      // row is touched.
      result << "The admin user is disabled (disable admin user = true under " << path << ") and stays so; no password was set." << std::endl;
      result << kEnableAdminHint << std::endl;
    } else {
      // Default install: rotate /settings/default/password and seed the
      // per-user admin row. Setting the per-user row is required - without
      // it, on next start `ensure_user` only seeds the row when missing,
      // and the boot loop then re-applies the stale on-disk hash over the
      // seeded value, so the new password is silently ignored until the
      // user manually deletes the admin row.
      //
      // The password this command is responsible for - one the operator typed
      // or one it generated - is stored hashed, in the shared default and in
      // the admin row alike. The shared default is read by the WEB seed and by
      // check_nt, which verify through password_hash and so take either form.
      //
      // A value that was merely found on disk is a different matter, and this
      // command does not rewrite it:
      //
      //  * an existing hash is stored as it is - hashing it again would lock
      //    the admin out;
      //  * an existing clear-text value is left in the shared default as it
      //    is. A re-run of `web install` to rotate a certificate has not been
      //    given a password and has no business migrating one; `nscp web
      //    password --set` is what does that, deliberately.
      //
      // The admin row gets the hash when this command owns the password, and
      // when there is no row yet to seed. It must NOT be rewritten on a re-run
      // that was given nothing: `web password --set <B> --only-web` exists to
      // change the admin login on its own, and a later `web install` to rotate
      // a certificate would otherwise put the shared default's value back over
      // it - while printing "Keeping the existing password".
      const bool password_is_ours = password_was_supplied || password_was_generated;
      const bool already_hashed = password_hash::is_hashed(password);
      // A password this command was not given, and that the agent reads from
      // its environment, is not the configuration's to keep: a row seeded
      // from it would be a stored copy of the variable, and would win over
      // the variable from then on. The server logs admin in from the variable
      // at every start instead (see loadModuleEx).
      const bool password_from_environment = !password_is_ours && password_is_overridden(path, "/settings/default");

      std::string stored = password;
      if (!already_hashed) {
        const std::string hashed = password_hash::hash_password(password);
        if (!hashed.empty()) {
          stored = hashed;
        }
        // KDF failure: fall back to the clear text (still verifies).
      }

      if (password_is_ours || already_hashed) {
        s.set("/settings/default", "password", stored);
      }

      // This is the row as the *running* module sees it, and ensure_user() has
      // already seeded one in memory from the shared value, so on a fresh
      // install it reads as existing. That costs nothing: a fresh install is
      // also `password_is_ours`, so the row is written anyway, and if it were
      // not, the next boot seeds it again from the same value. What the check is
      // for is the case that matters - a row an operator has deliberately
      // changed, which a later re-run must not put back.
      const bool admin_row_exists = !existing_admin_password.empty();
      if (!password_from_environment) {
        if (password_is_ours || !admin_row_exists) {
          s.set(admin_path, "password", stored);
        }
        s.set(admin_path, "role", "full");
      }

      if (password_from_environment) {
        result << "The password is set from the agent's environment and is not stored; the admin user logs in with the variable's value." << std::endl;
        if (admin_row_exists) {
          result << "WARNING: " << admin_path << " holds a password of its own, which wins over the variable; remove that section if the variable is to decide."
                 << std::endl;
        }
      } else if (password_is_ours) {
        if (already_hashed) {
          // An operator who passes a value that is already in stored form
          // (copied from another agent) gets it verbatim; there is no clear
          // text here to echo.
          result << "Password stored as given (already in pbkdf2-sha256 form, so it cannot be shown)." << std::endl;
        } else if (admin_was_disabled) {
          result << "Password updated in /settings/default and for the admin user." << std::endl;
        } else {
          result << "Login using this password " << password << std::endl;
        }
      } else if (already_hashed) {
        result << "Keeping the existing password (stored hashed, so it cannot be shown); pass --password to set a new one." << std::endl;
      } else {
        result << "Keeping the existing password, which is stored in clear text; pass --password to set a new one," << std::endl;
        result << "or `nscp web password --set <password>` to store the same one hashed." << std::endl;
      }

      // A password alone does not undo the lockout: the flag may be there to
      // harden the agent, and a re-run of the install from a deployment script
      // must not hand the full-rights login back.
      if (admin_was_disabled) {
        result << "WARNING: The admin user is disabled (disable admin user = true under " << path << ") and stays so: it cannot log in with this password."
               << std::endl;
        result << kEnableAdminHint << std::endl;
      }
    }

    s.save();
    get_core()->settings_query(s.request(), s.response());
    if (!s.validate_response()) {
      nscapi::protobuf::functions::set_response_bad(*response, s.get_response_error());
      return true;
    }
    nscapi::protobuf::functions::set_response_good(*response, result.str());
    return true;
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response, "Failed to install the WEB server");
    return true;
  }
}

bool WEBServer::cli_password(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::variables_map vm;
  po::options_description desc;

  std::string password;
  bool display = false, only_web = false;

  desc.add_options()("help", "Show help.")

      ("set,s", po::value<std::string>(&password),
       "Set the new password. It is stored hashed (pbkdf2-sha256$...) in the shared /settings/default/password, which the WEB admin seed and "
       "check_nt read, and in the admin user's row under /settings/WEB/server/users/admin when that row exists. An agent that also serves NSCA "
       "keeps a clear-text password of its own under /settings/NSCA/server, since NSCA derives its encryption key from the clear text.")

          ("display,d", po::bool_switch(&display), "Display the current configured password (only possible while it is still stored in clear text)")

              ("only-web", po::bool_switch(&only_web),
               "Set the password for the WEB server only (the admin user's row, or the /settings/WEB/server override when no admin row exists) and "
               "leave the shared /settings/default/password alone")

      ;
  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);

    po::parsed_options parsed = cmd.allow_unregistered().run();
    po::store(parsed, vm);
    po::notify(vm);

    if (vm.count("help")) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response);
    return true;
  }

  if (display) {
    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias("WEB", "", "server");

    settings.alias()
        .add_parent("/settings/default")
        .add_key_to_settings()

        .add_password("password", sh::string_key(&password), "PASSWORD", "Password used to authenticate against server")

        ;

    settings.register_all();
    settings.notify();
    if (password.empty())
      nscapi::protobuf::functions::set_response_good(*response, "No password set you will not be able to login");
    else if (password_hash::is_hashed(password))
      nscapi::protobuf::functions::set_response_good(*response,
                                                     "The password is stored hashed and cannot be displayed. Use `nscp web password --set <password>` to replace it.");
    else
      nscapi::protobuf::functions::set_response_good(
          *response, "Current password: " + password +
                         "\nThe password is stored in clear text; `nscp web password --set <password>` stores it hashed (re-setting the same value works).");
  } else if (!password.empty()) {
    // The clear text is hashed here; a value that already carries the hash
    // prefix (copied from another agent) is stored as it is.
    std::string stored = password;
    if (!password_hash::is_hashed(password)) {
      stored = password_hash::hash_password(password);
      if (stored.empty()) {
        nscapi::protobuf::functions::set_response_bad(*response, "Failed to hash password (RNG / KDF failure)");
        return true;
      }
    }

    // Since the admin login checks the per-user row when there is one, the
    // shared key alone would change nothing on an agent that has booted the
    // WEB server before: the row is updated too. Without a row the first
    // boot seeds it from the WEB override or, failing that, the shared key.
    const std::string admin_path = "/settings/WEB/server/users/admin";
    const std::string web_path = "/settings/WEB/server";
    pf::settings_query q(get_id());
    q.get(admin_path, "password", "");
    q.get(admin_path, "role", "");
    q.get(web_path, "password", "");
    q.get(web_path, "disable admin user", "");
    get_core()->settings_query(q.request(), q.response());
    if (!q.validate_response()) {
      nscapi::protobuf::functions::set_response_bad(*response, q.get_response_error());
      return true;
    }
    bool admin_row_exists = false;
    bool web_override_exists = false;
    bool admin_disabled = false;
    for (const pf::settings_query::key_values &val : q.get_query_key_response()) {
      if (val.matches(admin_path, "password") || val.matches(admin_path, "role")) {
        if (!val.get_string().empty()) admin_row_exists = true;
      } else if (val.matches(web_path, "password")) {
        if (!val.get_string().empty()) web_override_exists = true;
      } else if (val.matches(web_path, "disable admin user")) {
        admin_disabled = nscapi::settings::settings_value::to_bool(val.get_string());
      }
    }

    std::stringstream result;
    nscapi::protobuf::functions::settings_query s(get_id());
    // Say what was actually written. Without OpenSSL, hash_password() hands
    // back the clear text, so claiming "stored hashed" there would describe
    // something this build cannot do.
    const std::string how = password_hash::is_hashed(stored) ? " (stored hashed)" : " (stored in clear text: this build has no password hashing)";
    if (!only_web) {
      s.set("/settings/default", "password", stored);
      result << "Password updated" << how << " in /settings/default." << std::endl;
    }
    if (admin_row_exists) {
      s.set(admin_path, "password", stored);
      result << "Password updated" << how << " for the admin user (" << admin_path << ")." << std::endl;
    }
    if (web_override_exists || (only_web && !admin_row_exists)) {
      s.set(web_path, "password", stored);
      result << "Password updated" << how << " in " << web_path << "." << std::endl;
    }

    s.save();
    get_core()->settings_query(s.request(), s.response());
    if (!s.validate_response()) {
      nscapi::protobuf::functions::set_response_bad(*response, s.get_response_error());
      return true;
    }
    if (admin_disabled) {
      result << "WARNING: The admin user is disabled (disable admin user = true under " << web_path
             << "), so this password does not open the web UI until that is set to false." << std::endl;
    }
    result << "Please restart nsclient++ for the change to take effect.";
    nscapi::protobuf::functions::set_response_good(*response, result.str());
  } else {
    nscapi::protobuf::functions::set_response_bad(*response, nscapi::program_options::help(desc));
  }
  return true;
}

void WEBServer::submitMetrics(const PB::Metrics::MetricsMessage &response) const {
  // The two JSON renderings of a snapshot: the flat list of `/api/v2/metrics`,
  // and the per-key metadata that same endpoint serves for `?meta=1`. The
  // OpenMetrics exposition lives in openmetrics_renderer.cpp, because a
  // conformant document has to group samples into families.
  json::object metrics_list, metrics_meta;
  metrics_json::build(metrics_list, &metrics_meta, response);
  std::string open_metrics;
  std::string prometheus_text;
  if (openmetrics_legacy_) {
    // The pre-renderer body carried no metadata at all, so there is nothing
    // for the two formats to disagree about: one body answers both.
    open_metrics = openmetrics::render_legacy(response);
    prometheus_text = open_metrics;
  } else {
    // Sanitising is lossy, so two keys can want the same family name. The
    // renderer keeps the first and hands back a line per metric it dropped;
    // that is a producer bug the operator has to see, not something to hide -
    // but only once, since the same bad key collides again on every snapshot.
    // One walk produces both bodies, so each problem is found once.
    std::vector<std::string> problems;
    const openmetrics::exposition rendered = openmetrics::render_both(response, &problems);
    open_metrics = rendered.openmetrics;
    prometheus_text = rendered.prometheus_text;
    for (const std::string &problem : problems) {
      {
        const boost::mutex::scoped_lock lock(openmetrics_problem_mutex_);
        if (!reported_openmetrics_problems_.insert(problem).second) continue;
      }
      NSC_LOG_ERROR(problem);
    }
  }
  // The metadata half only. `?meta=1` answers with it joined to the flat list
  // - a dashboard that wants to print "12 592 123 904 bytes" needs the value
  // and the unit from the same snapshot - but the join happens where the two
  // are read, so a snapshot is never held twice over.
  session->set_metrics(json::serialize(metrics_list), json::serialize(metrics_meta), open_metrics, prometheus_text);
  client->push_metrics(response);
}

void WEBServer::set_openmetrics_format(const std::string &value) {
  if (value == "legacy") {
    openmetrics_legacy_ = true;
    return;
  }
  if (value != "openmetrics") {
    NSC_LOG_ERROR("Unknown 'openmetrics format' value '" + value + "', expected 'openmetrics' or 'legacy'. Serving the conformant OpenMetrics format.");
  }
  openmetrics_legacy_ = false;
}

void WEBServer::add_user(const std::string &key, const std::string &arg) {
  try {
    users_.add(nscapi::settings_proxy::create(get_id(), get_core()), key, arg);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add user: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add user: " + key);
  }
}

void WEBServer::ensure_role(role_map &roles, const nscapi::settings_helper::settings_registry &settings, const std::string &role_path, const std::string &role,
                            const std::string &value, const std::string &reason, bool seed) {
  // Register the schema every load so the role key carries plugin attribution
  // and type info in the inventory. Without this, restarts after the first
  // boot leave the role as an unregistered raw INI entry: parse_inventory's
  // fallback path then reports type="" and plugins=[] (see
  // service/settings_query_handler.cpp). Only the value-seeding stays gated
  // so we don't overwrite operator-customized grants.
  settings.register_key_string(role_path, role, "Role for " + reason, "Default role for " + reason, value);
  // `seed == false` registers the schema but does not create the role on a
  // fresh install. Used for `legacy`, which is powerful (it unlocks the
  // deprecated /query/{name} query-dispatch endpoint) and
  // should not exist unless an operator adds it deliberately. Existing
  // installs already carry the role in their config, so `roles` contains it
  // by the time this runs and they keep working unchanged.
  if (seed && !roles.contains(role)) {
    roles.add(role, value);
    settings.set_static_key(role_path, role, value);
  }
}

// Whether the password the module resolved - its own `password`, and failing
// that the shared default's - comes from the agent's environment rather than
// its configuration. The module's own key wins when it has a value, stored or
// overridden, so the shared key only counts when the module's is not set.
bool WEBServer::password_is_overridden(const std::string &own_path, const std::string &shared_path) {
  try {
    PB::Settings::SettingsRequestMessage request;
    for (const std::string &path : {own_path, shared_path}) {
      PB::Settings::SettingsRequestMessage::Request *payload = request.add_payload();
      payload->set_plugin_id(get_id());
      payload->mutable_inventory()->mutable_node()->set_path(path);
      payload->mutable_inventory()->mutable_node()->set_key("password");
      payload->mutable_inventory()->set_redact_sensitive(true);
    }
    {
      PB::Settings::SettingsRequestMessage::Request *payload = request.add_payload();
      payload->set_plugin_id(get_id());
      payload->mutable_query()->mutable_node()->set_path(own_path);
      payload->mutable_query()->mutable_node()->set_key("password");
      payload->mutable_query()->set_redact_sensitive(true);
    }
    std::string buffer;
    get_core()->settings_query(request.SerializeAsString(), buffer);
    PB::Settings::SettingsResponseMessage response;
    if (!response.ParseFromString(buffer) || response.payload_size() != 3) return false;
    const auto overridden = [&response](const int i) {
      return response.payload(i).inventory_size() > 0 && !response.payload(i).inventory(0).info().overridden_by().empty();
    };
    if (overridden(0)) return true;
    // Redacted, which is enough to tell a value from none.
    const bool own_is_set = !response.payload(2).query().node().value().empty();
    return !own_is_set && overridden(1);
  } catch (...) {
    return false;
  }
}

void WEBServer::ensure_user(const nscapi::settings_helper::settings_registry &settings, const std::string &path, const std::string &user,
                            const std::string &role, const std::string &password, const std::string &reason) {
  // Gate on the loaded users_ config rather than `session`. The session
  // user table is populated from users_ later inside the normalStart
  // branch, so checking session->has_user here would always be false on
  // load and cause set_static_key to overwrite the on-disk admin row on
  // every startup (silently rotating the password back to whatever the
  // /settings/default/password hash currently is).
  if (users_.has_object(user)) {
    return;
  }
  // First-boot path: seed the user row both in settings (for persistence)
  // and in the session (so it can authenticate this run before the
  // normalStart loop populates session from users_).
  const std::string the_path = path + "/" + user;
  // Nothing to seed from yet. This runs on every module load, including the
  // ones `nscp settings --set` does while a configuration is being put
  // together one key at a time - typically with the module enabled before
  // /settings/default/password is written. Seeding then stored the role, no
  // password (an empty value is not written), and saved the section: a row
  // that exists, so no later start seeded it, and that nothing can log in
  // to. Leave the section alone instead, so the first load that does have a
  // password seeds the whole row.
  if (password.empty()) {
    return;
  }
  // Per-user passwords on disk are stored hashed. The value we were handed
  // is the resolved /settings/default/password (or its WEB override), which
  // is itself a hash on an agent set up by `nscp web install`, and a
  // clear-text value on one where the operator wrote the key by hand; only
  // this per-user slot is migrated, the shared key is left as it is.
  std::string stored = password;
  if (!password_hash::is_hashed(stored)) {
    const std::string hashed = password_hash::hash_password(stored);
    if (!hashed.empty()) {
      stored = hashed;
    }
  }
  // Seed the session with the SAME hash that goes to disk. Handing it the
  // plaintext would have user_manager hash it under a second salt, and a
  // session's credential fingerprint is built from the stored hash - so the
  // sessions of this first run would never match the hash every later boot
  // reads from the INI, and the first restart would log admin out.
  session->add_user(user, role, stored);
  settings.register_key_password(the_path, "password", "Password for " + reason, "Password name for" + reason, stored);
  settings.set_static_key(the_path, "password", stored);
  settings.register_key_string(the_path, "role", "Role for " + reason, "Role name for" + reason, role);
  settings.set_static_key(the_path, "role", role);
}

bool WEBServer::cli_install_ui(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  po::variables_map vm;
  po::options_description desc("install-ui");
  std::string version_arg, from_arg, url_arg;
  bool force = false, dry_run = false;
  desc.add_options()("help", "Show help.")("release-version", po::value<std::string>(&version_arg)->default_value(""),
                                           "Release version of the web bundle to install (defaults to this daemon's version).")(
      "from", po::value<std::string>(&from_arg)->default_value(""), "Install from a local zip instead of downloading. Skips the network entirely.")(
      "url", po::value<std::string>(&url_arg)->default_value(""), "Override the release URL base (default: project's GitHub releases).")(
      "force", po::bool_switch(&force), "Overwrite an existing install.")("dry-run", po::bool_switch(&dry_run),
                                                                          "Report intended actions without touching disk.");
  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);
    po::store(cmd.run(), vm);
    po::notify(vm);
    if (vm.count("help")) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }
    nsclient::web::web_installer installer([this](const std::string &p) { return get_core()->expand_path(p); });
    nsclient::web::web_installer::options opts;
    opts.version = version_arg;
    opts.from_path = from_arg;
    opts.url_base = url_arg;
    opts.force = force;
    opts.dry_run = dry_run;
    std::stringstream out;
    const int rc = installer.install(opts, out);
    if (rc == 0)
      nscapi::protobuf::functions::set_response_good(*response, out.str());
    else
      nscapi::protobuf::functions::set_response_bad(*response, out.str());
    return true;
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, std::string("install-ui: ") + e.what());
    return true;
  }
}

bool WEBServer::cli_uninstall_ui(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  po::variables_map vm;
  po::options_description desc("uninstall-ui");
  bool force = false;
  desc.add_options()("help", "Show help.")("force", po::bool_switch(&force),
                                           "Proceed past a missing manifest (forced uninstall removes nothing manifest-tracked, "
                                           "since by definition we don't know what we installed).");
  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);
    po::store(cmd.run(), vm);
    po::notify(vm);
    if (vm.count("help")) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }
    nsclient::web::web_installer installer([this](const std::string &p) { return get_core()->expand_path(p); });
    std::stringstream out;
    const int rc = installer.uninstall(force, out);
    if (rc == 0)
      nscapi::protobuf::functions::set_response_good(*response, out.str());
    else
      nscapi::protobuf::functions::set_response_bad(*response, out.str());
    return true;
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, std::string("uninstall-ui: ") + e.what());
    return true;
  }
}

bool WEBServer::cli_ui_status(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  po::variables_map vm;
  po::options_description desc("ui-status");
  desc.add_options()("help", "Show help.");
  try {
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);
    po::store(cmd.run(), vm);
    po::notify(vm);
    if (vm.count("help")) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }
    nsclient::web::web_installer installer([this](const std::string &p) { return get_core()->expand_path(p); });
    std::stringstream out;
    const int rc = installer.status(out);
    if (rc == 0)
      nscapi::protobuf::functions::set_response_good(*response, out.str());
    else
      nscapi::protobuf::functions::set_response_bad(*response, out.str());
    return true;
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, std::string("ui-status: ") + e.what());
    return true;
  }
}
