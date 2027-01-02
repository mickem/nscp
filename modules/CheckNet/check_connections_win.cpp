// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// check_connections on Windows: the IP Helper tables.

#include <string>
#include <vector>

#include "check_connections_internal.hpp"

// clang-format off
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <win/iphlpapi_api.hpp>
#pragma comment(lib, "ws2_32.lib")
// clang-format on

namespace check_net {
namespace check_connections_internal {

namespace {

// Compatibility layouts for IPv6 owner-PID tables returned by GetExtendedTcpTable/GetExtendedUdpTable.
// Some SDK/header combinations do not expose MIB_TCP6TABLE_OWNER_PID and MIB_UDP6TABLE_OWNER_PID.
struct tcp6_row_owner_pid_compat {
  UCHAR local_addr[16];
  DWORD local_scope_id;
  DWORD local_port;
  UCHAR remote_addr[16];
  DWORD remote_scope_id;
  DWORD remote_port;
  DWORD state;
  DWORD owning_pid;
};

struct tcp6_table_owner_pid_compat {
  DWORD dwNumEntries;
  tcp6_row_owner_pid_compat table[1];
};

struct udp6_row_owner_pid_compat {
  UCHAR local_addr[16];
  DWORD local_scope_id;
  DWORD local_port;
  DWORD owning_pid;
};

struct udp6_table_owner_pid_compat {
  DWORD dwNumEntries;
  udp6_row_owner_pid_compat table[1];
};

const char *win_tcp_state(DWORD s) {
  switch (s) {
    case MIB_TCP_STATE_CLOSED:
      return "CLOSE";
    case MIB_TCP_STATE_LISTEN:
      return "LISTEN";
    case MIB_TCP_STATE_SYN_SENT:
      return "SYN_SENT";
    case MIB_TCP_STATE_SYN_RCVD:
      return "SYN_RECV";
    case MIB_TCP_STATE_ESTAB:
      return "ESTABLISHED";
    case MIB_TCP_STATE_FIN_WAIT1:
      return "FIN_WAIT1";
    case MIB_TCP_STATE_FIN_WAIT2:
      return "FIN_WAIT2";
    case MIB_TCP_STATE_CLOSE_WAIT:
      return "CLOSE_WAIT";
    case MIB_TCP_STATE_CLOSING:
      return "CLOSING";
    case MIB_TCP_STATE_LAST_ACK:
      return "LAST_ACK";
    case MIB_TCP_STATE_TIME_WAIT:
      return "TIME_WAIT";
    case MIB_TCP_STATE_DELETE_TCB:
      return "DELETE_TCB";
    default:
      return "UNKNOWN";
  }
}

}  // namespace

bool read_connection_counts(connection_counts &counts, std::string &error) {
  auto &api = win::load_iphlpapi();

  // TCP IPv4 (legacy API fallback keeps XP compatibility).
  if (api.get_tcp_table) {
    ULONG size = 0;
    api.get_tcp_table(NULL, &size, FALSE);
    std::vector<char> buf(size);
    if (size && api.get_tcp_table(reinterpret_cast<PMIB_TCPTABLE>(buf.data()), &size, FALSE) == NO_ERROR) {
      auto *table = reinterpret_cast<PMIB_TCPTABLE>(buf.data());
      counts.tcp4 = table->dwNumEntries;
      for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        counts.tcp_states[win_tcp_state(table->table[i].dwState)]++;
      }
    }
  }

  // TCP IPv6 (available on newer systems; loaded dynamically).
  if (api.get_extended_tcp_table) {
    DWORD size = 0;
    api.get_extended_tcp_table(NULL, &size, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_ALL, 0);
    std::vector<char> buf(size);
    if (size && api.get_extended_tcp_table(buf.data(), &size, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_ALL, 0) == NO_ERROR) {
      auto *table = reinterpret_cast<tcp6_table_owner_pid_compat *>(buf.data());
      counts.tcp6 = table->dwNumEntries;
      for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        counts.tcp_states[win_tcp_state(table->table[i].state)]++;
      }
    }
  }

  // UDP IPv4 (legacy API fallback keeps XP compatibility).
  if (api.get_udp_table) {
    ULONG size = 0;
    api.get_udp_table(NULL, &size, FALSE);
    std::vector<char> buf(size);
    if (size && api.get_udp_table(reinterpret_cast<PMIB_UDPTABLE>(buf.data()), &size, FALSE) == NO_ERROR) {
      auto *table = reinterpret_cast<PMIB_UDPTABLE>(buf.data());
      counts.udp4 = table->dwNumEntries;
    }
  }

  // UDP IPv6 (available on newer systems; loaded dynamically).
  if (api.get_extended_udp_table) {
    DWORD size = 0;
    api.get_extended_udp_table(NULL, &size, FALSE, AF_INET6, UDP_TABLE_OWNER_PID, 0);
    std::vector<char> buf(size);
    if (size && api.get_extended_udp_table(buf.data(), &size, FALSE, AF_INET6, UDP_TABLE_OWNER_PID, 0) == NO_ERROR) {
      auto *table = reinterpret_cast<udp6_table_owner_pid_compat *>(buf.data());
      counts.udp6 = table->dwNumEntries;
    }
  }

  if (counts.none()) {
    error = "Failed to enumerate connections via iphlpapi";
    return false;
  }
  return true;
}

}  // namespace check_connections_internal
}  // namespace check_net
