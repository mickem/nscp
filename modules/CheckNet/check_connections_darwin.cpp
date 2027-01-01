// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// check_connections on macOS: the protocol control block lists the kernel
// exports through sysctl, which is what netstat reads. No privilege is needed.
//
// `pcblist64` rather than `pcblist`: the plain one exports structures laid out
// for a 32 bit caller, which a 64 bit process cannot read through the SDK's
// declarations.

// clang-format off
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/socketvar.h>
#include <sys/sysctl.h>
#include <net/route.h>
#include <netinet/in.h>
#include <netinet/in_systm.h>
#include <netinet/ip.h>
#include <netinet/in_pcb.h>
#include <netinet/ip_var.h>
#include <netinet/tcp.h>
#include <netinet/tcp_timer.h>
#include <netinet/tcp_var.h>
// clang-format on

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

#include "check_connections_internal.hpp"

namespace check_net {
namespace check_connections_internal {

namespace {

// Read a variable-length sysctl. The size the kernel reports first is an
// estimate with some headroom; sockets opened between the two calls can still
// outgrow it, which comes back as ENOMEM, so retry with more room.
bool read_sysctl(const char *name, std::vector<char> &buffer, std::string &error) {
  for (int attempt = 0; attempt < 4; ++attempt) {
    std::size_t needed = 0;
    if (::sysctlbyname(name, nullptr, &needed, nullptr, 0) != 0) {
      error = std::string("Failed to read ") + name + ": " + std::strerror(errno);
      return false;
    }
    buffer.resize(needed + needed / 4 + 4096);
    std::size_t got = buffer.size();
    if (::sysctlbyname(name, buffer.data(), &got, nullptr, 0) == 0) {
      buffer.resize(got);
      return true;
    }
    if (errno != ENOMEM) {
      error = std::string("Failed to read ") + name + ": " + std::strerror(errno);
      return false;
    }
  }
  error = std::string("Failed to read ") + name + ": the socket table kept growing";
  return false;
}

bool count(const char *name, const pcblist_layout &layout, pcblist_counts &out, std::string &error) {
  std::vector<char> buffer;
  if (!read_sysctl(name, buffer, error)) return false;
  if (!count_pcblist(buffer.data(), buffer.size(), layout, out)) {
    error = std::string("Failed to read ") + name + ": unexpected format";
    return false;
  }
  return true;
}

}  // namespace

bool read_connection_counts(connection_counts &counts, std::string &error) {
  pcblist_layout tcp_layout;
  tcp_layout.record_size = sizeof(struct xtcpcb64);
  tcp_layout.vflag_offset = offsetof(struct xtcpcb64, xt_inpcb) + offsetof(struct xinpcb64, inp_vflag);
  tcp_layout.has_state = true;
  tcp_layout.state_offset = offsetof(struct xtcpcb64, t_state);

  pcblist_layout udp_layout;
  udp_layout.record_size = sizeof(struct xinpcb64);
  udp_layout.vflag_offset = offsetof(struct xinpcb64, inp_vflag);

  pcblist_counts tcp;
  pcblist_counts udp;
  if (!count("net.inet.tcp.pcblist64", tcp_layout, tcp, error)) return false;
  if (!count("net.inet.udp.pcblist64", udp_layout, udp, error)) return false;

  counts.tcp4 = tcp.v4;
  counts.tcp6 = tcp.v6;
  counts.udp4 = udp.v4;
  counts.udp6 = udp.v6;
  counts.tcp_states = tcp.states;
  return true;
}

}  // namespace check_connections_internal
}  // namespace check_net
