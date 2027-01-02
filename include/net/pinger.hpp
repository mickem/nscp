// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/asio.hpp>
#include <chrono>
#include <istream>
#include <net/address_family.hpp>
#include <net/icmp_header.hpp>
#include <net/icmp_socket.hpp>
#include <net/ipv4_header.hpp>
#include <ostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

struct result_container {
  result_container() : num_send_(0), num_replies_(0), num_timeouts_(0), length_(0), sequence_number_(0), ttl_(-1), time_(0) {}

  std::string destination_;
  std::string ip_;
  // The address the last accepted reply came from; empty until one arrives.
  // Always the same host as ip_.
  std::string reply_ip_;
  std::size_t num_send_;
  std::size_t num_replies_;
  std::size_t num_timeouts_;
  std::size_t length_;
  unsigned short sequence_number_;
  // TTL (IPv4) of the last reply, or -1 when it is not known: nothing came
  // back, the reply was ICMPv6, where the hop limit is only available through
  // ancillary data we do not request, or it arrived on a Linux ping socket,
  // which hands up the ICMP message without its IP header. Signed so "unknown"
  // cannot be confused with a real TTL of 0.
  int ttl_;
  std::size_t time_;
  // Round trip time of every packet that came back, in order. time_ above is
  // only the most recent one; the series is what jitter is computed from.
  std::vector<std::size_t> rtts_;
};

class pinger {
 public:
  // Which socket the echo goes out on. `automatic` is what a check uses; the
  // other two pin the choice, so a test can drive the datagram path as root.
  enum class socket_mode { automatic, raw, datagram };

  // `af` pins the IP version; with `any` the resolver picks and the socket is
  // opened in whichever family the destination resolved to.
  // `ttl` sets the TTL / hop limit on outgoing packets; 0 leaves the system
  // default in place.
  pinger(boost::asio::io_context& io_service, result_container& result, const char* destination, int timeout, unsigned short identifier, std::string payload,
         const net::address_family af = net::address_family::any, const int ttl = 0, const socket_mode mode = socket_mode::automatic)
      : resolver_(io_service),
        socket_(io_service),
        timer_(io_service),
        sequence_number_(0),
        timeout_(timeout),
        result_(result),
        identifier_(identifier),
        payload_(std::move(payload))

  {
    // An address needs no resolver, and must not be given to one: with no
    // family pinned the resolver only returns addresses of a family the host
    // has a route for, so on a machine without IPv6 connectivity "::1" did not
    // resolve at all, while address-family=ipv6 pinged it fine.
    boost::system::error_code literal_ec;
    const auto literal = boost::asio::ip::make_address(destination, literal_ec);
    if (!literal_ec) {
      if ((af == net::address_family::ipv4 && !literal.is_v4()) || (af == net::address_family::ipv6 && !literal.is_v6()))
        throw std::runtime_error(std::string("Failed to resolve ") + destination + " over " + net::to_string(af) + ": no address in the requested family");
      destination_ = boost::asio::ip::icmp::endpoint(literal, 0);
    } else {
      boost::system::error_code resolve_ec;
      const auto results = net::resolve_for_family(resolver_, af, destination, "", resolve_ec);
      if (resolve_ec) throw std::runtime_error(std::string("Failed to resolve ") + destination + ": " + resolve_ec.message());
      if (results.begin() == results.end())
        throw std::runtime_error(std::string("Failed to resolve ") + destination + " over " + net::to_string(af) + ": no address in the requested family");
      destination_ = results.begin()->endpoint();
    }
    // ICMP and ICMPv6 are different protocols, not two modes of one: the socket
    // must be opened in the family the destination actually resolved to.
    is_v6_ = destination_.address().is_v6();
    open_socket(mode);
    // unicast::hops maps to IP_TTL on v4 and IPV6_UNICAST_HOPS on v6, so one
    // option covers both families.
    if (ttl > 0) socket_.set_option(boost::asio::ip::unicast::hops(ttl));
    result.destination_ = destination;
    result.ip_ = destination_.address().to_string();
  }

  pinger(const pinger&) = delete;
  pinger& operator=(const pinger&) = delete;

  void ping() {
    start_send();
    start_receive();
  }

  // True when the echo goes out on an unprivileged datagram ICMP socket
  // rather than a raw one.
  bool is_datagram() const { return datagram_; }

 private:
  // A raw socket first: it is what this has always used, and it is the one
  // that reports the reply's TTL everywhere. When the account is not allowed
  // one, fall back to a datagram ICMP socket, which macOS gives any process
  // and Linux gives the groups in net.ipv4.ping_group_range. Where neither is
  // available (Windows has no datagram ICMP) the error reported is the raw
  // socket's, exactly as before.
  void open_socket(const socket_mode mode) {
    boost::system::error_code ec;
    if (mode == socket_mode::datagram) {
      socket_.open(net::icmp_socket_protocol::datagram(is_v6_), ec);
      if (ec) throw boost::system::system_error(ec, "open");
      datagram_ = true;
      return;
    }
    socket_.open(net::icmp_socket_protocol::raw(is_v6_), ec);
    if (!ec) return;
    if (mode == socket_mode::automatic && net::is_permission_error(ec)) {
      boost::system::error_code datagram_ec;
      socket_.open(net::icmp_socket_protocol::datagram(is_v6_), datagram_ec);
      if (!datagram_ec) {
        datagram_ = true;
        return;
      }
    }
    throw boost::system::system_error(ec, "open");
  }

  void start_send() {
    std::string body(payload_);

    icmp_header echo_request;
    echo_request.type(is_v6_ ? static_cast<unsigned char>(icmp_header::echo_request_v6) : static_cast<unsigned char>(icmp_header::echo_request));
    echo_request.code(0);
    echo_request.identifier(identifier_);
    echo_request.sequence_number(++sequence_number_);
    // The ICMPv6 checksum covers an IPv6 pseudo-header whose source address is
    // only chosen by the kernel at send time, so the kernel computes and
    // inserts it for raw IPPROTO_ICMPV6 sockets (RFC 3542 section 3.1) and we
    // leave the field at zero. IPv4 has no pseudo-header and no such kernel
    // support, so there we still compute it ourselves.
    if (!is_v6_) compute_checksum(echo_request, body.begin(), body.end());

    boost::asio::streambuf request_buffer;
    std::ostream os(&request_buffer);
    os << echo_request << body;

    result_.num_send_++;
    result_.sequence_number_ = sequence_number_;
    time_sent_ = std::chrono::steady_clock::now();
    socket_.send_to(request_buffer.data(), destination_);
    adopt_kernel_identifier();

    timer_.expires_at(time_sent_ + std::chrono::milliseconds(timeout_));
    timer_.async_wait([this](const boost::system::error_code& e) { this->handle_timeout(e); });
  }

  // A Linux ping socket does not send the identifier we wrote: the kernel
  // replaces it with one of its own, which is also how it routes the reply
  // back to this socket, and reports it as the socket's local port once the
  // first packet has gone out. The reply carries that identifier, so that is
  // the one to expect. macOS leaves the identifier alone and reports no port
  // (0), as a raw socket does, so nothing changes there.
  void adopt_kernel_identifier() {
    if (!datagram_) return;
    boost::system::error_code ec;
    const auto local = socket_.local_endpoint(ec);
    if (!ec && local.port() != 0) identifier_ = local.port();
  }

  void handle_timeout(const boost::system::error_code& ec) {
    if (ec != boost::asio::error::operation_aborted) {
      result_.num_timeouts_++;
      socket_.close();
    }
  }

  void start_receive() {
    reply_buffer_.consume(reply_buffer_.size());
    socket_.async_receive_from(reply_buffer_.prepare(65536), sender_,
                               [this](const boost::system::error_code& ec, const std::size_t& length) { this->handle_receive(length, ec); });
  }

  void handle_receive(std::size_t length, const boost::system::error_code& ec) {
    // Stop on any error, and once the timeout has closed the socket - not only
    // on operation_aborted. A receive that had already completed when the
    // timeout ran is delivered afterwards with no error at all. Listening
    // again on the closed socket then fails at once with "bad descriptor",
    // which is not operation_aborted either, so this handler used to call
    // itself for ever: one thread at 100% CPU, a request that never answered
    // and an agent that could not stop.
    if (ec || !socket_.is_open()) {
      return;
    }

    reply_buffer_.commit(length);

    // An IPv4 raw socket hands up the IP header with the payload; an ICMPv6 one
    // does not (the kernel strips it), so there the ICMP header is at offset 0.
    // A datagram IPv4 socket does either, depending on the kernel, so there the
    // packet itself says which (see net::ipv4_header_length).
    bool has_ip_header = !is_v6_;
    if (has_ip_header && datagram_) {
      const auto data = reply_buffer_.data();
      has_ip_header = net::ipv4_header_length(static_cast<const unsigned char*>(data.data()), data.size()) > 0;
    }

    std::istream is(&reply_buffer_);
    ipv4_header ipv4_hdr;
    icmp_header icmp_hdr;
    if (has_ip_header)
      is >> ipv4_hdr >> icmp_hdr;
    else
      is >> icmp_hdr;

    const unsigned char expected_reply = is_v6_ ? static_cast<unsigned char>(icmp_header::echo_reply_v6) : static_cast<unsigned char>(icmp_header::echo_reply);
    // The reply has to come from the host we pinged. The identifier and the
    // sequence number alone do not say so: every pinger starts its sequence at
    // 1, and two nscp processes can hand out the same identifier, so another
    // process's reply from a live host matched ours - and a dead host was
    // reported as answering.
    const bool from_destination = net::same_host(sender_.address(), destination_.address());
    if (is && from_destination && icmp_hdr.type() == expected_reply && icmp_hdr.identifier() == identifier_ &&
        icmp_hdr.sequence_number() == sequence_number_) {
      // cancel() can throw (the non-throwing cancel(ec) overload is removed
      // under BOOST_ASIO_NO_DEPRECATED). Swallow it so it can't escape this
      // handler and propagate out of the caller's io_service.run(); the reply
      // is still recorded below.
      try {
        timer_.cancel();
      } catch (...) {
      }
      result_.num_replies_++;
      result_.reply_ip_ = sender_.address().to_string();

      const auto now = std::chrono::steady_clock::now();
      // Without an IP header there is no TTL to read: the hop limit of an
      // ICMPv6 reply is only available through IPV6_RECVHOPLIMIT ancillary
      // data, which we do not request, and a Linux ping socket strips the IPv4
      // header. ttl stays unknown there rather than reporting a fabricated
      // value.
      result_.length_ = has_ip_header ? length - ipv4_hdr.header_length() : length;
      result_.ttl_ = has_ip_header ? static_cast<int>(ipv4_hdr.time_to_live()) : -1;
      result_.time_ = std::chrono::duration_cast<std::chrono::milliseconds>(now - time_sent_).count();
      result_.rtts_.push_back(result_.time_);
      return;
    }
    // Not our reply. A raw ICMP socket (and a datagram one on macOS) receives
    // every echo reply that reaches the host, so this is any other ping on the box - including a concurrent
    // check_ping, which runs on the same ten thread query pool. Listen again
    // rather than give up: without this the first stranger's packet consumed
    // the single outstanding receive and our own reply, arriving milliseconds
    // later, was never read - the check then waited out its timeout and
    // reported the host as losing packets. handle_timeout closes the socket,
    // which ends this loop: the pending receive is aborted, and one that had
    // already completed is turned away at the top of this handler.
    start_receive();
  }

  boost::asio::ip::icmp::resolver resolver_;
  boost::asio::ip::icmp::endpoint destination_;
  boost::asio::ip::icmp::endpoint sender_;
  net::icmp_socket_protocol::socket socket_;
  boost::asio::steady_timer timer_;
  unsigned short sequence_number_;
  std::chrono::steady_clock::time_point time_sent_;
  boost::asio::streambuf reply_buffer_;
  int timeout_;
  result_container& result_;
  unsigned short identifier_;
  std::string payload_;
  bool is_v6_ = false;
  bool datagram_ = false;
};
