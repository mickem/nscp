// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "session_manager_interface.hpp"

#include <Helpers.h>

#include <boost/algorithm/string.hpp>
#include <boost/asio.hpp>
#include <map>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_plugin_wrapper.hpp>
#include <str/utils.hpp>
#include <string>

#include "error_handler.hpp"

#define NOT_ALLOWED "403 You're not allowed"

inline bool is_basic_auth(const std::string &auth) { return boost::algorithm::starts_with(auth, "Basic "); }
inline bool is_bearer_auth(const std::string &auth) { return boost::algorithm::starts_with(auth, "Bearer "); }
inline bool has_auth_header(Mongoose::Request &request) { return request.hasVariable(HTTP_HDR_AUTH) || request.hasVariable(HTTP_HDR_AUTH_LC); }

// Locate a session token in the request. Tries the secure header variants
// first, then — only for clients whose User-Agent matches the configured
// allowlist — falls back to the legacy `?TOKEN=` / `?__TOKEN=` query
// parameters. The fallback was removed entirely in commit 340b8db1 because
// query-string credentials leak into browser history / proxy logs / Referer
// headers; we re-introduce it gated on User-Agent so Icinga's bundled
// check_nscp_api keeps working without re-exposing the vector to web
// browsers and arbitrary scrapers.
inline std::string find_token(Mongoose::Request &request, const session_manager_interface &session) {
  auto header_token = request.readHeader("TOKEN");
  if (!header_token.empty()) {
    return header_token;
  }
  std::string x_token = request.readHeader("X-Auth-Token");
  if (!x_token.empty()) {
    return x_token;
  }
  const std::string query_token = !request.get("TOKEN").empty() ? request.get("TOKEN") : request.get("__TOKEN");
  if (query_token.empty()) {
    return "";
  }
  const std::string user_agent = request.readHeader("User-Agent");
  if (session.client_allows_legacy_query_auth(user_agent)) {
    NSC_DEBUG_MSG("Accepting legacy query-string token from " + request.getRemoteIp() + " (User-Agent: " + user_agent +
                  ") — this client is on the legacy query-auth allowlist.");
    return query_token;
  }
  NSC_LOG_ERROR("Rejected request from " + request.getRemoteIp() +
                " that supplied the session token as a URL query parameter (?TOKEN= / ?__TOKEN=). "
                "This fallback is disabled because URL parameters leak into browser history, "
                "proxy logs and Referer headers. Send the token in the TOKEN, X-Auth-Token or "
                "Authorization: Bearer header instead, or add this client's User-Agent to "
                "[/settings/WEB/server] 'legacy query auth user agents' if you cannot upgrade it.");
  return "";
}
inline std::string get_auth_header(Mongoose::Request &request) {
  std::string auth = request.readHeader(HTTP_HDR_AUTH);
  if (!auth.empty()) {
    return auth;
  }
  return request.readHeader(HTTP_HDR_AUTH_LC);
}

session_manager_interface::session_manager_interface() : log_data(std::make_unique<error_handler>()) {
  // Safety net for callers that don't go through settings registration
  // (tests, embedded uses). Production always overwrites this via
  // set_legacy_query_auth_user_agents() when the WEB settings are loaded;
  // having the same default here keeps both paths in lockstep.
  set_legacy_query_auth_user_agents(kDefaultLegacyQueryAuthUserAgents);
}

void session_manager_interface::set_legacy_query_auth_user_agents(const std::string &csv) {
  auto list = std::make_shared<std::vector<std::string>>(str::utils::split_trimmed(csv, ","));
  boost::lock_guard<boost::mutex> lock(legacy_query_auth_mutex_);
  legacy_query_auth_user_agents_ = list;
}

bool session_manager_interface::client_allows_legacy_query_auth(const std::string &user_agent) const {
  std::shared_ptr<const std::vector<std::string>> patterns;
  {
    boost::lock_guard<boost::mutex> lock(legacy_query_auth_mutex_);
    patterns = legacy_query_auth_user_agents_;
  }
  if (user_agent.empty() || !patterns || patterns->empty()) return false;
  const std::string ua_lower = boost::algorithm::to_lower_copy(user_agent);
  for (const std::string &pat : *patterns) {
    if (pat.empty()) continue;
    const std::string pat_lower = boost::algorithm::to_lower_copy(pat);
    if (ua_lower.find(pat_lower) != std::string::npos) return true;
  }
  return false;
}

std::string decode_key(const std::string &encoded) { return Mongoose::Helpers::decode_b64(encoded); }

bool session_manager_interface::process_auth_header(const std::string &grant, Mongoose::Request &request, Mongoose::StreamResponse &response) {
  return process_auth_header(grant_options{grant}, request, response);
}

bool session_manager_interface::process_auth_header(const grant_options &grants, Mongoose::Request &request, Mongoose::StreamResponse &response,
                                                    std::string *matched_grant, const bool issue_token) {
  const std::string remote_ip = request.getRemoteIp();
  if (rate_limiter.is_blocked(remote_ip)) {
    NSC_LOG_ERROR("Rate-limited authentication attempt from " + remote_ip);
    response.setCodeForbidden(NOT_ALLOWED);
    return false;
  }
  const std::string auth = get_auth_header(request);
  // Cap the auth header at 8 KiB. Real Basic / Bearer headers are well
  // under 1 KiB; anything larger is a DoS amplifier (b64-decode allocates
  // proportional memory). Capping early avoids spending the decode cost on
  // garbage input.
  static constexpr std::size_t kMaxAuthHeaderBytes = 8 * 1024;
  if (auth.size() > kMaxAuthHeaderBytes) {
    rate_limiter.record_failure(remote_ip);
    NSC_LOG_ERROR("Oversized Authorization header from " + remote_ip + " (" + std::to_string(auth.size()) + " bytes)");
    response.setCodeForbidden(NOT_ALLOWED);
    return false;
  }
  if (is_basic_auth(auth)) {
    const str::utils::token user_and_password = str::utils::split2(decode_key(auth.substr(6)), ":");
    if (!users.validate_user(user_and_password.first, user_and_password.second)) {
      // Single, generic error string. Username is not echoed back and is not
      // logged at error level - that gave attackers a clean username-existence
      // and password-correctness oracle. The rate limiter prevents brute-force.
      rate_limiter.record_failure(remote_ip);
      NSC_LOG_ERROR("Authentication failed for " + remote_ip);
      response.setCodeForbidden(NOT_ALLOWED);
      return false;
    }
    rate_limiter.record_success(remote_ip);
    if (!store_user_in_response(user_and_password.first, response, issue_token)) {
      response.setCodeServerError("500 Failed to issue token");
      return false;
    }
    return can(grants, response, matched_grant);
  }
  if (is_bearer_auth(auth)) {
    const std::string token = auth.substr(7);
    std::string user;
    if (!tokens.validate(token, user)) {
      rate_limiter.record_failure(remote_ip);
      NSC_LOG_ERROR("Authentication failed for " + remote_ip);
      response.setCodeForbidden(NOT_ALLOWED);
      return false;
    }
    rate_limiter.record_success(remote_ip);
    store_session_in_response(token, user, response);
    return can(grants, response, matched_grant);
  }
  NSC_LOG_ERROR("Unknown authentication scheme for " + remote_ip);
  response.setCodeForbidden(NOT_ALLOWED);
  return false;
}

bool session_manager_interface::process_password_header(const std::string &grant, Mongoose::Request &request, Mongoose::StreamResponse &response,
                                                        const std::string &password) {
  return process_password_header(grant_options{grant}, request, response, password);
}

bool session_manager_interface::process_password_header(const grant_options &grants, Mongoose::Request &request, Mongoose::StreamResponse &response,
                                                        const std::string &password, std::string *matched_grant, const bool issue_token) {
  const std::string remote_ip = request.getRemoteIp();
  if (rate_limiter.is_blocked(remote_ip)) {
    NSC_LOG_ERROR("Rate-limited authentication attempt from " + remote_ip);
    response.setCodeForbidden(NOT_ALLOWED);
    return false;
  }
  // Same 8 KiB cap as the Authorization header to keep this from being a
  // cheap DoS amplifier.
  static constexpr std::size_t kMaxPasswordHeaderBytes = 8 * 1024;
  if (password.size() > kMaxPasswordHeaderBytes) {
    rate_limiter.record_failure(remote_ip);
    NSC_LOG_ERROR("Oversized password header from " + remote_ip + " (" + std::to_string(password.size()) + " bytes)");
    response.setCodeForbidden(NOT_ALLOWED);
    return false;
  }
  // The `password` header carries no username; check_nscp_api was
  // designed against the single admin role NSClient exposes. Match that
  // convention so the plugin "just works" with default configurations.
  static const std::string kImplicitUser = "admin";
  if (!users.validate_user(kImplicitUser, password)) {
    rate_limiter.record_failure(remote_ip);
    NSC_LOG_ERROR("Authentication failed for " + remote_ip);
    response.setCodeForbidden(NOT_ALLOWED);
    return false;
  }
  rate_limiter.record_success(remote_ip);
  if (!store_user_in_response(kImplicitUser, response, issue_token)) {
    response.setCodeServerError("500 Failed to issue token");
    return false;
  }
  return can(grants, response, matched_grant);
}

bool session_manager_interface::is_logged_in(const std::string &grant, Mongoose::Request &request, Mongoose::StreamResponse &response) {
  return is_logged_in(grant_options{grant}, request, response);
}

bool session_manager_interface::log_in(const std::string &grant, Mongoose::Request &request, Mongoose::StreamResponse &response) {
  return is_logged_in(grant_options{grant}, request, response, nullptr, true);
}

bool session_manager_interface::is_logged_in(const grant_options &grants, Mongoose::Request &request, Mongoose::StreamResponse &response,
                                             std::string *matched_grant, const bool issue_token) {
  std::list<std::string> errors;
  const boost::asio::ip::address remote = boost::asio::ip::make_address(request.getRemoteIp());
  if (!allowed_hosts.is_allowed(remote, errors)) {
    NSC_LOG_ERROR(allowed_hosts.rejection_message(remote, errors));
    response.setCodeForbidden(NOT_ALLOWED);
    return false;
  }
  if (has_auth_header(request)) {
    return process_auth_header(grants, request, response, matched_grant, issue_token);
  }
  // Legacy `password` HTTP header used by Icinga's check_nscp_api (and any
  // other plugin that follows the same convention). The header carries just
  // the password; the user is implied to be "admin" because that's the
  // single role the plugin was designed against. Same security properties
  // as Basic auth — it's a credential in a header that travels under TLS —
  // so we apply the same rate-limiting and constant-time comparison the
  // Basic auth path uses.
  const std::string password_header = request.readHeader("password");
  if (!password_header.empty()) {
    return process_password_header(grants, request, response, password_header, matched_grant, issue_token);
  }
  const std::string token = find_token(request, *this);
  if (token.empty()) {
    NSC_LOG_ERROR("Rejected connection from: " + request.getRemoteIp() + " due to MISSING TOKEN");
    response.setCodeForbidden(NOT_ALLOWED);
    return false;
  }
  std::string user;
  if (!tokens.validate(token, user)) {
    NSC_LOG_ERROR("Rejected connection from: " + request.getRemoteIp() + " due to invalid token");
    response.setCodeForbidden(NOT_ALLOWED);
    return false;
  }
  store_session_in_response(token, user, response);
  if (!can(grants, response, matched_grant)) {
    NSC_LOG_ERROR("Rejected connection from: " + request.getRemoteIp() + " due to insufficient permissions");
    response.setCodeForbidden(NOT_ALLOWED);
    return false;
  }
  return true;
}

std::list<std::string> session_manager_interface::boot() {
  std::list<std::string> errors;
  allowed_hosts.refresh(errors);
  return errors;
}

bool session_manager_interface::store_user_in_response(const std::string &user, Mongoose::StreamResponse &response, const bool issue_token) {
  if (!issue_token) {
    // No token, no store entry: can() authorises from the request-scoped
    // identity alone, and a caller that re-authenticates on every request has
    // no session to keep. This is what stops a monitoring poll from evicting
    // live UI sessions out of the 4096-entry store.
    response.setContext("uid", user);
    return true;
  }
  const std::string token = tokens.generate_for(user, fingerprint_for_user(user));
  if (token.empty()) {
    // generate_for only returns empty when the CSPRNG failed, or the SHA-256
    // the token is stored under did. token_store deliberately has no logging
    // of its own (nor do grant_store / user_manager) - this is the layer that
    // reports, and refusing here is what makes the fail-closed contract in
    // generate_token() meaningful.
    NSC_LOG_ERROR(
        "SECURITY: refused to issue a session token because OpenSSL failed (the cryptographic RNG or the SHA-256 digest). No session was "
        "created. Authentication will keep failing until OpenSSL is usable again.");
    return false;
  }
  // setContext, not setCookie: this is request-scoped state for the
  // permission check and the login routes, not something the client is meant
  // to store. Emitted as a Set-Cookie it was a second copy of the bearer on
  // every authenticated response, which nothing ever read back - no request
  // path authenticates from a Cookie header - while looking to the next
  // reader like a working session mechanism.
  response.setContext("token", token);
  response.setContext("uid", user);
  return true;
}

void session_manager_interface::store_session_in_response(const std::string &token, const std::string &user, Mongoose::StreamResponse &response) const {
  response.setContext("token", token);
  response.setContext("uid", user);
}

void session_manager_interface::get_user_from_response(const Mongoose::StreamResponse &response, std::string &user, std::string &key) {
  user = response.getContext("uid");
  key = response.getContext("token");
}

bool session_manager_interface::has_grant(const std::string &grant, const Mongoose::StreamResponse &response) {
  const std::string uid = response.getContext("uid");
  if (uid.empty()) {
    // Only consult the "anonymous" grants if anonymous access is explicitly
    // enabled. Without this guard, an operator who configured an
    // `anonymous` role for any reason (often by mistake or for
    // experimentation) would expose every endpoint listed in that role to
    // unauthenticated callers.
    return allow_anonymous_ && tokens.can("anonymous", grant);
  }
  return tokens.can(uid, grant);
}

bool session_manager_interface::can(const std::string &grant, Mongoose::StreamResponse &response) { return can(grant_options{grant}, response); }

bool session_manager_interface::can(const grant_options &grants, Mongoose::StreamResponse &response, std::string *matched_grant) {
  // Any one of the alternatives is enough: a call site listing several is
  // saying "this endpoint is reachable by either privilege", not "both".
  // The first match wins and is handed back through matched_grant, so a
  // caller that needs to know *which* privilege let the request in (the query
  // endpoints, to decide whether arguments are allowed) gets it from this one
  // walk of the grant tree rather than asking again afterwards.
  for (const std::string &grant : grants) {
    if (has_grant(grant, response)) {
      if (matched_grant != nullptr) {
        *matched_grant = grant;
      }
      return true;
    }
  }
  response.setCodeForbidden(NOT_ALLOWED);
  return false;
}

void session_manager_interface::add_user(const std::string &user, const std::string &role, const std::string &password) {
  // Re-adding (or rotating credentials for) an existing user must invalidate
  // any tokens previously issued to them - otherwise a stolen token survives a
  // password change. Persisted sessions are not affected: at boot the user
  // table is populated before import_sessions() runs, and a settings reload
  // re-enters loadModuleEx on the live module without replaying the users.
  tokens.revoke_tokens_for_user(user);
  tokens.add_user(user, role);
  users.add_user(user, password);
}

std::string session_manager_interface::fingerprint_for_user(const std::string &user) const {
  // No user, no credentials to fingerprint - and no hash of "\n" that would
  // read as one.
  if (user.empty() || !users.has_user(user)) return "";
  // The stored password value, not the password: user_manager holds a PBKDF2
  // string (salt included), so this changes on any password change - and, for
  // a plaintext INI password, on every boot, because add_user re-salts it.
  const std::string material = tokens.get_role(user) + "\n" + users.get_hash(user);
  // No hash, no fingerprint. The alternative - the material itself - would
  // copy the stored password value into every token entry, and in a build
  // without OpenSSL that value is the cleartext password. Nothing is lost:
  // such a build persists no sessions (token_store::snapshot), and import
  // refuses a session whose current fingerprint is empty, so the binding is
  // simply not offered rather than offered unsafely.
  return token_store::hash_token(material);
}

std::list<token_store::persisted_session> session_manager_interface::export_sessions() const { return tokens.snapshot(token_store::now()); }

std::size_t session_manager_interface::import_sessions(const std::list<token_store::persisted_session> &sessions) {
  const time_t now = token_store::now();
  std::size_t restored = 0;
  std::size_t from_the_future = 0;
  // One fingerprint per user, not one per row: fingerprint_for_user() runs a
  // SHA-256 and takes the token_store lock, and a table is typically several
  // sessions belonging to the same few users.
  std::map<std::string, std::string> fingerprints;
  for (const token_store::persisted_session &session : sessions) {
    auto cached = fingerprints.find(session.user);
    if (cached == fingerprints.end()) {
      cached = fingerprints.emplace(session.user, fingerprint_for_user(session.user)).first;
    }
    // An empty fingerprint means the user is not configured any more (or this
    // build cannot hash), so the session is not theirs to resume; a different
    // one means their role or password moved while the agent was down, which
    // is exactly the position add_user() revokes for.
    if (cached->second.empty() || session.fingerprint != cached->second) continue;
    token_store::persisted_session record = session;
    if (record.created > now) {
      // The record was written by a run whose clock was ahead of this one's -
      // in practice a host with no battery-backed clock that boots before it
      // has reached an NTP server. Treating it as expired (which is what a
      // future timestamp means for a live session) would drop every stored
      // session on such a host and then blank the table at the next shutdown,
      // losing sessions that are well inside their eight hours. Count the
      // session from now instead: it stays bound to the same credentials, and
      // the worst case is one full expiry window rather than a silent logout.
      record.created = now;
      ++from_the_future;
    }
    if (tokens.restore(record, now)) ++restored;
  }
  if (from_the_future > 0) {
    NSC_LOG_MESSAGE("This host's clock is behind the one that wrote " + std::to_string(from_the_future) +
                    " stored web session(s): they were saved with a timestamp in the future. They have been restored and expire eight hours from now.");
  }
  NSC_DEBUG_MSG("Restored " + std::to_string(restored) + " of " + std::to_string(sessions.size()) + " stored web sessions");
  return restored;
}

bool session_manager_interface::validate_user(const std::string &user, const std::string &password) { return users.validate_user(user, password); }

bool session_manager_interface::has_user(const std::string &user) const { return users.has_user(user); }

void session_manager_interface::add_grant(const std::string &role, const std::string &grant) {
  // Refuse to register an `anonymous` role unless explicitly allowed. This
  // is the partner check to `can()`: even if an operator writes
  //   [/settings/WEB/server/roles] anonymous = something
  // by mistake, the role is silently ignored and a clear log line tells
  // them to flip `allow anonymous access = true` if it was deliberate.
  if (role == "anonymous" && !allow_anonymous_) {
    NSC_LOG_ERROR("Refusing to register 'anonymous' role: anonymous access is disabled. Set [/settings/WEB/server] 'allow anonymous access = true' to enable.");
    return;
  }
  tokens.add_grant(role, grant);
}

std::string session_manager_interface::get_metrics_v2() { return metrics_store.get_list(); }
std::string session_manager_interface::get_metrics_v2_described() { return metrics_store.get_described(); }
std::string session_manager_interface::get_open_metrics() { return metrics_store.get_openmetrics(); }
std::string session_manager_interface::get_prometheus_metrics() { return metrics_store.get_prometheus_text(); }
void session_manager_interface::set_metrics(const std::string &metrics_list, const std::string &metrics_metadata, const std::string &open_metrics,
                                            const std::string &prometheus_metrics) {
  metrics_store.set_list(metrics_list, metrics_metadata);
  metrics_store.set_openmetrics(open_metrics, prometheus_metrics);
}

void session_manager_interface::add_log_message(const bool is_error, const error_handler_interface::log_entry &entry) const {
  log_data->add_message(is_error, entry);
}
error_handler_interface *session_manager_interface::get_log_data() const { return log_data.get(); }

error_handler_interface::log_view session_manager_interface::get_log_view(const Mongoose::StreamResponse &response) const {
  std::string user, token;
  get_user_from_response(response, user, token);
  error_handler_interface::log_view view;
  if (!token.empty()) {
    tokens.get_log_view(token, view);
    return view;
  }
  const boost::lock_guard<boost::mutex> lock(user_log_views_mutex_);
  const auto cit = user_log_views_.find(user);
  return cit == user_log_views_.end() ? view : cit->second;
}

void session_manager_interface::clear_log(const Mongoose::StreamResponse &response) {
  error_handler_interface::log_view view;
  if (!log_data->view_from_now(view)) return;
  std::string user, token;
  get_user_from_response(response, user, token);
  if (!token.empty()) {
    tokens.set_log_view(token, view);
    return;
  }
  const boost::lock_guard<boost::mutex> lock(user_log_views_mutex_);
  user_log_views_[user] = view;
}

void session_manager_interface::set_allowed_hosts(const std::string &host) { allowed_hosts.set_source(host); }
void session_manager_interface::set_allowed_hosts_settings_path(const std::string &path) { allowed_hosts.set_settings_path(path); }
void session_manager_interface::set_allowed_hosts_cache(const bool value) { allowed_hosts.cached = value; }

bool session_manager_interface::is_allowed(const std::string &ip) {
  std::list<std::string> errors;
  return allowed_hosts.is_allowed(boost::asio::ip::make_address(ip), errors);
}

bool session_manager_interface::validate_token(const std::string &token) { return tokens.is_valid(token); }

void session_manager_interface::revoke_token(const std::string &token) {
  tokens.revoke(token);
  notify_sessions_revoked();
}

void session_manager_interface::revoke_tokens_for_user(const std::string &user) {
  tokens.revoke_tokens_for_user(user);
  notify_sessions_revoked();
}

void session_manager_interface::set_sessions_revoked_handler(std::function<void()> handler) {
  std::shared_ptr<const std::function<void()>> published;
  if (handler) {
    published = std::make_shared<const std::function<void()>>(std::move(handler));
  }
  boost::lock_guard<boost::mutex> lock(sessions_revoked_mutex_);
  sessions_revoked_handler_ = published;
}

void session_manager_interface::notify_sessions_revoked() const {
  std::shared_ptr<const std::function<void()>> handler;
  {
    boost::lock_guard<boost::mutex> lock(sessions_revoked_mutex_);
    handler = sessions_revoked_handler_;
  }
  // Outside the lock, and outside the token_store lock the revoke above
  // released: the handler reads the whole table back out.
  if (handler) (*handler)();
}

std::string session_manager_interface::generate_token(const std::string &user) { return tokens.generate_for(user, fingerprint_for_user(user)); }
