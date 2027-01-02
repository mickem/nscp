// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <cctype>
#include <string>
#include <vector>

// What one exporter is configured as, and the pure helpers that read it. No
// I/O and no dependency on the agent, so all of it is unit tested directly.
namespace exporters {

struct target_config {
  // The section name: the `<name>` of /api/v2/exporters/<name>/metrics.
  std::string name;
  // Where the exporter serves its metrics.
  std::string url;
  // Seconds a scrape may wait on the exporter for each read.
  int timeout = 10;
};

// The name is a URL path segment, a settings section and part of log lines,
// so it is held to ASCII letters, digits, '-' and '_'. It starts with a letter
// or a digit: the web server hands it over as the value of `--name`, and one
// with a leading dash would be read as an option. Spelled out rather than
// isalnum(), which follows the process locale.
inline bool valid_name(const std::string &name) {
  if (name.empty() || name.size() > 64) return false;
  const auto alnum = [](const char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
  if (!alnum(name[0])) return false;
  for (const char c : name) {
    if (!alnum(c) && c != '-' && c != '_') return false;
  }
  return true;
}

struct endpoint {
  std::string host;
  std::string port;
  // Path and query, as sent on the request line.
  std::string path;
  // Host and port as the Host header carries them ([::1]:9100 for IPv6).
  std::string authority;
};

// Read the URL an exporter is scraped at. Plain HTTP only: the exporters
// this fronts listen on the loopback interface, and the TLS a scraper sees is
// the agent's. False, with `error` set, for anything else.
inline bool parse_url(const std::string &url, endpoint &out, std::string &error) {
  const std::string scheme = "http://";
  if (url.size() < scheme.size()) {
    error = url.empty() ? "no url is set" : "the url must start with http://";
    return false;
  }
  for (std::size_t i = 0; i < scheme.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(url[i])) != scheme[i]) {
      error = url.compare(0, 8, "https://") == 0 ? "https is not supported: the exporter is read over plain http, and the agent's web server adds the TLS"
                                                 : "the url must start with http://";
      return false;
    }
  }
  for (const char c : url) {
    // A space or a control character would end the request line early, and
    // what followed it would be read as headers.
    if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7f) {
      error = "the url holds a space or a control character";
      return false;
    }
  }
  const std::string rest = url.substr(scheme.size());
  const std::size_t slash = rest.find_first_of("/?#");
  const std::string hostport = slash == std::string::npos ? rest : rest.substr(0, slash);
  std::string path = slash == std::string::npos ? "" : rest.substr(slash);
  const std::size_t fragment = path.find('#');
  if (fragment != std::string::npos) path.erase(fragment);
  if (path.empty() || path[0] != '/') path = "/" + path;
  if (hostport.find('@') != std::string::npos) {
    error = "credentials in the url are not supported";
    return false;
  }
  std::string host, port;
  if (!hostport.empty() && hostport[0] == '[') {
    // [::1]:9100
    const std::size_t close = hostport.find(']');
    if (close == std::string::npos) {
      error = "the url has an IPv6 address that is never closed";
      return false;
    }
    host = hostport.substr(1, close - 1);
    const std::string tail = hostport.substr(close + 1);
    if (!tail.empty()) {
      if (tail[0] != ':') {
        error = "the url has text between the address and the port";
        return false;
      }
      port = tail.substr(1);
    }
  } else {
    const std::size_t colon = hostport.find(':');
    host = hostport.substr(0, colon);
    if (colon != std::string::npos) port = hostport.substr(colon + 1);
  }
  if (host.empty()) {
    error = "the url names no host";
    return false;
  }
  if (port.empty()) port = "80";
  if (port.size() > 5) {
    error = "the url has a port that is not a number between 1 and 65535";
    return false;
  }
  int number = 0;
  for (const char c : port) {
    if (c < '0' || c > '9') {
      error = "the url has a port that is not a number between 1 and 65535";
      return false;
    }
    number = number * 10 + (c - '0');
  }
  if (number < 1 || number > 65535) {
    error = "the url has a port that is not a number between 1 and 65535";
    return false;
  }
  out.host = host;
  out.port = port;
  out.path = path;
  out.authority = (host.find(':') != std::string::npos ? "[" + host + "]" : host) + ":" + port;
  return true;
}

// The exporters `nscp exporters add --preset` knows the address of: where
// each listens when it is installed the way its own project documents.
struct preset {
  const char *name;
  const char *url;
  const char *description;
};

inline const std::vector<preset> &presets() {
  static const std::vector<preset> list = {
      {"node", "http://127.0.0.1:9100/metrics", "Prometheus node_exporter (Linux, macOS and other Unix systems)"},
      {"windows", "http://127.0.0.1:9182/metrics", "Prometheus windows_exporter (Windows)"},
  };
  return list;
}

inline const preset *find_preset(const std::string &name) {
  for (const preset &p : presets()) {
    if (name == p.name) return &p;
  }
  return nullptr;
}

}  // namespace exporters
