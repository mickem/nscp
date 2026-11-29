// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "mysql_client.hpp"

#include <algorithm>
// std::tolower lives in <cctype>. libstdc++ drags it in through <algorithm>,
// MSVC's does not, so leaving it out builds on Linux and fails on Windows.
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace mysql_client {

std::string resolve_request_mode(connection_info &info) {
  std::string named;
  for (const std::string &option : info.inline_options) {
    if (named.find(option + "=") != std::string::npos) continue;
    if (!named.empty()) named += ", ";
    named += option + "=";
  }

  if (!info.target.empty()) {
    if (!info.inline_options.empty())
      return "target= selects a server configured in [/settings/mysql/targets], so it cannot be combined with " + named +
             ", which describe a connection of the request's own.";
    const auto it = info.targets.find(info.target);
    if (it == info.targets.end()) return "Unknown target '" + info.target + "': it is not defined in [/settings/mysql/targets].";
    // host or host:port; a port that is not a number is left in the host,
    // where the connect reports it.
    std::string host = it->second;
    const std::size_t colon = host.rfind(':');
    if (colon != std::string::npos && colon + 1 < host.size() &&
        std::all_of(host.begin() + static_cast<std::ptrdiff_t>(colon) + 1, host.end(), [](const char c) { return c >= '0' && c <= '9'; })) {
      info.port = std::atoi(host.c_str() + colon + 1);
      host = host.substr(0, colon);
    }
    info.host = host;
    info.socket.clear();  // the target names a TCP host, which a socket would win over
    return "";
  }

  if (info.inline_options.empty()) return "";

  if (!info.user_from_request || !info.password_from_request) {
    return "The request names its own connection (" + named +
           "), so it must also supply its own user= and password=: the credentials configured in /settings/mysql are only used for the "
           "connection configured there, or for a server listed in [/settings/mysql/targets] with target=.";
  }
  const bool host_named = std::find(info.inline_options.begin(), info.inline_options.end(), "host") != info.inline_options.end();
  const bool port_named = std::find(info.inline_options.begin(), info.inline_options.end(), "port") != info.inline_options.end();
  if (!info.socket.empty()) {
    if (port_named && !host_named)
      return "port= does not apply: the configured connection goes through the socket '" + info.socket + "'. Name host= as well to connect over TCP.";
    if (host_named) info.socket.clear();
  }
  info.defaults_file.clear();
  return "";
}

std::size_t result::find_column(const std::string &col) const {
  for (std::size_t i = 0; i < columns.size(); i++) {
    if (columns[i] == col) return i;
  }
  throw mysql_exception("Column not found in result set: " + col);
}

std::string result::get_string(std::size_t row, const std::string &col) const { return get_string(row, find_column(col)); }

long long result::get_int(std::size_t row, const std::string &col) const { return get_int(row, find_column(col)); }

bool result::is_null(std::size_t row, const std::string &col) const { return rows[row][find_column(col)].null; }

std::string result::get_string(std::size_t row, std::size_t col) const { return rows[row][col].text; }

long long result::get_int(std::size_t row, std::size_t col) const {
  const cell &c = rows[row][col];
  if (c.null) return 0;
  char *end = nullptr;
  const long long value = std::strtoll(c.text.c_str(), &end, 10);
  // Numeric text like "99.2" parses better as a double. llround, not +0.5:
  // the latter rounds -99.6 toward zero (-99) instead of to nearest (-100).
  if (end != nullptr && *end == '.') return std::llround(std::strtod(c.text.c_str(), nullptr));
  return value;
}

std::string derive_flavor(const std::string &version, const std::string &version_comment) {
  std::string haystack = version + " " + version_comment;
  std::transform(haystack.begin(), haystack.end(), haystack.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (haystack.find("mariadb") != std::string::npos) return "mariadb";
  if (haystack.find("percona") != std::string::npos) return "percona";
  return "mysql";
}

}  // namespace mysql_client
