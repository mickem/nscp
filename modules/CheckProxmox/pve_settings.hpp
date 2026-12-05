// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// API configuration for the CheckProxmox commands: what the operator wrote
// under [/settings/proxmox], and how it resolves into the list of API
// endpoints to try and the API token to send to them.
//
// The server and the credential are an operator decision. A check request
// selects nothing here: no `url=`, `host=` or `token=` argument exists,
// because a caller who can run a check (over REST, anyone holding
// `queries.execute`) must not be able to point the agent - and its API token -
// at a server of their choosing. The same rule, for the same reason, as
// CheckKubernetes' kube_settings.hpp.

#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <cstddef>
#include <file_helpers.hpp>
#include <limits>
#include <string>
#include <vector>

namespace pve_checks {

// The section every message names, so the operator knows where to look.
inline const char *settings_path() { return "[/settings/proxmox]"; }

// Module-level settings, straight from [/settings/proxmox].
struct settings {
  std::string url = "https://localhost:8006";  // one or more base urls, comma separated, tried in order
  std::string token_id;                        // user@realm!tokenid
  std::string token_secret;                    // the token's secret (registered with add_password: redacted in listings)
  std::string token_file;                      // a file holding the secret only, read at check time; wins over `token secret`
  std::string node;                            // empty = auto, "*" = all nodes, else a comma separated list of node names
  std::string ca;                              // CA bundle (file or hashed directory); the ${ca-path} default is expanded by the settings layer
  std::string verify_mode = "peer";
  std::string tls_version = "tlsv1.2+";
  int timeout = 10;          // per network step, seconds; each endpoint tried costs up to this much when it is down
  int max_response_mb = 16;  // fetch() buffer cap
  // Not a setting: the agent's host name, filled in when the module loads,
  // for the automatic node scope (see pve_scope.hpp).
  std::string local_hostname;
};

// One API endpoint: a node's (or a load balancer's) pveproxy. Always https:
// pveproxy serves the API over TLS only, and the token must not cross the
// network in cleartext.
struct endpoint {
  std::string host;
  std::string port = "8006";
  std::string base_path;  // path prefix for an API behind a path-routing reverse proxy; /api2/json is appended to it

  // host[:port] for the Host header and messages; an IPv6 literal is bracketed.
  std::string host_header() const {
    const std::string h = host.find(':') != std::string::npos ? "[" + host + "]" : host;
    return port == "443" ? h : h + ":" + port;
  }
  // The address as it appears in messages and the `url` keyword: never the token.
  std::string address() const { return "https://" + host_header() + base_path; }
  // Where an API path is requested: <base>/api2/json<path>.
  std::string request_path(const std::string &api_path) const { return base_path + "/api2/json" + api_path; }
};

// Everything the fetcher needs, and nothing a check can change.
struct target {
  std::vector<endpoint> endpoints;
  std::string token_id;
  std::string token_secret;
  std::string credential;  // which setting holds the secret, for the 401 message
  std::string ca;
  std::string verify_mode = "peer";
  std::string tls_version = "tlsv1.2+";
  int timeout = 10;
  std::size_t max_response_bytes = 16u * 1024u * 1024u;

  // The value of the Authorization header. Never put this, or the secret,
  // into a message: see redact() in pve_client.hpp.
  std::string authorization() const { return "PVEAPIToken=" + token_id + "=" + token_secret; }

  // Every endpoint, for messages: "https://a:8006, https://b:8006".
  std::string addresses() const {
    std::string out;
    for (const endpoint &e : endpoints) out += (out.empty() ? "" : ", ") + e.address();
    return out;
  }
};

namespace detail {

inline bool has_control_or_space(const std::string &s) {
  for (const char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u == 0x7f) return true;
  }
  return false;
}

// A token file holds the secret and, typically, a trailing newline.
inline bool read_secret_file(const std::string &path, std::string &secret, std::string &error) {
  std::string data;
  try {
    data = file_helpers::read_file_as_string(path);
  } catch (const std::exception &) {
    error = "Failed to read token file '" + path + "'";
    return false;
  }
  boost::algorithm::trim(data);
  if (data.empty()) {
    error = "Token file '" + path + "' is empty";
    return false;
  }
  secret = data;
  return true;
}

}  // namespace detail

// Split one "https://host:8006[/prefix]" into an endpoint. A bare "host" or
// "host:port" is https; the port defaults to 8006, pveproxy's. A trailing
// /api2/json is accepted and dropped (it is what the API documentation
// shows as the base url), so either form works.
inline bool parse_url(const std::string &url_in, endpoint &out, std::string &error) {
  out = endpoint();
  std::string url = url_in;
  boost::algorithm::trim(url);
  if (url.empty()) {
    error = "empty url";
    return false;
  }
  std::string rest = url;
  const auto scheme_end = url.find("://");
  if (scheme_end != std::string::npos) {
    // Schemes are case-insensitive (RFC 3986 3.1): HTTPS:// is https.
    const std::string scheme = boost::algorithm::to_lower_copy(url.substr(0, scheme_end));
    if (scheme != "https") {
      error = "'" + url + "' is not https: the Proxmox VE API is served over https only, and the API token must not be sent in cleartext";
      return false;
    }
    rest = url.substr(scheme_end + 3);
  }
  const auto path_start = rest.find('/');
  std::string authority = rest;
  if (path_start != std::string::npos) {
    authority = rest.substr(0, path_start);
    std::string path = rest.substr(path_start);
    while (!path.empty() && path.back() == '/') path.pop_back();
    const std::string api = "/api2/json";
    if (path.size() >= api.size() && path.compare(path.size() - api.size(), api.size(), api) == 0) path.erase(path.size() - api.size());
    out.base_path = path;
  }
  if (authority.find('@') != std::string::npos) {
    error = "'" + url + "' carries user information: put the credential in `token id` / `token secret`, not in the url";
    return false;
  }
  if (authority.empty()) {
    error = "'" + url + "' has no host";
    return false;
  }
  if (authority[0] == '[') {
    const auto close = authority.find(']');
    if (close == std::string::npos) {
      error = "'" + url + "' has an unterminated IPv6 literal";
      return false;
    }
    out.host = authority.substr(1, close - 1);
    if (close + 1 < authority.size()) {
      if (authority[close + 1] != ':' || close + 2 >= authority.size()) {
        error = "'" + url + "' has an invalid port";
        return false;
      }
      out.port = authority.substr(close + 2);
    }
  } else {
    const auto colon = authority.rfind(':');
    if (colon != std::string::npos && authority.find(':') == colon) {
      out.host = authority.substr(0, colon);
      out.port = authority.substr(colon + 1);
    } else {
      out.host = authority;
    }
  }
  if (out.host.empty()) {
    error = "'" + url + "' has no host";
    return false;
  }
  if (out.port.empty()) {
    error = "'" + url + "' has an empty port";
    return false;
  }
  for (const char c : out.port) {
    if (c < '0' || c > '9') {
      error = "'" + url + "' has an invalid port '" + out.port + "'";
      return false;
    }
  }
  // Digits only, so the length bounds the value before it is converted.
  if (out.port.size() > 5 || std::stoi(out.port) < 1 || std::stoi(out.port) > 65535) {
    error = "'" + url + "' has an invalid port '" + out.port + "': a port is 1-65535";
    return false;
  }
  if (detail::has_control_or_space(out.host) || detail::has_control_or_space(out.base_path)) {
    error = "'" + url + "' contains whitespace or control characters";
    return false;
  }
  return true;
}

// Parse the comma separated `url` setting. Every entry must parse: a typo in
// the second url would otherwise only surface on the day the first node is
// down.
inline bool parse_urls(const std::string &setting, std::vector<endpoint> &out, std::string &error) {
  out.clear();
  std::string::size_type start = 0;
  while (start <= setting.size()) {
    const auto comma = setting.find(',', start);
    std::string item = setting.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    boost::algorithm::trim(item);
    if (!item.empty()) {
      endpoint e;
      if (!parse_url(item, e, error)) return false;
      out.push_back(e);
    }
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  if (out.empty()) {
    error = "no url given";
    return false;
  }
  return true;
}

// "user@realm!tokenid": the form `pveum user token add` prints as
// full-tokenid. The header is PVEAPIToken=<id>=<secret>, so neither part may
// carry an '=' or anything that would end the header line.
inline bool valid_token_id(const std::string &id) {
  const auto at = id.find('@');
  const auto bang = id.find('!');
  if (at == std::string::npos || bang == std::string::npos) return false;
  if (at == 0 || bang < at + 2 || bang + 1 >= id.size()) return false;
  if (id.find('=') != std::string::npos || id.find('!', bang + 1) != std::string::npos) return false;
  return !detail::has_control_or_space(id);
}

// Resolve the settings into a target. False with `error` set when the
// configuration cannot be used; the message says which setting to fix and
// never contains the secret.
inline bool resolve_target(const settings &s, target &out, std::string &error) {
  out = target();
  const std::string where = settings_path();
  if (s.timeout <= 0) {
    // The HTTP client reads 0 as "no deadline", which would let one stalled
    // node hold a check (and the thread running it) forever.
    error = "Invalid `timeout` under " + where + ": " + std::to_string(s.timeout) + " - give the deadline for each request in seconds, a positive number";
    return false;
  }
  if (s.max_response_mb < 0) {
    error = "Invalid `max response size` under " + where + ": " + std::to_string(s.max_response_mb) + " - give the cap in megabytes, or 0 for no cap";
    return false;
  }
  out.timeout = s.timeout;
  // Computed wide and clamped: on a 32-bit build 4096 MB and up does not fit
  // a size_t, and the wrapped value (0) is what the client reads as no cap.
  const unsigned long long cap = static_cast<unsigned long long>(s.max_response_mb) * 1024ull * 1024ull;
  const unsigned long long size_max = (std::numeric_limits<std::size_t>::max)();
  out.max_response_bytes = static_cast<std::size_t>(cap > size_max ? size_max : cap);
  out.ca = s.ca;
  out.verify_mode = s.verify_mode;
  out.tls_version = s.tls_version;

  if (!parse_urls(s.url, out.endpoints, error)) {
    error = "Invalid `url` under " + where + ": " + error;
    return false;
  }

  std::string id = s.token_id;
  boost::algorithm::trim(id);
  if (id.empty()) {
    error = "No API token configured for Proxmox VE: set `token id` (user@realm!tokenid) and `token secret` (or `token file`) under " + where;
    return false;
  }
  if (!valid_token_id(id)) {
    error = "Invalid `token id` under " + where + ": '" + id + "' - expected user@realm!tokenid, e.g. nscp@pve!monitoring";
    return false;
  }
  out.token_id = id;

  if (!s.token_file.empty()) {
    if (!detail::read_secret_file(s.token_file, out.token_secret, error)) {
      error = "Invalid `token file` under " + where + ": " + error;
      return false;
    }
    out.credential = "`token file` ('" + s.token_file + "') under " + where;
  } else {
    out.token_secret = s.token_secret;
    boost::algorithm::trim(out.token_secret);
    out.credential = "`token secret` under " + where;
  }
  if (out.token_secret.empty()) {
    error = "No secret for the API token '" + id + "': set `token secret` or `token file` under " + where;
    return false;
  }
  if (out.token_secret.find('=') != std::string::npos || detail::has_control_or_space(out.token_secret)) {
    // Not echoed: whatever it is, it is meant to be secret.
    error = "Invalid API token secret (" + out.credential + "): it contains whitespace, '=' or control characters";
    return false;
  }
  return true;
}

}  // namespace pve_checks
