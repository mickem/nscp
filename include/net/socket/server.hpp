// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <atomic>
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/asio.hpp>
#include <boost/thread.hpp>
#include <net/connection_log_throttle.hpp>
#include <net/socket/connection.hpp>
#include <net/socket/connection_limit.hpp>
#include <net/socket/socket_helpers.hpp>
#include <str/xtos.hpp>
#include <string>
#include <threads/guarded_io_context.hpp>

namespace socket_helpers {
namespace server {
class server_exception : public std::exception {
  std::string error;

 public:
  //////////////////////////////////////////////////////////////////////////
  /// Constructor takes an error message.
  /// @param error the error message
  // server_exception(std::wstring error) : error(to_string(error)) {}
  server_exception(std::string error) : error(error) {}
  ~server_exception() throw() {}

  //////////////////////////////////////////////////////////////////////////
  /// Retrieve the error message from the exception.
  /// @return the error message
  const char *what() const throw() { return error.c_str(); }
};

namespace ip = boost::asio::ip;

template <class protocol_type, std::size_t N>
class server : boost::noncopyable {
  typedef connection<protocol_type, N> connection_type;
  typedef tcp_connection<protocol_type, N> tcp_connection_type;
#ifdef USE_SSL
  typedef ssl_connection<protocol_type, N> ssl_connection_type;
#endif
  std::atomic<bool> is_shutting_down_;
  connection_info info_;
  int threads_;
  typename protocol_type::handler_type handler_;
  boost::asio::io_context io_service_;
  tcp::acceptor acceptor_v4;
  tcp::acceptor acceptor_v6;
#if BOOST_VERSION >= 106800
  // An executor strand for the same reason as connection::strand_: a legacy
  // io_context::strand could share its implementation with a connection whose
  // check is running, and accepting would stop until that check returned.
  boost::asio::strand<boost::asio::io_context::executor_type> accept_strand_;
#else
  boost::asio::strand accept_strand_;
#endif
  std::shared_ptr<protocol_type> logger_;
#ifdef USE_SSL
  boost::asio::ssl::context context_;

  static boost::asio::ssl::context_base::method make_context(const connection_info &info) { return tls_method_parser(info.ssl.tls_version); }
#endif

  // Each acceptor owns its own pending connection. Sharing a single
  // new_connection_ between v4 and v6 caused the v6 async_accept handler
  // to be parked on the same socket the v4 path was already using; once
  // v4 accepted a client and re-armed itself, the v6 acceptor was still
  // pointed at the (now-busy) original socket and the next v6 client
  // produced asio::error::already_open ("Socket ERROR: Already open").
  std::shared_ptr<connection_type> new_connection_v4_;
  std::shared_ptr<connection_type> new_connection_v6_;
  boost::thread_group thread_group_;
  // `max connections`: how many connections this listener holds open.
  connection_limit open_connections_;
  // A peer hammering a full listener must not also fill the log.
  net::connection_log_throttle refusal_log_;

 public:
  server(const connection_info &info, typename protocol_type::handler_type handler)
      : is_shutting_down_(false),
        info_(info),
        threads_(0),
        handler_(handler),
        acceptor_v4(io_service_),
        acceptor_v6(io_service_),
#if BOOST_VERSION >= 106800
        accept_strand_(io_service_.get_executor()),
#else
        accept_strand_(io_service_),
#endif
        logger_(protocol_type::create(info_, handler_))
#ifdef USE_SSL
#if BOOST_VERSION >= 106800
        ,
        context_(make_context(info))
#else
        ,
        context_(io_service_, boost::asio::ssl::context::sslv23)
#endif
#endif
  {
    open_connections_.set_limit(info_.max_connections);
#ifdef USE_SSL
    boost::system::error_code er;
    context_.set_options(info_.get_ctx_opts(), er);
    if (er) logger_->log_error(__FILE__, __LINE__, "Failed to set option: " + er.message());
#if BOOST_VERSION >= 106800
    // make_context() only picks the method; a "1.2+" floor lives outside the
    // method and has to be applied to the constructed context or it means "any".
    socket_helpers::apply_tls_min_version(context_, info_.ssl.tls_version);
#endif
#endif
  }
  ~server() {}

  bool setup_endpoint(ip::tcp::endpoint &endpoint, const bool reopen, bool reuse) {
    std::stringstream ss;
    ss << endpoint;
    if (endpoint.address().is_v4()) {
      ss << "(ipv4)";
      logger_->log_debug(__FILE__, __LINE__, "Binding to: " + ss.str() + ", reopen: " + (reopen ? "true" : "false") + ", reuse: " + (reuse ? "true" : "false"));
      return setup_acceptor(acceptor_v4, endpoint, reopen, reuse, ss.str());
    } else if (endpoint.address().is_v6()) {
      ss << "(ipv6)";
      logger_->log_debug(__FILE__, __LINE__, "Binding to: " + ss.str());
      return setup_acceptor(acceptor_v6, endpoint, reopen, reuse, ss.str());
    } else {
      logger_->log_error(__FILE__, __LINE__, "Invalid protocol (ignoring): " + ss.str());
      return false;
    }
  }
  bool setup_endpoint_retry(ip::tcp::endpoint &endpoint, int retries, bool reuse) {
    for (int count = 0; count < retries; count++) {
      if (count > 0) {
        logger_->log_debug(__FILE__, __LINE__, "Retrying " + str::xtos(count));
        boost::thread::sleep(boost::get_system_time() + boost::posix_time::seconds(1));
      }
      if (setup_endpoint(endpoint, true, reuse)) return true;
    }
    return false;
  }

  bool start() {
    boost::system::error_code er;
    tcp::resolver resolver(io_service_);
    if (info_.back_log == connection_info::backlog_default) info_.back_log = boost::asio::socket_base::max_listen_connections;

    boost::system::error_code resolve_ec;
    tcp::resolver::results_type endpoints;
    if (info_.address.empty()) {
      endpoints =
          resolver.resolve("", info_.get_port(), boost::asio::ip::resolver_base::passive | boost::asio::ip::resolver_base::address_configured, resolve_ec);
    } else {
      endpoints = resolver.resolve(info_.get_address(), info_.get_port(), resolve_ec);
    }
    if (resolve_ec || endpoints.empty()) {
      logger_->log_error(__FILE__, __LINE__, "Failed to lookup: " + info_.get_endpoint_string());
      return false;
    }
    if (info_.ssl.enabled) {
#ifdef USE_SSL
      std::list<std::string> errors;
      try {
        info_.ssl.configure_ssl_context(context_, errors);
      } catch (const socket_helpers::socket_exception &e) {
        // A rejected `verify mode` or `tls version` token lands here. Refusing
        // to listen is the whole point: the alternative is a socket that
        // accepts traffic with a TLS context the operator did not describe -
        // historically an unknown verify token degraded to "request a client
        // certificate but accept its absence". Every listener reaches start()
        // through this path, so the refusal is uniform whether or not the
        // module happens to wrap loadModuleEx in a catch.
        logger_->log_error(__FILE__, __LINE__, "Refusing to listen on " + info_.get_endpoint_string() + ": " + e.reason());
        return false;
      }
      for (const std::string &e : errors) {
        logger_->log_error(__FILE__, __LINE__, e);
      }
#else
      logger_->log_error(__FILE__, __LINE__, "Not compiled with SSL");
      return false;
#endif
    }
    int count = 0;
    for (const auto &entry : endpoints) {
      tcp::endpoint endpoint = entry.endpoint();
      if (!setup_endpoint_retry(endpoint, count > 0 ? 1 : 3, info_.get_reuse()))
        logger_->log_error(__FILE__, __LINE__, "Failed to setup endpoint");
      else
        count++;
    }
    if (count == 0) {
      logger_->log_error(__FILE__, __LINE__, "NO endpoints available");
      return false;
    }

    if (acceptor_v4.is_open()) {
      new_connection_v4_.reset(create_connection());
      acceptor_v4.async_accept(new_connection_v4_->get_socket(),
                               boost::asio::bind_executor(accept_strand_, [this](const auto &e) { this->handle_accept(false, e); }));
    }
    if (acceptor_v6.is_open()) {
      new_connection_v6_.reset(create_connection());
      acceptor_v6.async_accept(new_connection_v6_->get_socket(),
                               boost::asio::bind_executor(accept_strand_, [this](const auto &e) { this->handle_accept(true, e); }));
    }

    for (std::size_t i = 0; i < info_.thread_pool_size; ++i) {
      // Guarded, not bare: a completion handler here runs the protocol, and
      // the protocol runs a check. Anything it throws comes out of run(), and
      // on a bare pool thread that is a dead agent rather than a failed
      // request. See threads/guarded_io_context.hpp for why the loop is
      // re-entered instead of letting the worker go.
      thread_group_.create_thread([this, i]() {
        threads::run_io_context_guarded("socket server worker " + str::xtos(i), io_service_,
                                        [this](const std::string &message) { logger_->log_error(__FILE__, __LINE__, message); });
      });
    }
    return true;
  }

  bool setup_acceptor(boost::asio::ip::tcp::acceptor &acceptor, ip::tcp::endpoint &endpoint, bool reopen, bool reuse, const std::string &address) {
    boost::system::error_code er;
    if (acceptor.is_open()) {
      if (reopen)
        acceptor.close();
      else {
        logger_->log_error(__FILE__, __LINE__, "Multiple bind disabled (interface already open): " + address);
        return true;
      }
    }
    acceptor.open(endpoint.protocol(), er);
    if (er) {
      logger_->log_error(__FILE__, __LINE__, "Failed to open " + address + ": " + er.message());
      return false;
    }
    // Linux defaults to net.ipv6.bindv6only=0, so binding the v4
    // acceptor to 0.0.0.0 also reserves the port for IPv6 and the
    // subsequent [::] bind fails with EADDRINUSE — aborting the
    // whole NRPE/NSCA/WEB/... server setup. macOS / Windows default
    // to bindv6only=1, which is why this only surfaces on Linux.
    // Force IPV6_V6ONLY=true so the two acceptors are independent.
    if (endpoint.protocol() == tcp::v6()) {
      ip::v6_only v6only(true);
      acceptor.set_option(v6only, er);
      if (er) {
        logger_->log_error(__FILE__, __LINE__, "Failed to set IPV6_V6ONLY " + address + ": " + er.message());
        acceptor.close();
        return false;
      }
    }
    if (reuse) {
      boost::asio::socket_base::reuse_address option(true);
      acceptor.set_option(option, er);
      if (er) {
        logger_->log_error(__FILE__, __LINE__, "Failed to set option " + address + ": " + er.message());
        acceptor.close();
        return false;
      }
    }

    logger_->log_debug(__FILE__, __LINE__, "Attempting to bind to: " + address);
    acceptor.bind(endpoint, er);
    if (er) {
      logger_->log_error(__FILE__, __LINE__, "Failed to bind " + address + ": " + er.message());
      acceptor.close();
      return false;
    }

    acceptor.listen(info_.back_log, er);
    if (er) {
      logger_->log_error(__FILE__, __LINE__, "Failed to open " + address + ": " + er.message());
      acceptor.close();
      return false;
    }
    return true;
  }

  void stop() {
    // Stop the reactor and join the pool first: closing an acceptor while a
    // worker re-arms async_accept on it is a shared-object race. Once no
    // thread runs, the closes need no strand. The flag stays set: a stopped
    // server is never restarted, and clearing it let a late accept
    // completion log a spurious error.
    // Called from one of our own pool threads: a request handler took a route
    // that reloads or unloads this module, and loadModuleEx stops the server.
    // join_all() would then join this thread with itself, which throws rather
    // than returning - and by that point the acceptors are shut and the
    // io_service stopped, so the listener would be dead either way. Refuse
    // before touching either, so the listener keeps serving and the caller
    // gets an error it can report.
    if (thread_group_.is_this_thread_in()) {
      logger_->log_error(__FILE__, __LINE__, "Refused to stop the server from one of its own threads");
      throw socket_helpers::socket_exception("Refused to stop the server from one of its own threads");
    }
    is_shutting_down_ = true;
    io_service_.stop();
    thread_group_.join_all();
    acceptor_v4.close();
    acceptor_v6.close();
  }

 private:
  void handle_accept(bool ipv6, const boost::system::error_code &e) {
    // The acceptor's pending connection is per-family - never reach across.
    // Otherwise the v6 path would reset the v4 path's slot (and vice
    // versa) and the partner's queued async_accept would land on a
    // socket that is either destroyed or already in use.
    std::shared_ptr<connection_type> &slot = ipv6 ? new_connection_v6_ : new_connection_v4_;
    try {
      if (protocol_type::debug_trace)
        logger_->log_debug(__FILE__, __LINE__, std::string("handle_accept: ") + (ipv6 ? "v6" : "v4") + ", " + utf8::utf8_from_native(e.message()));
      if (!e) {
        std::list<std::string> errors;
        if (logger_->on_accept(slot->get_socket(), threads_--) && admit(*slot)) {
          slot->start();
        } else {
          slot->on_done(false);
        }
      } else if (is_shutting_down_)
        return;
      else {
        logger_->log_error(__FILE__, __LINE__, "Socket ERROR: " + e.message());
      }
    } catch (const std::exception &e) {
      logger_->log_error(__FILE__, __LINE__, std::string("Failed to handle incoming connection: ") + e.what());
    } catch (...) {
      logger_->log_error(__FILE__, __LINE__, "Failed to handle incoming connection: UNKNOWN");
    }
    try {
      slot.reset(create_connection());
      if (ipv6)
        acceptor_v6.async_accept(slot->get_socket(), boost::asio::bind_executor(accept_strand_, [this, ipv6](const auto &e) { this->handle_accept(ipv6, e); }));
      else
        acceptor_v4.async_accept(slot->get_socket(), boost::asio::bind_executor(accept_strand_, [this, ipv6](const auto &e) { this->handle_accept(ipv6, e); }));
    } catch (const std::exception &e) {
      logger_->log_error(__FILE__, __LINE__, std::string("Failed to create new connection: ") + utf8::utf8_from_native(e.what()));
    } catch (...) {
      logger_->log_error(__FILE__, __LINE__, "Failed to create new connection: UNKNOWN");
    }
  }

  void restart() {
    stop();
    start();
  }

  // Count an accepted connection against `max connections`. Checked after
  // allowed hosts, so a refused host is never counted; and before start(), so
  // a connection over the limit is closed before it reads anything or holds a
  // buffer.
  bool admit(connection_type &c) {
    connection_limit::ticket ticket = open_connections_.try_acquire();
    if (ticket) {
      c.hold_admission(std::move(ticket));
      return true;
    }
    boost::system::error_code ec;
    const boost::asio::ip::tcp::endpoint peer = c.get_socket().remote_endpoint(ec);
    const std::string remote = ec ? std::string("unknown") : peer.address().to_string();
    std::size_t suppressed = 0;
    if (refusal_log_.should_log(remote, suppressed)) {
      logger_->log_error(__FILE__, __LINE__,
                         "Refused connection from " + remote + ": " + str::xtos(open_connections_.limit()) + " connections are already open (max connections)" +
                             (suppressed > 0 ? ", " + str::xtos(suppressed) + " more refused since the last time this was logged" : std::string()));
    }
    return false;
  }

  connection_type *create_connection() {
    threads_++;
#ifdef USE_SSL
    if (info_.ssl.enabled) {
      return new ssl_connection_type(io_service_, context_, protocol_type::create(info_, handler_));
    }
#endif
    return new tcp_connection_type(io_service_, protocol_type::create(info_, handler_));
  }
};
}  // namespace server
}  // namespace socket_helpers
