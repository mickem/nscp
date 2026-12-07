// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "ServerMongooseImpl.h"

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <boost/thread/thread.hpp>
#include <memory>
#include <mutex>
#include <nsclient/nsclient_exception.hpp>
#include <sstream>
#include <string>
#include <threads/guarded_thread.hpp>
#include <type_traits>
#include <utility>

#include "Helpers.h"
#include "StreamResponse.h"
#include "cert_loader.h"

using namespace std;
using namespace Mongoose;

boost::posix_time::ptime now() { return boost::get_system_time(); }

namespace {
// mongoose has one log hook for the whole process, and more than one server
// can run in it (the WEB server and the NCPA server, each with its own poll
// thread). So the hook is installed once and never cleared, and each line is
// routed by the thread that produced it: every thread that drives a server's
// mongoose manager marks itself with that server's target for as long as it
// does. A line from a thread that is not driving any server has nowhere to go
// and is dropped, which is what clearing the hook used to do.
thread_local ServerMongooseImpl::log_target *tl_log_target = nullptr;
// The line being assembled: mongoose hands the hook one character at a time,
// and two poll threads writing one shared buffer would corrupt it.
thread_local std::string tl_log_line;

struct scoped_log_target {
  ServerMongooseImpl::log_target *previous;
  explicit scoped_log_target(ServerMongooseImpl::log_target *target) : previous(tl_log_target) { tl_log_target = target; }
  ~scoped_log_target() { tl_log_target = previous; }
  scoped_log_target(const scoped_log_target &) = delete;
  scoped_log_target &operator=(const scoped_log_target &) = delete;
};

void log_wrapper(char c, void *) {
  if (c != '\n' && c != '\r') {
    tl_log_line += c;
    return;
  }
  if (tl_log_line.empty()) {
    return;
  }
  std::string line;
  line.swap(tl_log_line);
  ServerMongooseImpl::log_target *target = tl_log_target;
  if (target == nullptr || target->logger == nullptr) {
    return;
  }
  if (boost::algorithm::contains(line, "alert certificate unknown")) {
    if (!target->cert_issue_logged.exchange(true)) {
      target->logger->log_error("This could be due to self-signed certificates: " + line);
    }
  } else if (boost::algorithm::contains(line, ":error:")) {
    target->logger->log_error(line);
  } else {
    target->logger->log_info(line);
  }
}

std::once_flag log_hook_installed;
void install_log_hook() {
  std::call_once(log_hook_installed, [] {
    mg_log_set_fn(&log_wrapper, nullptr);
    mg_log_set(MG_LL_ERROR);
  });
}
}  // namespace

namespace {
// The peer's address without brackets. mongoose prints IPv6 as
// `[0:0:0:0:0:0:0:1]`, which make_address() refuses: an accept filter or a
// session check would turn every IPv6 peer away on this backend only. The
// unbracketed full form parses (beast hands out the short form, `::1`, which
// is the same address).
std::string remote_address(const mg_connection *connection) {
  char buf[100];
  mg_snprintf(buf, sizeof(buf), "%M", mg_print_ip, &connection->rem);
  std::string text(buf);
  if (text.size() >= 2 && text.front() == '[' && text.back() == ']') {
    text = text.substr(1, text.size() - 2);
  }
  return text;
}

// Marker in mg_connection::data[0] (the user bytes of a connection, zeroed
// when it is created) for a connection whose current request was answered
// 413 from its headers: the request is dropped when it completes. Mongoose
// keeps its own bookkeeping at the far end of `data`, not here.
constexpr char kBodyRefused = 'R';
}  // namespace

namespace Mongoose {
ServerMongooseImpl::ServerMongooseImpl(WebLoggerPtr logger) : logger_(std::move(logger)), stop_thread_(false) {
  install_log_hook();
  log_target_.logger = logger_.get();
  const scoped_log_target route(&log_target_);
  memset(&mgr, 0, sizeof(mg_mgr));
  mg_mgr_init(&mgr);
}

ServerMongooseImpl::~ServerMongooseImpl() {
  ServerMongooseImpl::stop();
  if (!poll_thread_owns_mgr_) {
    // Never started (or the start failed): nothing else will release what
    // mg_mgr_init() and a failed listen opened.
    const scoped_log_target route(&log_target_);
    mg_mgr_free(&mgr);
  }

  for (const auto &controller : controllers) {
    delete controller;
  }
  controllers.clear();
}

bool ServerMongooseImpl::setSsl(std::string &new_certificate, std::string &new_key) {
#if MG_ENABLE_OPENSSL
  try {
    auto cert_and_key = cert_loader::load_certificates(new_certificate, new_key);
    certificate = cert_and_key.first;
    key = cert_and_key.second;
  } catch (const nsclient::nsclient_exception &e) {
    logger_->log_error("Failed to load certificates: " + e.reason());
    certificate.clear();
    key.clear();
    ssl_failed_ = true;
    return false;
  }
  ssl_failed_ = certificate.empty() || key.empty();
  return !ssl_failed_;
#else
  logger_->log_error("Not compiled with TLS");
  ssl_failed_ = true;
  return false;
#endif
}

void ServerMongooseImpl::setWorkerThreads(const std::size_t threads) {
  if (thread_) {
    logger_->log_error("setWorkerThreads() called after start() — ignored; restart the server to apply");
    return;
  }
  worker_threads_ = threads == 0 ? 1 : threads;
}

bool ServerMongooseImpl::isServerThread() const {
  const auto self = boost::this_thread::get_id();
  if (thread_ && thread_->get_id() == self) {
    return true;
  }
  return std::any_of(workers_.begin(), workers_.end(), [self](const std::shared_ptr<boost::thread> &worker) { return worker->get_id() == self; });
}

void ServerMongooseImpl::setAcceptFilter(accept_filter filter) {
  if (thread_) {
    logger_->log_error("setAcceptFilter() called after start() — ignored; restart the server to apply");
    return;
  }
  accept_filter_ = std::move(filter);
}

void ServerMongooseImpl::setThreadReporting(const std::string &thread_name, thread_reporter reporter) {
  if (thread_) {
    logger_->log_error("setThreadReporting() called after start() — ignored; restart the server to apply");
    return;
  }
  thread_name_ = thread_name;
  thread_reporter_ = std::move(reporter);
}

void ServerMongooseImpl::setTlsOptions(const std::string &tls_version, const std::string &ciphers) {
  // mongoose drives TLS through its own stack, which exposes neither a
  // protocol-version range nor a cipher list. Saying so is the point: an
  // operator who narrowed either setting must know it did not take effect on
  // this backend rather than believe the listener was hardened.
  //
  // Only for a value the operator chose, though. WEBServer passes an empty
  // `tls version` when the setting is still at its default, because an error
  // on every start and reload of every stock Windows agent - naming a setting
  // nobody wrote - is noise that teaches operators to ignore the log. The
  // backend's limitation is still recorded, at debug level.
  if (tls_version.empty() && ciphers.empty()) {
    logger_->log_debug("The mongoose web backend drives TLS through its own stack: 'tls version' and 'allowed ciphers' have no effect here.");
    return;
  }
  if (!tls_version.empty()) {
    logger_->log_error("Ignoring 'tls version = " + tls_version + "': the mongoose web backend does not expose the TLS protocol version.");
  }
  if (!ciphers.empty()) {
    logger_->log_error("Ignoring 'allowed ciphers': the mongoose web backend does not expose the TLS cipher list.");
  }
}

void ServerMongooseImpl::setMethodOverride(const bool allow) {
  if (thread_) {
    logger_->log_error("setMethodOverride() called after start() — ignored; restart the server to apply");
    return;
  }
  method_override_ = allow;
}

void ServerMongooseImpl::setBodyLimit(const std::size_t bytes) {
  if (thread_) {
    logger_->log_error("setBodyLimit() called after start() — ignored; restart the server to apply");
    return;
  }
  body_limit_ = bytes;
  // The cap is applied to the declared Content-Length when the headers
  // arrive, but mongoose buffers a whole request before handing it over and
  // drops the connection - without an answer - once the buffer is full. A cap
  // above the buffer is therefore honoured only up to the buffer, and the
  // operator who raised it should know which of the two is answering.
  if (bytes > MG_MAX_RECV_SIZE) {
    logger_->log_error("'max request size' is " + std::to_string(bytes) + " bytes, but the mongoose web backend never buffers more than " +
                       std::to_string(static_cast<unsigned long>(MG_MAX_RECV_SIZE)) + " bytes of a request: anything larger is dropped unanswered.");
  }
}

void ServerMongooseImpl::thread_proc() {
  const scoped_log_target route(&log_target_);
  while (true) {
    mg_mgr_poll(&mgr, 1000);
    deliver_ready();
    if (stop_thread_) {
      // Write out what is already answered before closing everything: stop()
      // has drained the workers, and their last answers may still be waiting
      // for this thread, or sitting in a send buffer. mg_mgr_free() closes
      // connections without flushing them. Bounded, so a client that never
      // reads cannot hold a reload up.
      for (int i = 0; i < 40 && has_unsent_answers(); ++i) {
        mg_mgr_poll(&mgr, 50);
        deliver_ready();
      }
      // The manager goes away now, so the pool is orphaned here, by the
      // thread that frees it and under the lock hand_back() holds across its
      // mg_wakeup(). stop() marks it too, but only after joining this thread:
      // a worker it detached (stop() called from a worker) that finished in
      // between would hand its answer to a freed manager.
      if (pool_) {
        const std::lock_guard<std::mutex> lock(pool_->mutex);
        pool_->orphaned = true;
        pool_->mgr = nullptr;
      }
      mg_mgr_free(&mgr);
      return;
    }
  }
}

bool ServerMongooseImpl::has_unsent_answers() const {
  if (pool_ && pool_->ready > 0) {
    return true;
  }
  for (const mg_connection *c = mgr.conns; c != nullptr; c = c->next) {
    if (!c->is_listening && !c->is_closing && c->send.len > 0) {
      return true;
    }
  }
  return false;
}

bool ServerMongooseImpl::start(const std::string &bind) {
  const scoped_log_target route(&log_target_);
  if (thread_) {
    logger_->log_error("start() called on an already-started server — ignored");
    return false;
  }
  if (ssl_failed_) {
    // See ServerBeastImpl::start(): never fall back to cleartext.
    logger_->log_error("TLS was requested for " + bind +
                       " but the certificate could not be loaded; refusing to serve plain HTTP. The listener has NOT been started.");
    return false;
  }
  // Listen first: the wake-up socket pair is only created once there is
  // something to wake, so a start that fails (the port is taken) leaves
  // nothing open behind it - a reload loop would otherwise leak two sockets
  // per attempt.
  if (mg_http_listen(&mgr, bind.c_str(), event_handler, this) == nullptr) {
    logger_->log_error("Failed to listen on " + bind + ". The listener has NOT been started.");
    return false;
  }
  // The guard line is worded by the thread helper and handed to the
  // reporter as is; by default it goes to this server's logger.
  const WebLoggerPtr log = logger_;
  const thread_reporter report = thread_reporter_ ? thread_reporter_ : thread_reporter([log](const std::string &message) { log->log_error(message); });
  if (worker_threads_ > 1) {
    if (mg_wakeup_init(&mgr)) {
      pool_ = std::make_shared<worker_pool>();
      pool_->mgr = &mgr;
      for (std::size_t i = 0; i < worker_threads_; ++i) {
        const std::shared_ptr<worker_pool> pool = pool_;
        workers_.push_back(threads::start_guarded_thread(thread_name_ + " worker", [pool] { worker_proc(pool); }, report));
      }
    } else {
      logger_->log_error("Failed to set up the request worker pool; answering every request on the poll thread instead.");
    }
  }
  accepting_ = true;
  thread_ = threads::start_guarded_thread(thread_name_, [this] { thread_proc(); }, report);
  poll_thread_owns_mgr_ = true;
  return true;
}

void ServerMongooseImpl::stop() {
  // Stop taking work first: from here a new connection is closed as it is
  // accepted and a new request is answered 503 (see event_handler), so a
  // reload waiting on a slow check does not keep accepting polls no worker
  // will run. Then the workers, while the poll thread still runs to write
  // their answers out - queued requests get a 503, one already running is
  // waited for. The poll thread goes last: mg_wakeup() needs its manager.
  if (pool_) {
    // Only a server with workers stops accepting early: its stop can wait
    // seconds for a running check. Without workers (the WEB server) the poll
    // thread goes next and nothing is gained by turning clients away while it
    // finishes its last poll - they are served until it exits, as before.
    accepting_ = false;
    std::deque<job> abandoned;
    {
      const std::lock_guard<std::mutex> lock(pool_->mutex);
      pool_->stopping = true;
      abandoned.swap(pool_->jobs);
    }
    pool_->cv.notify_all();
    for (const job &queued : abandoned) {
      StreamResponse unavailable;
      unavailable.setCode(HTTP_SERVICE_UNAVAILABLE, REASON_SERVICE_UNAVAILABLE);
      unavailable.append("Server is stopping");
      hand_back(*pool_, queued, render(unavailable, queued.is_ssl));
    }
    // Called from a worker (a handler that stopped its own server, a backstop
    // path): that worker cannot be joined, and the others may not be waited
    // for either, so they are detached. Their own bookkeeping only touches the
    // pool, which they keep alive - but one may still be inside a controller
    // the server owns, so the server must not be freed until it returns. That
    // is what stop_and_release() is for; a caller on a server thread uses it
    // rather than stop() and a delete.
    const bool from_worker = std::any_of(workers_.begin(), workers_.end(),
                                         [](const std::shared_ptr<boost::thread> &worker) { return worker->get_id() == boost::this_thread::get_id(); });
    for (const std::shared_ptr<boost::thread> &worker : workers_) {
      if (from_worker) {
        worker->detach();
      } else {
        worker->join();
      }
    }
    workers_.clear();
  }
  if (thread_) {
    stop_thread_ = true;
    // Stopping the server from the thread that runs it: a request handler took
    // a route that unloads the module (the core refuses that, this is the
    // backstop for any other path). Joining here would join this thread with
    // itself, which throws rather than returning, and the throw would escape a
    // destructor further up. Let it go instead - the poll loop sees the stop
    // flag and returns as soon as this handler does.
    if (thread_->get_id() == boost::this_thread::get_id()) {
      thread_->detach();
      thread_.reset();
      return;
    }
    thread_->interrupt();
    thread_->join();
  }
  thread_.reset();
  if (pool_) {
    // The manager is freed: a worker still finishing (detached above) must
    // drop its answer rather than hand it to mg_wakeup().
    {
      const std::lock_guard<std::mutex> lock(pool_->mutex);
      pool_->orphaned = true;
      pool_->mgr = nullptr;
    }
    pool_.reset();
  }
}

void ServerMongooseImpl::registerController(Controller *controller) { controllers.push_back(controller); }

void ServerMongooseImpl::worker_proc(const std::shared_ptr<worker_pool> &pool) {
  while (true) {
    job current;
    {
      std::unique_lock<std::mutex> lock(pool->mutex);
      pool->cv.wait(lock, [&pool] { return pool->stopping || !pool->jobs.empty(); });
      if (pool->stopping) {
        return;
      }
      current = std::move(pool->jobs.front());
      pool->jobs.pop_front();
    }
    reply answer;
    try {
      const std::unique_ptr<Response> response(current.controller->handleRequest(*current.request));
      answer = render(*response, current.is_ssl);
    } catch (const std::exception &e) {
      const std::unique_ptr<Response> response(Controller::internalErrorFromException(e.what()));
      answer = render(*response, current.is_ssl);
    } catch (...) {
      const std::unique_ptr<Response> response(Controller::internalErrorFromException("Unknown error"));
      answer = render(*response, current.is_ssl);
    }
    hand_back(*pool, current, std::move(answer));
  }
}

void ServerMongooseImpl::hand_back(worker_pool &pool, const job &finished, reply answer) {
  const std::lock_guard<std::mutex> lock(pool.mutex);
  // Closed while we worked, or the server is gone: nobody to answer.
  if (pool.orphaned || pool.waiting.erase(finished.connection_id) == 0) {
    return;
  }
  pending_reply &pending = pool.replies[finished.connection_id];
  pending.answer = std::move(answer);
  pending.close = finished.close;
  pending.head = finished.head;
  pool.ready = pool.replies.size();
  // A nudge, not the delivery guarantee: mg_wakeup() reports success even
  // when its datagram is dropped, so the poll loop also sweeps (deliver_ready)
  // while `ready` is non-zero. Under the lock, so `orphaned` cannot be set -
  // and the manager freed - between the check above and this call.
  mg_wakeup(pool.mgr, finished.connection_id, "r", 1);
}

namespace {
// The reason phrase for the status lines this server writes itself (mongoose
// keeps its own table private). Any phrase is valid to a client; these are the
// conventional ones for the codes a controller can return.
const char *reason_phrase(const int code) {
  switch (code) {
    case HTTP_OK:
      return REASON_OK;
    case HTTP_BAD_REQUEST:
      return REASON_BAD_REQUEST;
    case HTTP_FORBIDDEN:
      return REASON_FORBIDDEN;
    case HTTP_NOT_FOUND:
      return REASON_NOT_FOUND;
    case HTTP_PAYLOAD_TOO_LARGE:
      return REASON_PAYLOAD_TOO_LARGE;
    case HTTP_SERVER_ERROR:
      return REASON_SERVER_ERROR;
    case HTTP_SERVICE_UNAVAILABLE:
      return REASON_SERVICE_UNAVAILABLE;
    default:
      return "Status";
  }
}

// What mg_http_reply() does once the answer is written: the connection may
// take its next request. Mongoose 7.24 moved that "response in progress"
// marker from the is_resp bit to pfn_data (set to the connection when a
// request is handed over, NULL once it is answered). Which one to clear is
// picked from the mongoose this is compiled against rather than hard-coded:
// clearing pfn_data on an older mongoose compiles, leaves is_resp set, and
// mongoose then never parses the next request on the connection - a
// kept-alive client that sent HEAD waits until it gives up.
template <class Connection, class = void>
struct has_is_resp : std::false_type {};
template <class Connection>
struct has_is_resp<Connection, decltype(void(std::declval<Connection &>().is_resp = 0))> : std::true_type {};

template <class Connection>
void mark_answered(Connection *connection, std::true_type /* is_resp, before 7.24 */) {
  connection->is_resp = 0;
}
template <class Connection>
void mark_answered(Connection *connection, std::false_type /* pfn_data, 7.24 on */) {
  connection->pfn_data = nullptr;
}
void mark_answered(mg_connection *connection) { mark_answered(connection, has_is_resp<mg_connection>{}); }

// Write an answer. For a HEAD request only its header goes out: Content-Length
// still says how long the GET's body would be, which is what HEAD promises,
// and on a kept-alive connection the body would otherwise be read by the
// client as the start of its next answer. No controller tells HEAD from GET,
// so the body is rendered either way and dropped here.
void write_answer(mg_connection *connection, const int code, const char *headers, const std::string &body, const bool head_only) {
  if (!head_only) {
    mg_http_reply(connection, code, headers, "%s", body.c_str());
    return;
  }
  mg_printf(connection, "HTTP/1.1 %d %s\r\n%sContent-Length: %lu\r\n\r\n", code, reason_phrase(code), headers, static_cast<unsigned long>(body.size()));
  mark_answered(connection);
}

void write_reply(mg_connection *connection, const ServerMongooseImpl::reply &answer, const bool close, const bool head_only) {
  write_answer(connection, answer.code, answer.headers.c_str(), answer.body, head_only);
  if (close) {
    connection->is_draining = 1;
  }
}
}  // namespace

void ServerMongooseImpl::deliver(mg_connection *connection) {
  if (!pool_) {
    return;
  }
  pending_reply pending;
  {
    const std::lock_guard<std::mutex> lock(pool_->mutex);
    const auto it = pool_->replies.find(connection->id);
    if (it == pool_->replies.end()) {
      return;
    }
    pending = std::move(it->second);
    pool_->replies.erase(it);
    pool_->ready = pool_->replies.size();
  }
  write_reply(connection, pending.answer, pending.close, pending.head);
}

void ServerMongooseImpl::deliver_ready() {
  // One lock per sweep, not per connection: take every ready answer, then
  // walk the connections once.
  if (!pool_ || pool_->ready == 0) {
    return;
  }
  std::map<unsigned long, pending_reply> ready;
  {
    const std::lock_guard<std::mutex> lock(pool_->mutex);
    ready.swap(pool_->replies);
    pool_->ready = 0;
  }
  for (mg_connection *c = mgr.conns; c != nullptr && !ready.empty(); c = c->next) {
    const auto it = ready.find(c->id);
    if (it != ready.end()) {
      write_reply(c, it->second.answer, it->second.close, it->second.head);
      ready.erase(it);
    }
  }
  // Whatever is left belongs to connections that have closed.
}

void ServerMongooseImpl::forget(const unsigned long connection_id) {
  if (!pool_) {
    return;
  }
  const std::lock_guard<std::mutex> lock(pool_->mutex);
  pool_->waiting.erase(connection_id);
  pool_->replies.erase(connection_id);
  pool_->ready = pool_->replies.size();
}

void ServerMongooseImpl::reply_stopping(mg_connection *connection) {
  mg_http_reply(connection, HTTP_SERVICE_UNAVAILABLE, "Content-Type: text/plain\r\nConnection: close\r\n", "Server is stopping");
  connection->is_draining = 1;
}

void ServerMongooseImpl::reject_oversized(mg_connection *connection) {
  const std::string remote = remote_address(connection);
  std::size_t suppressed = 0;
  if (oversized_log_.should_log(remote, suppressed)) logger_->log_error(Helpers::request_too_large_log(remote, body_limit_, suppressed));
  std::ostringstream headers;
  headers << "Content-Type: text/plain\r\nConnection: close\r\n";
  for (const auto &header : Helpers::security_headers(connection->is_tls)) {
    headers << header.first << ": " << header.second << "\r\n";
  }
  const std::string body = Helpers::request_too_large_body(body_limit_);
  mg_http_reply(connection, HTTP_PAYLOAD_TOO_LARGE, headers.str().c_str(), "%s", body.c_str());
  // Not draining yet: a connection closed with unread bytes in its socket is
  // reset rather than finished, and the reset can reach the client before the
  // answer does. The body is read to its end instead, and the connection is
  // closed when the request completes (MG_EV_HTTP_MSG), which the marker tells
  // apart from a request to serve. A body too big for the receive buffer
  // never completes; mongoose drops that connection itself.
  connection->data[0] = kBodyRefused;
}

bool ServerMongooseImpl::admits(mg_connection *connection) const {
  if (!accept_filter_) {
    return true;
  }
  return accept_filter_(remote_address(connection));
}

void ServerMongooseImpl::event_handler(mg_connection *connection, int ev, void *ev_data) {
  if (connection->fn_data != nullptr) {
    auto *impl = static_cast<ServerMongooseImpl *>(connection->fn_data);
    if (ev == MG_EV_WAKEUP) {
      impl->deliver(connection);
    }
    if (ev == MG_EV_CLOSE) {
      impl->forget(connection->id);
    }
    if (ev == MG_EV_ACCEPT) {
      if (!impl->accepting_ || !impl->admits(connection)) {
        // Before the TLS handshake: a refused or late peer costs nothing more.
        connection->is_closing = 1;
        return;
      }
#if MG_ENABLE_OPENSSL
      impl->initTls(connection);
#else
      impl->logger_->log_error("Not compiled with TLS support");
#endif
    }
    if (ev == MG_EV_HTTP_HDRS) {
      // Judged on the declared Content-Length, before the body is buffered:
      // what the answer refuses is never held in memory. A chunked body
      // declares nothing and is bounded by MG_MAX_RECV_SIZE instead.
      //
      // Mongoose raises this event again on every read until the body has
      // arrived (it re-parses the buffer from the start each time), so a
      // request answered once is left alone afterwards: the marker is what
      // keeps a slow upload from being answered - and logged - per packet.
      const auto *message = static_cast<struct mg_http_message *>(ev_data);
      if (connection->data[0] != kBodyRefused && message->body.len > impl->body_limit_) {
        impl->reject_oversized(connection);
        return;
      }
    }
    if (ev == MG_EV_HTTP_MSG) {
      if (connection->data[0] == kBodyRefused) {
        // The request reject_oversized() already answered, complete now that
        // its body has been read. Mongoose reads nothing further on this
        // connection (its response marker, pfn_data, stays set) and closes it
        // once the 413 is out.
        connection->is_draining = 1;
        return;
      }
      if (!impl->accepting_) {
        // A keep-alive connection asking for more while the server stops.
        // With a worker pool the stop can take a while (it waits for running
        // checks), so the client is told; without one the poll thread is
        // about to go and the connection is simply closed - a reset a client
        // retries, as it always has been during a WEB settings reload.
        if (impl->pool_) {
          impl->reply_stopping(connection);
        } else {
          connection->is_closing = 1;
        }
        return;
      }
      auto message = static_cast<struct mg_http_message *>(ev_data);
      impl->onHttpRequest(connection, message);
    }
  }
}
#if MG_ENABLE_OPENSSL
void ServerMongooseImpl::initTls(mg_connection *connection) const {
  if (certificate.empty() || key.empty()) {
    return;
  }
  mg_tls_opts opts{};
  memset(&opts, 0, sizeof(mg_tls_opts));
  // TODO: Should we add name?
  opts.cert = mg_str(certificate.c_str());
  opts.key = mg_str(key.c_str());
  mg_tls_init(connection, &opts);
}
#endif

Request build_request(const std::string &ip, const mg_http_message *message, const bool is_ssl, const std::string &method) {
  const auto url = std::string(message->uri.buf, message->uri.len);
  std::string query;
  if (message->query.buf != nullptr) {
    query = std::string(message->query.buf, message->query.len);
  }

  Request::headers_type headers;
  const size_t max = std::size(message->headers);
  for (size_t i = 0; i < max && message->headers[i].name.len > 0; i++) {
    auto key = std::string(message->headers[i].name.buf, message->headers[i].name.len);
    const auto value = std::string(message->headers[i].value.buf, message->headers[i].value.len);
    headers[key] = value;
  }

  // Downloading POST data
  ostringstream postData;
  postData.write(message->body.buf, message->body.len);
  const std::string data = postData.str();
  return {ip, is_ssl, method, url, query, headers, data};
}

ServerMongooseImpl::reply ServerMongooseImpl::render(Response &response, const bool is_ssl) {
  // Applied here, on the way out, so every answer carries them: static
  // files, API responses and the error pages a controller returns alike.
  Helpers::add_security_headers(response, is_ssl);
  std::stringstream headers;
  bool has_content_type = false;
  for (const Response::header_type::value_type &v : response.get_headers()) {
    headers << v.first << ": " << v.second << "\r\n";
    if (v.first == "Content-Type") {
      has_content_type = true;
    }
  }
  for (const auto &c : response.get_cookies()) {
    const std::string &name = c.first;
    const std::string &value = c.second.first;
    const Response::cookie_attrs &a = c.second.second;
    if (name.empty() || name.find_first_of("\r\n;= \t") != std::string::npos) {
      continue;
    }
    if (value.find_first_of("\r\n;") != std::string::npos) {
      continue;
    }
    // SameSite=None requires Secure per RFC 6265bis §5.4.7. Browsers will
    // drop a SameSite=None cookie that lacks Secure, so emitting it would
    // silently lose the session. Skip the cookie instead.
    if (boost::algorithm::iequals(a.same_site, "None") && !(a.secure && is_ssl)) {
      continue;
    }
    headers << "Set-Cookie: " << name << "=" << value << "; Path=" << (a.path.empty() ? "/" : a.path);
    if (a.max_age >= 0) {
      headers << "; Max-Age=" << a.max_age;
    }
    if (a.http_only) {
      headers << "; HttpOnly";
    }
    if (a.secure && is_ssl) {
      headers << "; Secure";
    }
    if (!a.same_site.empty()) {
      headers << "; SameSite=" << a.same_site;
    }
    headers << "\r\n";
  }
  // No wildcard Access-Control-Allow-Origin. The bundled SPA is served
  // from the same origin so it does not need CORS, and the wildcard meant
  // any cross-origin page could read responses to authenticated requests
  // that did not require credentials. Operators who need cross-origin
  // access should put a reverse proxy in front and pin Origin there.
  if (response.getCode() == 200 && !has_content_type) {
    headers << "Content-Type: application/json\r\n";
  }
  if (response.getCode() > 299 && !has_content_type) {
    headers << "Content-Type: text/plain\r\n";
  }

  reply out;
  out.code = response.getCode();
  out.headers = headers.str();
  out.body = response.getBody();
  return out;
}

void ServerMongooseImpl::onHttpRequest(mg_connection *connection, mg_http_message *message) {
  bool is_ssl = connection->is_tls;
  auto url = std::string(message->uri.buf, message->uri.len);
  auto method = std::string(message->method.buf, message->method.len);
  // Whether the answer goes out without its body - decided on the method on
  // the wire, which is what the client's parser goes by, not on an override.
  const bool head_only = method == "HEAD";

  // Match the override header on its full name. The comparison used to be
  // bounded by the *incoming* header's length, so strncmp succeeded for any
  // name that is a prefix of it - "X:", "X-H:" and "X-HTTP:" all silently
  // changed the request method, which defeats any upstream proxy or WAF ACL
  // that classifies requests by method. Compare the whole thing, and
  // case-insensitively, since RFC 7230 §3.2 makes field names case-insensitive.
  //
  // A repeated override is ambiguous, so it is ignored rather than resolved:
  // an upstream proxy or WAF that classifies by method has to agree with us on
  // which copy counts, and "first wins" here vs "last wins" there is exactly
  // the disagreement that makes the ACL bypassable. Both backends drop the
  // request's override entirely in that case - see ServerBeastImpl.
  static const std::string kMethodOverride = "X-HTTP-Method-Override";
  const size_t max = std::size(message->headers);
  std::string override_value;
  size_t override_count = 0;
  for (size_t i = 0; i < max && message->headers[i].name.len > 0; i++) {
    const std::string name(message->headers[i].name.buf, message->headers[i].name.len);
    if (message->headers[i].value.len > 0 && boost::algorithm::iequals(name, kMethodOverride)) {
      override_value.assign(message->headers[i].value.buf, message->headers[i].value.len);
      override_count++;
    }
  }
  // And only at all where the operator allowed it (setMethodOverride()).
  if (method_override_ && override_count == 1) {
    method = override_value;
  } else if (method_override_ && override_count > 1) {
    logger_->log_error("Ignoring " + std::to_string(override_count) + " conflicting X-HTTP-Method-Override headers");
  }

  for (Controller *ctrl : controllers) {
    if (ctrl->handles(method, url)) {
      Request request = build_request(remote_address(connection), message, is_ssl, method);

      if (pool_) {
        // Answered from a worker; mongoose keeps the connection marked as
        // answering until deliver() replies, holding back anything pipelined
        // behind this request.
        job queued;
        queued.connection_id = connection->id;
        queued.controller = ctrl;
        queued.request.reset(new Request(std::move(request)));
        queued.is_ssl = is_ssl;
        const mg_str *connection_header = mg_http_get_header(message, "Connection");
        queued.close = connection_header != nullptr && mg_strcasecmp(*connection_header, mg_str("close")) == 0;
        queued.head = head_only;
        bool stopping = false;
        {
          // Checked under the pool's lock: stop() empties the queue under it,
          // so a job queued after accepting_ was read but before stop() took
          // the lock would otherwise sit in a queue no worker reads.
          const std::lock_guard<std::mutex> lock(pool_->mutex);
          stopping = pool_->stopping;
          if (!stopping) {
            pool_->waiting.insert(connection->id);
            pool_->jobs.push_back(std::move(queued));
          }
        }
        if (stopping) {
          reply_stopping(connection);
          return;
        }
        pool_->cv.notify_one();
        return;
      }
      const std::unique_ptr<Response> response(ctrl->handleRequest(request));
      const reply answer = render(*response, is_ssl);
      write_answer(connection, answer.code, answer.headers.c_str(), answer.body, head_only);

      return;
    }
  }
  // Same headers as every other answer: this path never builds a Response, so
  // it assembles them from the shared list itself. A framed 404 is still a
  // framed page.
  std::ostringstream not_found_headers;
  not_found_headers << "Content-Type: text/plain\r\n";
  for (const auto &header : Helpers::security_headers(is_ssl)) {
    not_found_headers << header.first << ": " << header.second << "\r\n";
  }
  write_answer(connection, HTTP_NOT_FOUND, not_found_headers.str().c_str(), "Document not found", head_only);
}

}  // namespace Mongoose
