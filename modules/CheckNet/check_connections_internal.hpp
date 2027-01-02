// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>

namespace check_net {
namespace check_connections_internal {

// What a platform reader hands back: how many sockets each protocol has, and
// how many TCP sockets are in each state, keyed by the canonical state name
// (ESTABLISHED, LISTEN, SYN_RECV, ...) every platform maps its own onto.
struct connection_counts {
  long long tcp4 = 0;
  long long tcp6 = 0;
  long long udp4 = 0;
  long long udp6 = 0;
  std::map<std::string, long long> tcp_states;

  bool none() const { return tcp4 == 0 && tcp6 == 0 && udp4 == 0 && udp6 == 0; }
};

// The platform seam: check_connections_linux.cpp, check_connections_win.cpp,
// check_connections_darwin.cpp, and check_connections_unsupported.cpp for
// everything else. Returns false with `error` set when the tables cannot be
// read at all.
bool read_connection_counts(connection_counts &counts, std::string &error);

// Mapping from /proc/net/{tcp,tcp6} hex state to canonical state name.
// See linux/net/tcp_states.h.
inline const char *linux_tcp_state(unsigned int s) {
  switch (s) {
    case 0x01:
      return "ESTABLISHED";
    case 0x02:
      return "SYN_SENT";
    case 0x03:
      return "SYN_RECV";
    case 0x04:
      return "FIN_WAIT1";
    case 0x05:
      return "FIN_WAIT2";
    case 0x06:
      return "TIME_WAIT";
    case 0x07:
      return "CLOSE";
    case 0x08:
      return "CLOSE_WAIT";
    case 0x09:
      return "LAST_ACK";
    case 0x0A:
      return "LISTEN";
    case 0x0B:
      return "CLOSING";
    default:
      return "UNKNOWN";
  }
}

// Mapping from the BSD TCP state (TCPS_* in netinet/tcp_fsm.h, which is what
// macOS reports in t_state) to the same canonical names. BSD numbers the
// states in a different order from Linux, and calls SYN_RECV "SYN_RECEIVED"
// and CLOSE "CLOSED"; the names here are the Linux ones so a threshold means
// the same thing on every platform.
inline const char *bsd_tcp_state(const int s) {
  switch (s) {
    case 0:
      return "CLOSE";
    case 1:
      return "LISTEN";
    case 2:
      return "SYN_SENT";
    case 3:
      return "SYN_RECV";
    case 4:
      return "ESTABLISHED";
    case 5:
      return "CLOSE_WAIT";
    case 6:
      return "FIN_WAIT1";
    case 7:
      return "CLOSING";
    case 8:
      return "LAST_ACK";
    case 9:
      return "FIN_WAIT2";
    case 10:
      return "TIME_WAIT";
    default:
      return "UNKNOWN";
  }
}

struct pcblist_counts {
  long long v4 = 0;
  long long v6 = 0;
  std::map<std::string, long long> states;
};

// The layout of what `net.inet.{tcp,udp}.pcblist_n` returns on macOS. These
// structures are in xnu's private headers (bsd/netinet/in_pcb.h, tcp_var.h,
// bsd/sys/socketvar.h), not in the SDK, so the few offsets read are spelled
// out here. They are packed to 4 bytes, and are what netstat is built on.
//
// The buffer is a header (struct xinpgen), then for every socket a run of
// items - the protocol control block, the socket, its two buffers, its
// statistics and, for TCP, the TCP control block - and a trailing xinpgen.
// Every item starts with its length and its kind, and is padded to 8 bytes.
namespace pcblist_n {
const std::uint32_t kind_inpcb = 0x010;  // XSO_INPCB: struct xinpcb_n
const std::uint32_t kind_tcpcb = 0x020;  // XSO_TCPCB: struct xtcpcb_n
const std::size_t inpcb_vflag_offset = 44;  // u_char inp_vflag: INP_IPV4 (0x1) and/or INP_IPV6 (0x2)
const std::size_t tcpcb_state_offset = 36;  // int t_state: a TCPS_* value
inline std::size_t round_up(const std::size_t n) { return (n + 7) & ~static_cast<std::size_t>(7); }
}  // namespace pcblist_n

// Walk a `pcblist_n` buffer and count its sockets.
//
// `pcblist_n` rather than `pcblist64`: the older list only has the sockets
// the kernel's own stack owns. Connections made through the userspace network
// stack - which is most of what Safari and the system daemons open - are only
// in this one, and leaving them out undercounts a desktop Mac several times
// over.
//
// Only the two kinds of item that are read are looked at; anything else,
// including a kind a later macOS adds, is stepped over by its own length. The
// header and the trailer are the only entries as short as the header, which
// is how netstat ends its walk too.
//
// A socket with INP_IPV6 set counts as IPv6 even when INP_IPV4 is set as well:
// that is a dual-stack listener, which Linux lists under tcp6/udp6.
//
// Returns false when the buffer does not start with a usable header; an item
// that runs past the end ends the walk with what was counted so far.
inline bool count_pcblist_n(const char *buffer, const std::size_t size, pcblist_counts &out) {
  const auto u32_at = [&](const std::size_t at) {
    std::uint32_t value = 0;
    std::memcpy(&value, buffer + at, sizeof(value));
    return value;
  };
  if (buffer == nullptr || size < sizeof(std::uint32_t)) return false;
  const std::size_t header = u32_at(0);
  if (header < 2 * sizeof(std::uint32_t) || header > size) return false;

  std::size_t at = pcblist_n::round_up(header);
  while (at + 2 * sizeof(std::uint32_t) <= size) {
    const std::size_t len = u32_at(at);
    if (len <= header) break;    // the trailing xinpgen
    if (len > size - at) break;  // truncated item
    const std::uint32_t kind = u32_at(at + sizeof(std::uint32_t));
    if (kind == pcblist_n::kind_inpcb && len > pcblist_n::inpcb_vflag_offset) {
      const unsigned char vflag = static_cast<unsigned char>(buffer[at + pcblist_n::inpcb_vflag_offset]);
      if (vflag & 0x2)
        out.v6++;
      else
        out.v4++;
    } else if (kind == pcblist_n::kind_tcpcb && len >= pcblist_n::tcpcb_state_offset + sizeof(int)) {
      int state = 0;
      std::memcpy(&state, buffer + at + pcblist_n::tcpcb_state_offset, sizeof(state));
      out.states[bsd_tcp_state(state)]++;
    }
    at += pcblist_n::round_up(len);
  }
  return true;
}

}  // namespace check_connections_internal
}  // namespace check_net
