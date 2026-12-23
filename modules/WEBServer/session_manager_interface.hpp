// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <Request.h>
#include <StreamResponse.h>

#include <boost/thread/mutex.hpp>
#include <cstddef>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <net/auth_rate_limiter.hpp>
#include <net/socket/allowed_hosts.hpp>
#include <string>
#include <vector>

#include "error_handler_interface.hpp"
#include "metrics_handler.hpp"
#include "token_store.hpp"
#include "user_manager.h"
struct session_manager_interface {
 private:
  std::unique_ptr<error_handler_interface> log_data;

  metrics_handler metrics_store;
  token_store tokens;
  socket_helpers::allowed_hosts_manager allowed_hosts;
  user_manager users;
  auth_rate_limiter rate_limiter;
  // The "anonymous" role is a deliberate opt-in to expose endpoints without
  // authentication. Default false: any role named `anonymous` registered via
  // settings is silently ignored, and `can()` does not consult the anonymous
  // grant table when no user is logged in. An operator who genuinely wants
  // anonymous access has to flip this on AND register the role - one
  // accidental knob is not enough to expose anything.
  bool allow_anonymous_ = false;

  // Case-insensitive substrings matched against a request's User-Agent. When
  // any pattern matches, the request is allowed to authenticate via the
  // legacy `?password=...` / `?TOKEN=...` query-string mechanism that was
  // otherwise removed for security (commit 340b8db1). Defaults to
  // {kDefaultLegacyQueryAuthUserAgents} so that Icinga's bundled
  // check_nscp_api keeps working without forcing every integration site to
  // update their plugin in lockstep with NSClient. Set to an empty list to
  // disable the fallback entirely.
  // Replaced whole on a settings reload while requests read it: published
  // as an immutable list behind a mutex-protected pointer.
  std::shared_ptr<const std::vector<std::string>> legacy_query_auth_user_agents_;
  mutable boost::mutex legacy_query_auth_mutex_;

  // Called right after a session has been revoked, so the owner of the store
  // can write the now-smaller table back to disk. Installed by WEBServer once
  // the table has been taken over at boot, cleared before the module goes
  // away. Published behind a mutex because a request thread revokes while the
  // lifecycle thread installs or clears.
  std::shared_ptr<const std::function<void()>> sessions_revoked_handler_;
  mutable boost::mutex sessions_revoked_mutex_;

  // The log views of callers that have no session because they send their
  // password on every request, by user name. A session's view lives with its
  // token instead. Bounded by the number of configured users.
  std::map<std::string, error_handler_interface::log_view> user_log_views_;
  mutable boost::mutex user_log_views_mutex_;

  // Run the handler, if one is installed. Never called with a token_store
  // lock held - the handler reads the whole table back out.
  void notify_sessions_revoked() const;

 public:
  // A set of alternative grants: the caller is authorised when the role
  // confers ANY of them. The query endpoints use it to accept either the
  // full `queries.execute` grant or the argument-less
  // `queries.execute.noargs` one (see query_controller).
  typedef std::vector<std::string> grant_options;

  // The single source of truth for the default allowlist. Used both by the
  // settings layer (so `show-default` reports it accurately) and by the
  // constructor (so `session_manager_interface` constructed without going
  // through settings registration — e.g. in tests — still has Icinga
  // working out of the box). Keeping the literal in one place keeps the
  // two paths from drifting apart.
  static constexpr const char *kDefaultLegacyQueryAuthUserAgents = "Icinga/check_nscp_api";

  session_manager_interface();

  // `issue_token` decides whether a successful Basic / `password`-header
  // authentication also mints a session token and inserts it in the store.
  //
  // It used to happen on every such request, not only on the login routes, so
  // an Icinga check_nscp_api poll minted one per check. The store evicts the
  // oldest live entry at 4096: a host running 20 checks a minute filled it in
  // about three and a half hours and then evicted the operator's UI session
  // within minutes, and any authenticated user of any role could do the same
  // deliberately in 4096 requests. Only the login route needs a token handed
  // back; every other route needs the uid context, which is what can() reads.
  bool process_auth_header(const std::string &grant, Mongoose::Request &request, Mongoose::StreamResponse &response);
  bool process_auth_header(const grant_options &grants, Mongoose::Request &request, Mongoose::StreamResponse &response, std::string *matched_grant = nullptr,
                           bool issue_token = false);
  // Handle the legacy `password` HTTP header used by Icinga's
  // check_nscp_api (and any client that follows the same convention). The
  // header carries the password only; the user is implied to be "admin".
  // Applies the same rate-limit / constant-time-compare guards as
  // process_auth_header.
  bool process_password_header(const std::string &grant, Mongoose::Request &request, Mongoose::StreamResponse &response, const std::string &password);
  bool process_password_header(const grant_options &grants, Mongoose::Request &request, Mongoose::StreamResponse &response, const std::string &password,
                               std::string *matched_grant = nullptr, bool issue_token = false);
  bool is_logged_in(const std::string &grant, Mongoose::Request &request, Mongoose::StreamResponse &response);
  // When matched_grant is given it receives the alternative which authorised
  // the call, so a call site can branch on the privilege it was granted
  // without walking the (mutex-guarded) grant tree a second time.
  bool is_logged_in(const grant_options &grants, Mongoose::Request &request, Mongoose::StreamResponse &response, std::string *matched_grant = nullptr,
                    bool issue_token = false);
  // The login routes: authenticate and, for a Basic / `password`-header
  // caller, hand back a fresh session token. Every other route authenticates
  // without adding to the token store - see process_auth_header.
  bool log_in(const std::string &grant, Mongoose::Request &request, Mongoose::StreamResponse &response);

  bool is_allowed(const std::string &ip);

  bool validate_token(const std::string &token);
  void revoke_token(const std::string &token);
  void revoke_tokens_for_user(const std::string &user);
  // Install (or, with an empty function, remove) the callback that runs after
  // a revocation. A revoked session has to stop working for good, not only
  // until the next restart, so whoever persists the table registers here and
  // writes it out again. The handler runs on the thread that revoked, which
  // for a logout is the thread serving the request.
  void set_sessions_revoked_handler(std::function<void()> handler);
  std::string generate_token(const std::string &user);

  std::string get_metrics_v2();
  // `/api/v2/metrics?meta=1`: the same keys and values, each with what the
  // producer said the metric means.
  std::string get_metrics_v2_described();
  std::string get_open_metrics();
  std::string get_prometheus_metrics();
  void set_metrics(const std::string &metrics_list, const std::string &metrics_metadata, const std::string &open_metrics,
                   const std::string &prometheus_metrics);

  void add_log_message(bool is_error, const error_handler_interface::log_entry &entry) const;
  error_handler_interface *get_log_data() const;
  // What the authenticated caller of this request sees of the log.
  error_handler_interface::log_view get_log_view(const Mongoose::StreamResponse &response) const;
  // Clear the log for the authenticated caller of this request, and for nobody
  // else: their session if they have one, otherwise their user.
  void clear_log(const Mongoose::StreamResponse &response);

  void set_allowed_hosts(const std::string &host);
  // Where `allowed hosts` is configured, for the rejection message.
  void set_allowed_hosts_settings_path(const std::string &path);
  void set_allowed_hosts_cache(bool value);
  void set_allow_anonymous(bool value) { allow_anonymous_ = value; }
  void set_auth_rate_limit_max_failures(int value) { rate_limiter.set_max_failures(value); }
  void set_auth_rate_limit_block_seconds(int value) { rate_limiter.set_block_seconds(value); }

  // Comma-separated list of substrings; clients whose User-Agent header
  // contains any of these (case-insensitive) are permitted to use the legacy
  // query-string credential / token fallback. Empty string disables it.
  void set_legacy_query_auth_user_agents(const std::string &csv);

  // Returns true when the given User-Agent matches any configured pattern,
  // i.e. when this client is allowed to pass credentials/token in the query
  // string. Public so legacy_controller can apply the same check at the
  // endpoint level.
  bool client_allows_legacy_query_auth(const std::string &user_agent) const;

  // A value that changes whenever the credentials a session was authorised
  // against change: SHA-256 of the user's role, a newline, and the password
  // value user_manager stores for them (hex); "" when this build cannot hash.
  // Recording it on the token is what makes a password or role change
  // invalidate that user's sessions even across a restart, when the in-memory
  // map that revoke_tokens_for_user walks is long gone.
  //
  // CAVEAT: a plaintext password in the INI is re-salted by
  // user_manager::add_user on every boot, so its PBKDF2 string - and with it
  // the fingerprint - differs on each start and those sessions do NOT survive
  // a restart. A password already stored hashed (what the first boot writes
  // for `admin`, and what `nscp web add-user` migrates a cleartext one to) is
  // stable and its sessions do survive.
  std::string fingerprint_for_user(const std::string &user) const;

  // Every live session, in the form that goes into the core storage. Every
  // one is a session a client holds, since only log_in() mints a token. Only
  // token hashes leave the process - see token_store::snapshot.
  std::list<token_store::persisted_session> export_sessions() const;

  // Put previously exported sessions back, dropping any whose user is now
  // unknown, whose credential fingerprint no longer matches, or which has
  // expired. A session dated in the future - this host's clock is behind the
  // one that wrote it - is restored with its age reset rather than dropped.
  // Returns how many were restored.
  std::size_t import_sessions(const std::list<token_store::persisted_session> &sessions);

  std::list<std::string> boot();
  bool validate_user(const std::string &user, const std::string &password);
  // Returns false when no session could be created (CSPRNG failure); the
  // caller must not treat the request as authenticated.
  // With `issue_token` false only the `uid` context is set, which is all can()
  // consults; no entry is added to the token store and the call cannot fail.
  bool store_user_in_response(const std::string &user, Mongoose::StreamResponse &response, bool issue_token = true);
  void store_session_in_response(const std::string &token, const std::string &user, Mongoose::StreamResponse &response) const;
  bool can(const std::string &grant, Mongoose::StreamResponse &response);
  // Satisfied by any one of the alternatives; matched_grant, when given,
  // receives the one that did.
  bool can(const grant_options &grants, Mongoose::StreamResponse &response, std::string *matched_grant = nullptr);
  // Non-mutating privilege test: unlike can() it never writes a 403 into the
  // response. The building block of can(), and usable on its own where a call
  // site must ask about a privilege the caller may legitimately lack.
  bool has_grant(const std::string &grant, const Mongoose::StreamResponse &response);
  static void get_user_from_response(const Mongoose::StreamResponse &response, std::string &user, std::string &key);
  void add_user(const std::string &user, const std::string &role, const std::string &password);
  bool has_user(const std::string &user) const;
  void add_grant(const std::string &role, const std::string &grant);
};
