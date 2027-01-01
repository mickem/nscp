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

// Where the fields we read sit in one record of a BSD `pcblist` sysctl. The
// Darwin reader fills this from the SDK's own struct layout (offsetof), so the
// walk below has no struct of its own to drift; the unit test drives it with a
// made-up layout.
struct pcblist_layout {
  std::size_t record_size = 0;   // smallest record that holds every field read
  std::size_t vflag_offset = 0;  // one byte: INP_IPV4 (0x1) and/or INP_IPV6 (0x2)
  bool has_state = false;        // TCP records carry a state, UDP ones do not
  std::size_t state_offset = 0;  // a native int: the TCPS_* value
};

struct pcblist_counts {
  long long v4 = 0;
  long long v6 = 0;
  std::map<std::string, long long> states;
};

// Walk the buffer a `net.inet.{tcp,udp}.pcblist64` sysctl returns and count its
// sockets.
//
// The buffer is a header (struct xinpgen), one record per socket and a trailing
// xinpgen. Every one of them starts with its own length as a 32 bit integer
// (xinpcb64 declares a 64 bit length, whose low half comes first on the little
// endian machines macOS runs on), and the header and trailer are the only
// entries as short as the header - which is how netstat tells them apart too.
//
// A socket with INP_IPV6 set counts as IPv6 even when INP_IPV4 is set as well:
// that is a dual-stack listener, which Linux lists under tcp6/udp6.
//
// Returns false when the buffer does not start with a usable header; a record
// that runs past the end, or is too short to hold the fields, ends the walk
// with what was counted so far.
inline bool count_pcblist(const char *buffer, const std::size_t size, const pcblist_layout &layout, pcblist_counts &out) {
  const auto length_at = [&](const std::size_t at) {
    std::uint32_t len = 0;
    std::memcpy(&len, buffer + at, sizeof(len));
    return static_cast<std::size_t>(len);
  };
  if (buffer == nullptr || size < sizeof(std::uint32_t)) return false;
  const std::size_t header = length_at(0);
  if (header < sizeof(std::uint32_t) || header > size) return false;

  std::size_t at = header;
  while (at + sizeof(std::uint32_t) <= size) {
    const std::size_t len = length_at(at);
    if (len <= header) break;       // the trailing xinpgen
    if (len > size - at) break;     // truncated record
    if (len < layout.record_size) break;
    const unsigned char vflag = static_cast<unsigned char>(buffer[at + layout.vflag_offset]);
    if (vflag & 0x2)
      out.v6++;
    else
      out.v4++;
    if (layout.has_state) {
      int state = 0;
      std::memcpy(&state, buffer + at + layout.state_offset, sizeof(state));
      out.states[bsd_tcp_state(state)]++;
    }
    at += len;
  }
  return true;
}

}  // namespace check_connections_internal
}  // namespace check_net
