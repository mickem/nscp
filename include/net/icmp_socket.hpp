// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/asio.hpp>
#include <cstddef>

namespace net {

// The socket an ICMP echo is sent on, with the socket type chosen at run time.
//
// boost::asio::ip::icmp is always SOCK_RAW, which needs root (or CAP_NET_RAW,
// or Administrator). Linux and macOS both also accept SOCK_DGRAM with the ICMP
// protocol - a "ping socket" - from an unprivileged process: macOS always,
// Linux when the process's group is inside net.ipv4.ping_group_range. The
// kernel then only lets echo requests out, which is all a ping is.
//
// Endpoints are the ordinary ICMP ones: the address is the same whichever
// socket type carries it, and only open() looks at the protocol object.
class icmp_socket_protocol {
 public:
  typedef boost::asio::ip::icmp::endpoint endpoint;
  typedef boost::asio::basic_raw_socket<icmp_socket_protocol> socket;

  static icmp_socket_protocol raw(const bool v6) { return icmp_socket_protocol(v6, BOOST_ASIO_OS_DEF(SOCK_RAW)); }
  static icmp_socket_protocol datagram(const bool v6) { return icmp_socket_protocol(v6, BOOST_ASIO_OS_DEF(SOCK_DGRAM)); }

  // asio's socket services keep a default protocol taken from a default
  // endpoint, so they need this conversion from the endpoint's own protocol;
  // it is the raw socket boost::asio::ip::icmp itself stands for.
  icmp_socket_protocol(const boost::asio::ip::icmp& p)  // NOLINT(google-explicit-constructor)
      : v6_(p.family() == static_cast<int>(BOOST_ASIO_OS_DEF(AF_INET6))), type_(BOOST_ASIO_OS_DEF(SOCK_RAW)) {}

  int type() const { return type_; }
  int protocol() const { return v6_ ? static_cast<int>(BOOST_ASIO_OS_DEF(IPPROTO_ICMPV6)) : static_cast<int>(BOOST_ASIO_OS_DEF(IPPROTO_ICMP)); }
  int family() const { return v6_ ? static_cast<int>(BOOST_ASIO_OS_DEF(AF_INET6)) : static_cast<int>(BOOST_ASIO_OS_DEF(AF_INET)); }
  bool is_datagram() const { return type_ == BOOST_ASIO_OS_DEF(SOCK_DGRAM); }

  friend bool operator==(const icmp_socket_protocol& a, const icmp_socket_protocol& b) { return a.v6_ == b.v6_ && a.type_ == b.type_; }
  friend bool operator!=(const icmp_socket_protocol& a, const icmp_socket_protocol& b) { return !(a == b); }

 private:
  icmp_socket_protocol(const bool v6, const int type) : v6_(v6), type_(type) {}

  bool v6_;
  int type_;
};

// True when a refused open() means "this account may not have that socket",
// which is the one failure worth retrying with the other socket type. Linux
// and macOS answer EPERM or EACCES depending on the kernel and the socket.
inline bool is_permission_error(const boost::system::error_code& ec) {
  return ec == boost::asio::error::access_denied || ec == boost::asio::error::no_permission;
}

// True when two addresses name the same host. For IPv6 the scope id is left
// out of the comparison: the kernel fills it in on the address a reply came
// from, and the address we were asked to ping usually has none.
inline bool same_host(const boost::asio::ip::address& a, const boost::asio::ip::address& b) {
  if (a.is_v4() != b.is_v4()) return false;
  if (a.is_v4()) return a.to_v4() == b.to_v4();
  return a.to_v6().to_bytes() == b.to_v6().to_bytes();
}

// How many bytes of IPv4 header precede the ICMP message in a datagram read
// from an ICMP socket.
//
// A raw IPv4 socket always hands up the IP header. A datagram ICMP socket does
// on macOS (it is the raw input path with a filter on what may be sent) and
// does not on Linux (the kernel strips it). Rather than encode which kernel
// does what, look at the packet: an IPv4 header starts with the version nibble
// 4, while the only ICMP message we accept, an echo reply, starts with type 0.
// The two cannot be confused.
//
// Returns 0 when the data does not start with an IPv4 header.
inline std::size_t ipv4_header_length(const unsigned char* data, const std::size_t size) {
  if (data == nullptr || size < 20) return 0;
  if ((data[0] >> 4) != 4) return 0;
  const std::size_t length = static_cast<std::size_t>(data[0] & 0xF) * 4;
  if (length < 20 || length > size) return 0;
  return length;
}

}  // namespace net
