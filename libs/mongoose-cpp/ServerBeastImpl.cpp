// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "ServerBeastImpl.h"

#include <openssl/ssl.h>

#include <algorithm>
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <boost/asio/buffer.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/dispatch.hpp>
#include <boost/asio/error.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/spawn.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/thread/thread.hpp>
#include <boost/version.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <net/tls_versions.hpp>
#include <nsclient/nsclient_exception.hpp>
#include <string>
#include <threads/guarded_io_context.hpp>
#include <utility>

#include "Helpers.h"
#include "Request.h"
#include "Response.h"
#include "cert_loader.h"

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = boost::beast::http;
using tcp = boost::asio::ip::tcp;

namespace {

// boost::asio::spawn's completion-token form — spawn(ex, fn, token) — was
// introduced in Boost 1.80. Older Boost (RHEL/Rocky 9 ships 1.75) only has
// the legacy spawn(ex, fn, attributes) overload, which has no completion
// token, so passing asio::detached there fails to compile. Centralize the
// difference here; every spawn in this file is a fire-and-forget coroutine.
// `ctx` is the io_context or an executor (a connection's strand).
template <typename Context, typename Fn>
void spawn_detached(Context&& ctx, Fn&& fn) {
#if BOOST_VERSION >= 108000
  asio::spawn(std::forward<Context>(ctx), std::forward<Fn>(fn), asio::detached);
#else
  asio::spawn(std::forward<Context>(ctx), std::forward<Fn>(fn));
#endif
}

struct BindEndpoint {
  bool tls = false;
  std::string host;
  unsigned short port = 0;
};

// Parse the mongoose-style bind URL ("https://0.0.0.0:8443",
// "http://127.0.0.1:8080", a bare "host:port", or an IPv6 address in
// brackets: "[::1]:5693", as mongoose takes it). Throws nsclient_exception on
// malformed input (caller catches and logs).
BindEndpoint parse_bind(const std::string& bind) {
  BindEndpoint ep;
  std::string s = bind;
  if (boost::algorithm::starts_with(s, "https://")) {
    ep.tls = true;
    s.erase(0, 8);
  } else if (boost::algorithm::starts_with(s, "http://")) {
    s.erase(0, 7);
  } else if (boost::algorithm::starts_with(s, "tcp://")) {
    s.erase(0, 6);
  }
  const auto slash = s.find('/');
  if (slash != std::string::npos) s.erase(slash);
  std::string bracketed_host;
  if (!s.empty() && s[0] == '[') {
    const auto close = s.find(']');
    if (close == std::string::npos) throw nsclient::nsclient_exception("Invalid bind '" + bind + "': unterminated '['");
    bracketed_host = s.substr(1, close - 1);
    if (bracketed_host.empty()) throw nsclient::nsclient_exception("Invalid bind '" + bind + "': empty address in brackets");
    s.erase(0, close + 1);
    if (!s.empty() && s[0] != ':') throw nsclient::nsclient_exception("Invalid bind '" + bind + "': expected ':' after ']'");
  }
  const auto colon = s.rfind(':');
  if (colon == std::string::npos) {
    ep.host = s;
    ep.port = ep.tls ? 443 : 80;
  } else {
    ep.host = s.substr(0, colon);
    unsigned long port_value = 0;
    try {
      std::size_t consumed = 0;
      port_value = std::stoul(s.substr(colon + 1), &consumed);
      // Reject "8443abc" — stoul stops at the first non-digit but we
      // require the whole port substring to be numeric.
      if (consumed != s.size() - colon - 1) {
        throw std::invalid_argument("trailing garbage in port");
      }
    } catch (const std::exception& e) {
      throw nsclient::nsclient_exception("Invalid port in bind '" + bind + "': " + e.what());
    }
    // Catches both >65535 and the silent narrowing-truncation that the
    // old `static_cast<unsigned short>(stoul(...))` would have done.
    if (port_value > 65535U) {
      throw nsclient::nsclient_exception("Port " + std::to_string(port_value) + " out of range (0..65535) in bind '" + bind + "'");
    }
    ep.port = static_cast<unsigned short>(port_value);
  }
  if (!bracketed_host.empty()) ep.host = bracketed_host;
  if (ep.host.empty()) ep.host = "0.0.0.0";
  return ep;
}

// Build a Mongoose::Request from a Beast HTTP request. Method overrides
// (X-HTTP-Method-Override, only when `method_override` is set) and URL/query
// split match the mongoose implementation in
// ServerMongooseImpl.cpp:onHttpRequest so controllers see identical input on
// either backend.
Mongoose::Request beast_to_request(const http::request<http::string_body>& req, const std::string& remote_ip, const bool is_ssl, const bool method_override) {
  std::string target(req.target().begin(), req.target().end());
  std::string url = target;
  std::string query;
  const auto qpos = target.find('?');
  if (qpos != std::string::npos) {
    url = target.substr(0, qpos);
    query = target.substr(qpos + 1);
  }

  std::string method(req.method_string());

  Mongoose::Request::headers_type headers;
  for (const auto& field : req) {
    std::string name(field.name_string());
    std::string value(field.value());
    headers[name] = value;
  }

  // Case-insensitive full-name match, matching ServerMongooseImpl. headers_type
  // is an ordinary case-sensitive map (see L13 in the security review for the
  // general problem), so this scans rather than relying on find().
  //
  // Scanned over `req` rather than `headers`: the map above collapses repeated
  // fields to the last value and folds nothing by case, so it cannot tell a
  // single override from several. A repeated override is ambiguous and is
  // dropped, not resolved - if this backend picked "first wins" while the
  // mongoose backend picked "last wins", a proxy ACL that classifies by method
  // could be bypassed by sending both.
  std::string override_value;
  std::size_t override_count = 0;
  for (const auto& field : req) {
    if (!boost::algorithm::iequals(std::string(field.name_string()), "X-HTTP-Method-Override")) continue;
    std::string value(field.value());
    if (value.empty()) continue;
    override_value = std::move(value);
    override_count++;
  }
  if (method_override && override_count == 1) {
    method = override_value;
  }

  return {remote_ip, is_ssl, std::move(method), std::move(url), std::move(query), std::move(headers), req.body()};
}

// Translate a Mongoose::Response into a Beast response. Mirrors the
// header / cookie / Content-Type defaults emitted by
// ServerMongooseImpl::onHttpRequest, including the SameSite=None +
// Secure RFC 6265bis guard (covered by the existing Server_test cases).
void mongoose_to_beast(Mongoose::Response& src, http::response<http::string_body>& dst, const bool is_ssl) {
  dst.result(static_cast<unsigned>(src.getCode()));
  dst.body() = src.getBody();

  bool has_content_type = false;
  for (const auto& kv : src.get_headers()) {
    // Defense against HTTP response splitting: a controller that ever
    // reflects user input into a header name or value would otherwise
    // let an attacker inject CR/LF and forge a second header (or even a
    // second response). Drop the entire header pair if either side
    // contains CR or LF — mongoose's wrapper has the same gap, this
    // closes it in the new backend.
    if (kv.first.find_first_of("\r\n") != std::string::npos) continue;
    if (kv.second.find_first_of("\r\n") != std::string::npos) continue;
    dst.insert(kv.first, kv.second);
    if (kv.first == "Content-Type") has_content_type = true;
  }

  for (const auto& entry : src.get_cookies()) {
    const std::string& name = entry.first;
    const std::string& value = entry.second.first;
    const Mongoose::Response::cookie_attrs& a = entry.second.second;
    if (name.empty() || name.find_first_of("\r\n;= \t") != std::string::npos) continue;
    if (value.find_first_of("\r\n;") != std::string::npos) continue;
    // path and same_site are emitted into the Set-Cookie header verbatim, and
    // Response::setCookie() stores them unsanitized — so a controller could
    // smuggle CR/LF (response splitting) or ';' (forged extra attributes)
    // through them. Drop the whole cookie if either is tainted.
    if (a.path.find_first_of("\r\n;") != std::string::npos) continue;
    if (a.same_site.find_first_of("\r\n;") != std::string::npos) continue;
    if (boost::algorithm::iequals(a.same_site, "None") && !(a.secure && is_ssl)) continue;

    std::string cookie = name + "=" + value + "; Path=" + (a.path.empty() ? "/" : a.path);
    if (a.max_age >= 0) cookie += "; Max-Age=" + std::to_string(a.max_age);
    if (a.http_only) cookie += "; HttpOnly";
    if (a.secure && is_ssl) cookie += "; Secure";
    if (!a.same_site.empty()) cookie += "; SameSite=" + a.same_site;
    // `insert` (not `set`) so multiple Set-Cookie headers are preserved
    // verbatim — matches mongoose, which emits each one as its own line.
    dst.insert(http::field::set_cookie, cookie);
  }

  if (src.getCode() == 200 && !has_content_type) dst.set(http::field::content_type, "application/json");
  if (src.getCode() > 299 && !has_content_type) dst.set(http::field::content_type, "text/plain");
  dst.prepare_payload();
}

}  // namespace

namespace Mongoose {

ServerBeastImpl::ServerBeastImpl(WebLoggerPtr logger) : logger_(std::move(logger)) {
  // Keep the io_context alive after start() spawns the accept coroutine
  // but before the first work has been queued onto it. Released in stop().
  work_guard_ = std::make_unique<asio::executor_work_guard<asio::io_context::executor_type>>(ioc_.get_executor());
}

ServerBeastImpl::~ServerBeastImpl() {
  ServerBeastImpl::stop();
  for (const Controller* c : controllers_) delete c;
  controllers_.clear();
}

bool ServerBeastImpl::setSsl(std::string& certificate, std::string& key) {
  if (!threads_.empty()) {
    // ssl_ctx_ is built once in start() from the then-current PEM
    // strings. Mutating cert_pem_/key_pem_ now wouldn't reach the live
    // SSL context. Refuse to silently mislead the caller.
    logger_->log_error("setSsl() called after start() — ignored; restart the server to apply a new certificate");
    return false;
  }
  try {
    auto cert_and_key = cert_loader::load_certificates(certificate, key);
    cert_pem_ = std::move(cert_and_key.first);
    key_pem_ = std::move(cert_and_key.second);
  } catch (const nsclient::nsclient_exception& e) {
    logger_->log_error("Failed to load certificates: " + e.reason());
    cert_pem_.clear();
    key_pem_.clear();
    ssl_failed_ = true;
    return false;
  }
  ssl_failed_ = cert_pem_.empty() || key_pem_.empty();
  return !ssl_failed_;
}

void ServerBeastImpl::registerController(Controller* controller) {
  std::lock_guard<std::mutex> g(controllers_mu_);
  controllers_.push_back(controller);
}

void ServerBeastImpl::setWorkerThreads(const std::size_t threads) {
  if (!threads_.empty()) {
    logger_->log_error("setWorkerThreads() called after start() — ignored; restart the server to apply");
    return;
  }
  worker_threads_ = threads == 0 ? 1 : threads;
}

void ServerBeastImpl::setThreadReporting(const std::string& thread_name, thread_reporter reporter) {
  if (!threads_.empty()) {
    logger_->log_error("setThreadReporting() called after start() — ignored; restart the server to apply");
    return;
  }
  thread_name_ = thread_name;
  thread_reporter_ = std::move(reporter);
}

bool ServerBeastImpl::isServerThread() const {
  const std::lock_guard<std::mutex> lock(thread_ids_mu_);
  return thread_ids_.count(boost::this_thread::get_id()) > 0;
}

void ServerBeastImpl::setAcceptFilter(accept_filter filter) {
  if (!threads_.empty()) {
    logger_->log_error("setAcceptFilter() called after start() — ignored; restart the server to apply");
    return;
  }
  accept_filter_ = std::move(filter);
}

void ServerBeastImpl::setMethodOverride(const bool allow) {
  if (!threads_.empty()) {
    logger_->log_error("setMethodOverride() called after start() — ignored; restart the server to apply");
    return;
  }
  method_override_ = allow;
}

void ServerBeastImpl::setBodyLimit(std::size_t bytes) {
  if (!threads_.empty()) {
    logger_->log_error("setBodyLimit() called after start() — ignored; restart the server to apply");
    return;
  }
  body_limit_ = bytes;
}

void ServerBeastImpl::setTlsOptions(const std::string& tls_version, const std::string& ciphers) {
  if (!threads_.empty()) {
    logger_->log_error("setTlsOptions() called after start() — ignored; restart the server to apply");
    return;
  }
  if (!tls_version.empty()) tls_version_ = tls_version;
  ciphers_ = ciphers;
}

namespace {
// Resolve a `tls version` spec into an OpenSSL min/max pair, from the same
// table the NRPE and NSCA listeners read (<net/tls_versions.hpp>), so one
// setting means the same thing everywhere in the agent: an exact version, a
// trailing `+` for "that version or later", or `any`. Returns false with
// `error` filled in for a spelling this listener cannot honour, so it refuses
// to start rather than quietly serving whatever the library defaults to.
bool resolve_tls_range(const std::string& spec, long& min_version, long& max_version, std::string& error) {
  std::string lower = boost::algorithm::to_lower_copy(spec);
  boost::algorithm::trim(lower);
  if (lower.empty() || lower == "any") {
    min_version = 0;
    max_version = TLS1_3_VERSION;
    return true;
  }
  const bool open_ended = lower.back() == '+';
  if (open_ended) lower.pop_back();
  if (!tls_versions::lookup(lower, min_version)) {
    error = "Invalid tls version: " + spec;
    return false;
  }
  if (!open_ended && min_version == SSL3_VERSION) {
    // The context below excludes SSL 3.0 unconditionally, and rightly so:
    // POODLE, and most OpenSSL builds no longer compile it in. Pinning both
    // ends of the range to it would therefore start a listener that reports
    // success and then fails every handshake, with nothing logged. Say so
    // instead. (`sslv3+` is a floor, not a pin, and stays accepted - it is
    // raised below.)
    error = "Invalid tls version: " + spec + " (SSL 3.0 is never served; use 1.0+ for the widest range this listener accepts)";
    return false;
  }
  // A floor of SSL 3.0 means "oldest we speak" rather than SSL 3.0 itself, and
  // SSL_CTX_set_min_proto_version(SSL3_VERSION) fails outright on a build
  // without SSL 3.0. Raise it to the oldest version that can actually be
  // negotiated; no_sslv3 already decides the rest.
  if (min_version == SSL3_VERSION) min_version = TLS1_VERSION;
  max_version = open_ended ? TLS1_3_VERSION : min_version;
  return true;
}
}  // namespace

void ServerBeastImpl::dispatch(const http::request<http::string_body>& req, http::response<http::string_body>& res, const std::string& remote_ip, const bool is_ssl) {
  // Snapshot the controller list under the lock. registerController()
  // may be racing with us — by copying the pointers out we let the
  // ::handles / ::handleRequest dispatch run lock-free, which matters
  // because handleRequest can call into user code that takes its own
  // time and we don't want to block registrations on that.
  std::vector<Controller*> snapshot;
  {
    std::lock_guard<std::mutex> g(controllers_mu_);
    snapshot = controllers_;
  }

  Request request = beast_to_request(req, remote_ip, is_ssl, method_override_);
  Response* matched = nullptr;
  for (Controller* ctrl : snapshot) {
    if (ctrl->handles(request.getMethod(), request.getUrl())) {
      matched = ctrl->handleRequest(request);
      break;
    }
  }
  std::unique_ptr<Response> owner(matched);
  if (matched) {
    // Applied here, on the way out, so every answer carries them: static
    // files, API responses and the error pages a controller returns alike.
    Helpers::add_security_headers(*matched, is_ssl);
    mongoose_to_beast(*matched, res, is_ssl);
  } else {
    res.result(http::status::not_found);
    res.body() = "Document not found";
    res.set(http::field::content_type, "text/plain");
    // The 404 for an unmatched URL never goes through a Response, so it needs
    // the same treatment directly. A framed 404 is still a framed page. From
    // the shared list rather than written out again: this used to hand-roll a
    // third, narrower policy, and a test asserting only frame-ancestors kept
    // the divergence invisible.
    for (const auto& header : Helpers::security_headers(is_ssl)) {
      res.set(header.first, header.second);
    }
    res.prepare_payload();
  }
}

bool ServerBeastImpl::start(const std::string& bind) {
  if (!threads_.empty()) {
    // Already running — refuse a concurrent double-start. (A start() after a
    // matching stop() is fine and supported: stop() clears threads_, and the
    // run-state reset below re-arms the io_context so the instance can be
    // unloaded/reloaded.)
    logger_->log_error("start() called on an already-started server — ignored");
    return false;
  }

  if (ssl_failed_) {
    // TLS was asked for and could not be set up. Starting anyway would serve
    // the same port in cleartext - credentials included - which is never
    // what a caller that called setSsl() wants.
    logger_->log_error("TLS was requested for " + bind +
                       " but the certificate could not be loaded; refusing to serve plain HTTP. The listener has NOT been started.");
    return false;
  }

  BindEndpoint ep;
  try {
    ep = parse_bind(bind);
  } catch (const nsclient::nsclient_exception& e) {
    logger_->log_error(e.reason());
    return false;
  }

  // TLS is driven by "did setSsl() load a cert" — matches the mongoose
  // backend's behaviour (ServerMongooseImpl::initTls gates on cert
  // presence, not the URL scheme). WEBServer always calls start() with
  // a scheme-less "0.0.0.0:<port>", so keying off the scheme alone
  // would silently leave the server in plain-HTTP mode and curl's TLS
  // ClientHello would be parsed as garbage HTTP and reset the
  // connection. The `https://` scheme is still accepted as an explicit
  // hint when present.
  use_tls_ = ep.tls || (!cert_pem_.empty() && !key_pem_.empty());

  if (use_tls_) {
    if (cert_pem_.empty() || key_pem_.empty()) {
      logger_->log_error("TLS requested for " + bind + " but no certificate/key was set");
      return false;
    }
    // asio's tlsv12_server pins *both* ends of the range to TLS 1.2, so this
    // listener could never negotiate TLS 1.3 - on every DEB/RPM build, where
    // beast is the backend. The generic tls_server method plus an explicit
    // floor is what the rest of the agent does, and it makes `tls version`
    // and `allowed ciphers` mean the same here as on the NRPE and NSCA
    // listeners.
    long min_version = 0;
    long max_version = 0;
    std::string version_error;
    if (!resolve_tls_range(tls_version_, min_version, max_version, version_error)) {
      logger_->log_error(version_error + ". The listener has NOT been started.");
      return false;
    }
    ssl_ctx_ = std::make_unique<asio::ssl::context>(asio::ssl::context::tls_server);
    ssl_ctx_->set_options(asio::ssl::context::default_workarounds | asio::ssl::context::no_sslv2 | asio::ssl::context::no_sslv3 | asio::ssl::context::single_dh_use);
    if (SSL_CTX_set_min_proto_version(ssl_ctx_->native_handle(), min_version) != 1 ||
        SSL_CTX_set_max_proto_version(ssl_ctx_->native_handle(), max_version) != 1) {
      logger_->log_error("Failed to apply tls version '" + tls_version_ + "': rejected by this OpenSSL build. The listener has NOT been started.");
      ssl_ctx_.reset();
      return false;
    }
    if (!ciphers_.empty() && SSL_CTX_set_cipher_list(ssl_ctx_->native_handle(), ciphers_.c_str()) != 1) {
      // Refuse rather than fall back: a cipher list that OpenSSL rejects
      // leaves the default suite set in place, which is the opposite of what
      // an operator narrowing it asked for.
      logger_->log_error("Failed to apply the configured allowed ciphers: rejected by this OpenSSL build. The listener has NOT been started.");
      ssl_ctx_.reset();
      return false;
    }
    try {
      ssl_ctx_->use_certificate_chain(asio::buffer(cert_pem_));
      ssl_ctx_->use_private_key(asio::buffer(key_pem_), asio::ssl::context::pem);
    } catch (const std::exception& e) {
      logger_->log_error(std::string("Failed to install certificate: ") + e.what());
      ssl_ctx_.reset();
      return false;
    }
  }

  boost::system::error_code ec;
  const auto address = asio::ip::make_address(ep.host, ec);
  if (ec) {
    logger_->log_error("Invalid bind address '" + ep.host + "': " + ec.message());
    return false;
  }
  const tcp::endpoint endpoint(address, ep.port);

  acceptor_ = std::make_unique<tcp::acceptor>(ioc_);
  acceptor_->open(endpoint.protocol(), ec);
  if (ec) {
    logger_->log_error("Failed to open acceptor: " + ec.message());
    acceptor_.reset();
    return false;
  }
  acceptor_->set_option(asio::socket_base::reuse_address(true), ec);
  acceptor_->bind(endpoint, ec);
  if (ec) {
    logger_->log_error("Failed to bind " + bind + ": " + ec.message());
    acceptor_.reset();
    return false;
  }
  acceptor_->listen(asio::socket_base::max_listen_connections, ec);
  if (ec) {
    logger_->log_error("Failed to listen on " + bind + ": " + ec.message());
    acceptor_.reset();
    return false;
  }

  // (Re)initialize the per-run io_context state so the instance can be
  // restarted after a stop() (e.g. plugin unload/reload). A previous run
  // left ioc_ run-to-completion, the work guard released, and stopping_ set;
  // undo all three before spawning the new accept loop. Safe here because the
  // guard above guarantees no run() is in flight (threads_ is empty/joined).
  stopping_ = false;
  ioc_.restart();
  work_guard_ = std::make_unique<asio::executor_work_guard<asio::io_context::executor_type>>(ioc_.get_executor());

  // Accept loop runs in its own coroutine so a slow handshake/read on one
  // connection can't block the accept side (each connection gets its own
  // session coroutine — see accept_loop / run_*_session).
  accept_loop_restarts_ = 0;
  spawn_accept_loop();

  // A handler that throws used to end the web server for the lifetime of the
  // process - the exception was logged, but the one thread running the event
  // loop was gone and nothing restarted it. Re-enter instead; the request
  // fails, the server keeps serving. What re-entering cannot bring back is
  // the accept loop itself, which is why spawn_accept_loop() guards that
  // separately.
  //
  // With more than one thread every one of them runs the same io_context, so
  // a handler that blocks (a check, an external script) holds up only its own
  // thread; the accept loop and the other sessions keep going on the rest.
  // The guard line is worded by the thread helpers and handed to the reporter
  // as is; by default it goes to this server's logger.
  const WebLoggerPtr log = logger_;
  const thread_reporter report = thread_reporter_ ? thread_reporter_ : thread_reporter([log](const std::string& message) { log->log_error(message); });
  const std::string name = thread_name_;
  for (std::size_t i = 0; i < worker_threads_; ++i) {
    threads_.push_back(threads::start_guarded_thread(name, [this, name, report] { threads::run_io_context_guarded(name, ioc_, report); }, report));
    // Registered one by one: a handler can run on the first thread before the
    // last is started, and must already find itself.
    const std::lock_guard<std::mutex> lock(thread_ids_mu_);
    thread_ids_.insert(threads_.back()->get_id());
  }
  return true;
}

void ServerBeastImpl::spawn_accept_loop() {
  spawn_detached(ioc_, [this](const asio::yield_context& yield) {
    try {
      accept_loop(yield);
      // A clean return means stop() or a genuine accept error, both of which
      // accept_loop() has already reported. Nothing to respawn.
      return;
    } catch (const std::exception& e) {
      // std::exception only, deliberately. The exception a coroutine
      // implementation throws through a coroutine it is destroying
      // (forced_unwind) is not derived from std::exception and must be
      // allowed to propagate - catching it is undefined behaviour - and its
      // spelling moves between boost versions, so it is left alone rather
      // than named here. Anything else non-std still reaches
      // run_io_context_guarded(), which reports it.
      logger_->log_error(std::string("Web server accept loop threw: ") + e.what());
    }
    if (stopping_) return;
    if (++accept_loop_restarts_ > kMaxAcceptLoopRestarts) {
      logger_->log_error("Web server accept loop failed " + std::to_string(accept_loop_restarts_) +
                         " times in a row and has been left stopped; the server is running but will not accept new connections. Restart the service.");
      return;
    }
    logger_->log_error("Restarting the web server accept loop (attempt " + std::to_string(accept_loop_restarts_) + ")");
    spawn_accept_loop();
  });
}

void ServerBeastImpl::accept_loop(const asio::yield_context& yield) {
  while (!stopping_) {
    boost::system::error_code aec;
    // Each connection on a strand of its own. With one thread running ioc_
    // that changes nothing; with several (setWorkerThreads) it is what keeps a
    // session's timeout handler from closing the socket on one thread while
    // its read completes on another.
    tcp::socket socket(asio::make_strand(ioc_));
    acceptor_->async_accept(socket, yield[aec]);
    if (aec) {
      // operation_aborted is the normal stop() path (the acceptor was
      // closed); anything else is a genuine failure — log it before we
      // stop accepting so the silence isn't mistaken for a clean shutdown.
      if (aec != boost::asio::error::operation_aborted) {
        logger_->log_error("Accept failed, stopping accept loop: " + aec.message());
      }
      return;
    }

    std::string remote;
    boost::system::error_code rec;
    const auto re = socket.remote_endpoint(rec);
    if (!rec) remote = re.address().to_string();
    // Refused hosts are dropped here, before the handshake and before any of
    // the request machinery is spent on them.
    if (accept_filter_ && (rec || !accept_filter_(remote))) {
      boost::system::error_code ignored;
      socket.close(ignored);
      continue;
    }

    // Each connection is handled in its own coroutine so one slow client
    // never holds up the accept side.
    const auto session_executor = socket.get_executor();
    if (use_tls_) {
      spawn_detached(session_executor,
                     [this, sock = std::move(socket), remote](const asio::yield_context& y) mutable { run_tls_session(std::move(sock), remote, y); });
    } else {
      spawn_detached(session_executor,
                     [this, sock = std::move(socket), remote](const asio::yield_context& y) mutable { run_plain_session(std::move(sock), remote, y); });
    }
  }
}

namespace {

// The closer stop() calls for one connection: hop onto the connection's
// strand - the only place its socket may be touched - and close it if the
// session is waiting on the client there. `weak` because the session may have
// ended between stop() taking the closer and the hop landing; then there is
// nothing to close.
template <class Stream>
std::function<void()> make_connection_closer(const std::shared_ptr<ServerBeastImpl::connection_state<Stream>>& state) {
  std::weak_ptr<ServerBeastImpl::connection_state<Stream>> weak(state);
  auto executor = beast::get_lowest_layer(state->stream).get_executor();
  return [weak, executor] {
    asio::post(executor, [weak] {
      const auto live = weak.lock();
      if (!live || !live->idle) return;
      // tcp_stream::close() cancels the pending read as well; the session
      // sees operation_aborted and returns.
      beast::get_lowest_layer(live->stream).close();
    });
  };
}

}  // namespace

std::uint64_t ServerBeastImpl::track_connection(std::function<void()> closer) {
  const std::lock_guard<std::mutex> lock(connections_mu_);
  const std::uint64_t id = next_connection_id_++;
  connections_.emplace(id, std::move(closer));
  return id;
}

void ServerBeastImpl::forget_connection(const std::uint64_t id) {
  const std::lock_guard<std::mutex> lock(connections_mu_);
  connections_.erase(id);
}

void ServerBeastImpl::close_idle_connections() {
  // Copied out so the closers run outside the lock: each is a post(), which
  // does not block, but a session ending on another thread wants the lock to
  // forget itself and there is no reason to make it wait.
  std::vector<std::function<void()>> closers;
  {
    const std::lock_guard<std::mutex> lock(connections_mu_);
    closers.reserve(connections_.size());
    for (const auto& entry : connections_) closers.push_back(entry.second);
  }
  for (const auto& closer : closers) closer();
}

template <class Stream>
void ServerBeastImpl::serve_connection(const std::shared_ptr<connection_state<Stream>>& state, const std::string& remote_ip, const bool is_ssl,
                                       const asio::yield_context& yield) {
  Stream& stream = state->stream;
  // One buffer for the whole connection: what the client sent past the end
  // of one request (the start of the next, pipelined) is already in it, and
  // a fresh buffer per request would lose those bytes.
  beast::flat_buffer buffer;
  boost::system::error_code ec;
  for (;;) {
    // stop() may have run while the previous answer was being written; a
    // connection it found busy then is not closed for it, it is told here.
    if (stopping_) return;
    // A parser serves one message, so each request gets its own; the cap is
    // per request for the same reason.
    http::request_parser<http::string_body> parser;
    parser.body_limit(body_limit_);
    state->idle = true;
    beast::get_lowest_layer(stream).expires_after(kClientTimeout);
    http::async_read(stream, buffer, parser, yield[ec]);
    state->idle = false;
    if (ec == http::error::body_limit) {
      reject_oversized(stream, parser, remote_ip, is_ssl, yield);
      return;
    }
    // EOF (the client is done with the connection), the idle timeout, or the
    // close stop() posted: none of them is anything to log.
    if (ec) return;
    const http::request<http::string_body> req = parser.release();

    http::response<http::string_body> res;
    res.version(req.version());
    dispatch(req, res, remote_ip, is_ssl);
    // Keep the connection for the client's next request when it asked to
    // (HTTP/1.1 unless it said `Connection: close`; HTTP/1.0 only if it said
    // `keep-alive`) and the server is not on its way down. Decided after
    // dispatch(), so a stop() that landed during a slow handler closes this
    // connection with the answer rather than leaving the client to find out
    // on its next request. keep_alive() on the response writes the matching
    // Connection header, so the client knows which it got.
    const bool keep_alive = req.keep_alive() && !stopping_;
    res.keep_alive(keep_alive);
    beast::get_lowest_layer(stream).expires_after(kClientTimeout);
    if (req.method() == http::verb::head) {
      // No controller tells HEAD from GET, so `res` carries the body the
      // route would send. HEAD promises the header of that answer -
      // Content-Length included - and no body, and on a kept connection the
      // body would be read by the client as the start of its next answer.
      http::response_serializer<http::string_body> serializer(res);
      http::async_write_header(stream, serializer, yield[ec]);
    } else {
      http::async_write(stream, res, yield[ec]);
    }
    if (ec || !keep_alive) return;
  }
}

template <class Stream>
void ServerBeastImpl::reject_oversized(Stream& stream, const http::request_parser<http::string_body>& parser, const std::string& remote_ip, const bool is_ssl,
                                       const asio::yield_context& yield) {
  std::size_t suppressed = 0;
  if (oversized_log_.should_log(remote_ip, suppressed)) logger_->log_error(Helpers::request_too_large_log(remote_ip, body_limit_, suppressed));
  // The parser refuses on the Content-Length, before the body, so the header
  // is complete and its version is the one to answer in. A chunked body is
  // refused when it grows past the cap, which leaves the header complete too.
  http::response<http::string_body> res{http::status::payload_too_large, parser.get().version()};
  res.set(http::field::content_type, "text/plain");
  for (const auto& header : Helpers::security_headers(is_ssl)) res.set(header.first, header.second);
  res.keep_alive(false);
  res.body() = Helpers::request_too_large_body(body_limit_);
  res.prepare_payload();
  boost::system::error_code ec;
  beast::get_lowest_layer(stream).expires_after(kClientTimeout);
  http::async_write(stream, res, yield[ec]);
  if (ec) return;
  // The body the answer refused is still arriving, and closing a socket that
  // holds unread bytes makes the kernel send a reset instead of a FIN - which
  // on the client's side can discard the 413 before it has been read. Stop
  // sending, then read and drop what the client has in flight for a moment,
  // long enough for it to see the answer and hang up (that EOF ends the
  // loop), but not for as long as it cares to keep sending.
  boost::system::error_code ignored;
  beast::get_lowest_layer(stream).socket().shutdown(tcp::socket::shutdown_send, ignored);
  beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
  char discard[4096];
  while (!ec) stream.async_read_some(asio::buffer(discard), yield[ec]);
}

void ServerBeastImpl::run_tls_session(tcp::socket socket, std::string remote_ip, const asio::yield_context& yield) {
  try {
    using tls_stream = asio::ssl::stream<beast::tcp_stream>;
    const auto state = std::make_shared<connection_state<tls_stream>>(beast::tcp_stream(std::move(socket)), *ssl_ctx_);
    const connection_registration registration(*this, make_connection_closer(state));
    // Registered after stop() went through the registry: its closer will not
    // come, and the handshake below would wait kClientTimeout for a peer
    // stop() is not interested in. The same check serve_connection() makes
    // before each read, for the same reason.
    if (stopping_) return;
    boost::system::error_code sec;
    // Waiting on the client, like a read: a peer that connects and never
    // speaks must not hold up stop() either.
    state->idle = true;
    beast::get_lowest_layer(state->stream).expires_after(kClientTimeout);
    state->stream.async_handshake(asio::ssl::stream_base::server, yield[sec]);
    state->idle = false;
    if (sec) return;

    serve_connection(state, remote_ip, /*is_ssl=*/true, yield);

    beast::get_lowest_layer(state->stream).expires_after(std::chrono::seconds(5));
    state->stream.async_shutdown(yield[sec]);  // graceful TLS close (ignore errors)
  } catch (const std::exception& e) {
    logger_->log_error(std::string("TLS session error: ") + e.what());
  }
}

void ServerBeastImpl::run_plain_session(tcp::socket socket, std::string remote_ip, const asio::yield_context& yield) {
  try {
    const auto state = std::make_shared<connection_state<beast::tcp_stream>>(std::move(socket));
    const connection_registration registration(*this, make_connection_closer(state));

    serve_connection(state, remote_ip, /*is_ssl=*/false, yield);

    boost::system::error_code shutdown_ec;
    state->stream.socket().shutdown(tcp::socket::shutdown_send, shutdown_ec);
  } catch (const std::exception& e) {
    logger_->log_error(std::string("Session error: ") + e.what());
  }
}

void ServerBeastImpl::stop() {
  if (threads_.empty()) return;
  stopping_ = true;

  // Drain naturally — DO NOT call `ioc_.stop()`. Calling stop() while a
  // `boost::asio::spawn` coroutine is suspended leaves the coroutine's
  // handler chain queued in the scheduler; `~io_context()` then walks
  // that queue and the spawn machinery dereferences a stale
  // `spawned_thread_base*`, which ASan flags as SEGV at
  // boost/asio/impl/spawn.hpp:385. The supported shutdown is:
  //
  //   1. Close the acceptor → in-flight async_accept errors with
  //      operation_aborted → the accept coroutine returns.
  //   2. Drop the work guard → the io_context loses its artificial
  //      keep-alive.
  //   3. Per-connection coroutines that are waiting on their client - for
  //      a handshake, or for the next request on a kept-alive connection -
  //      are closed by close_idle_connections() below. The rest complete on
  //      their own: write completion, or the kClientTimeout deadline at the
  //      worst.
  //   4. ioc_.run() exits naturally with no pending operations, so
  //      ~io_context() has nothing left to destroy.
  //
  // The acceptor is closed on the io thread, not here: a tcp::acceptor is not
  // safe to share between threads, and the accept coroutine may be re-arming
  // async_accept on it at this very moment. dispatch() runs it inline when
  // stop() is already on the io thread, and otherwise queues it ahead of the
  // work guard's release - a queued handler is work, so run() executes it
  // before it can return. If run() has already returned, the acceptor_.reset()
  // after the join below closes it instead.
  asio::dispatch(ioc_, [this] {
    if (acceptor_ && acceptor_->is_open()) {
      boost::system::error_code ec;
      acceptor_->cancel(ec);
      acceptor_->close(ec);
    }
  });
  // After stopping_ is set: a session that is busy when its closer lands
  // reads stopping_ when it comes back for the next request, so nothing is
  // left waiting out its idle timeout either way.
  close_idle_connections();
  if (work_guard_) work_guard_->reset();

  // Stopping the server from the thread that runs it: a request handler took a
  // route that unloads the module (the core refuses that, this is the backstop
  // for any other path). Joining here would join this thread with itself,
  // which throws rather than returning, and the throw would escape a
  // destructor further up. Let it go instead: the acceptor is closed and the
  // work guard dropped, so run() returns as soon as this handler does.
  //
  // With several threads none of them may be joined in that case either: the
  // others keep running the io_context until it has no work left, and the
  // handler that called us is work until it returns - so they would wait on
  // it while it waits on them. Each returns once the last handler does.
  const bool from_own_thread = isServerThread();
  if (from_own_thread) {
    // Leave acceptor_ and ssl_ctx_ alone: the other threads are still running
    // the io_context, and a session accepted just before the acceptor closed
    // would otherwise build its TLS stream on a null context. The object itself
    // must outlive those threads too, which is why a caller on a server thread
    // frees it through stop_and_release() rather than a delete.
    for (const std::shared_ptr<boost::thread>& thread : threads_) thread->detach();
    threads_.clear();
    const std::lock_guard<std::mutex> lock(thread_ids_mu_);
    thread_ids_.clear();
    return;
  }
  for (const std::shared_ptr<boost::thread>& thread : threads_) thread->join();
  threads_.clear();
  {
    const std::lock_guard<std::mutex> lock(thread_ids_mu_);
    thread_ids_.clear();
  }
  acceptor_.reset();
  ssl_ctx_.reset();
}

}  // namespace Mongoose
