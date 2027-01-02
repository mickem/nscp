// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// check_connections on Linux: the socket tables under /proc/net.

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "check_connections_internal.hpp"

namespace check_net {
namespace check_connections_internal {

namespace {

// Count rows in /proc/net/<file>. Each data line has the form:
//   "  N: local rem state ..."
// We only need the 4th field (state) as a hex byte.
void count_proc_net(const std::string &path, bool is_tcp, connection_counts &counts, long long &proto_total) {
  std::ifstream f(path);
  if (!f) return;
  std::string line;
  // Skip header.
  if (!std::getline(f, line)) return;
  while (std::getline(f, line)) {
    std::vector<std::string> parts;
    std::istringstream iss(line);
    std::string tok;
    while (iss >> tok) parts.push_back(tok);
    if (parts.size() < 4) continue;
    proto_total++;
    if (!is_tcp) continue;
    unsigned int state_val = 0;
    try {
      state_val = std::stoul(parts[3], nullptr, 16);
    } catch (...) {
      continue;
    }
    counts.tcp_states[linux_tcp_state(state_val)]++;
  }
}

}  // namespace

bool read_connection_counts(connection_counts &counts, std::string &error) {
  count_proc_net("/proc/net/tcp", true, counts, counts.tcp4);
  count_proc_net("/proc/net/tcp6", true, counts, counts.tcp6);
  count_proc_net("/proc/net/udp", false, counts, counts.udp4);
  count_proc_net("/proc/net/udp6", false, counts, counts.udp6);

  if (counts.none()) {
    error = "Failed to read /proc/net/{tcp,tcp6,udp,udp6}";
    return false;
  }
  return true;
}

}  // namespace check_connections_internal
}  // namespace check_net
