// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <algorithm>
#include <boost/json.hpp>
#include <cctype>
#include <cstdint>
#include <exception>
#include <functional>
#include <settings/settings_interface.hpp>
#include <stdexcept>
#include <str/format.hpp>
#include <str/utf8.hpp>
#include <str/xtos.hpp>
#include <string>
#include <vector>

// The decisions behind `nscp update` and the optional background updater: which
// release is the newest, which of its files is the installer for this build,
// whether to install it, when, and what to make of the previous attempt.
//
// Everything here is free of sockets, files and the Windows API on purpose, so
// each rule can be unit tested (self_update_test.cpp) on every platform. The
// parts that touch the outside world - the download, the digest and signature
// checks, handing the installer to msiexec - are in self_update.cpp and
// self_update_win.cpp.
namespace self_update {

constexpr const char *const section = "/settings/update";
constexpr const char *const default_url = "https://api.github.com/repos/mickem/nscp/releases";

// ---------------------------------------------------------------------------
// Versions
// ---------------------------------------------------------------------------

// A dotted version, as many as four numbers. Parsed out of a release tag
// ("v0.28.0", "0.28.0-rc1") or out of the running version string
// ("0.28.0 2026-12-01"): whatever follows the leading digits and dots is
// ignored.
struct version {
  std::vector<int> parts;

  bool valid() const { return !parts.empty(); }
  std::string to_string() const {
    std::string out;
    for (const int part : parts) out += (out.empty() ? "" : ".") + str::xtos(part);
    return out;
  }
};

inline version parse_version(const std::string &text) {
  version result;
  std::size_t i = 0;
  if (i < text.size() && (text[i] == 'v' || text[i] == 'V')) ++i;
  while (i < text.size() && result.parts.size() < 4) {
    if (!std::isdigit(static_cast<unsigned char>(text[i]))) break;
    long value = 0;
    std::size_t digits = 0;
    while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) {
      // A number nobody would release under: not a version, and not allowed
      // to overflow into one.
      if (++digits > 6) return version();
      value = value * 10 + (text[i] - '0');
      ++i;
    }
    result.parts.push_back(static_cast<int>(value));
    if (i < text.size() && text[i] == '.')
      ++i;
    else
      break;
  }
  return result;
}

// Negative when a is older than b, zero when they are the same release.
// Missing components count as zero: 0.28 and 0.28.0 are one version.
inline int compare(const version &a, const version &b) {
  const std::size_t count = (std::max)(a.parts.size(), b.parts.size());
  for (std::size_t i = 0; i < count; ++i) {
    const int left = i < a.parts.size() ? a.parts[i] : 0;
    const int right = i < b.parts.size() ? b.parts[i] : 0;
    if (left != right) return left < right ? -1 : 1;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// Releases
// ---------------------------------------------------------------------------

struct asset {
  std::string name;
  std::string url;
  // Lowercase hex SHA-256 of the file, from the release metadata. Empty when
  // the release does not publish one - and then the file is never installed.
  std::string sha256;
  std::uint64_t size = 0;
};

struct release {
  std::string tag;
  version number;
  bool prerelease = false;
  std::string page;  // where a person reads about it
  std::vector<asset> assets;
};

// "sha256:<64 hex>" as the GitHub releases API publishes it, to lowercase hex.
// Anything else - another algorithm, the wrong length - is no digest.
inline std::string parse_digest(const std::string &digest) {
  const std::string prefix = "sha256:";
  if (digest.size() != prefix.size() + 64 || digest.compare(0, prefix.size(), prefix) != 0) return "";
  std::string hex = digest.substr(prefix.size());
  for (char &c : hex) {
    if (!std::isxdigit(static_cast<unsigned char>(c))) return "";
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return hex;
}

namespace detail {
inline std::string string_member(const boost::json::object &object, const char *key) {
  const boost::json::value *value = object.if_contains(key);
  return value && value->is_string() ? std::string(value->as_string().c_str()) : std::string();
}
inline bool bool_member(const boost::json::object &object, const char *key) {
  const boost::json::value *value = object.if_contains(key);
  return value && value->is_bool() && value->as_bool();
}

inline bool read_release(const boost::json::object &object, release &out) {
  if (bool_member(object, "draft")) return false;
  out = release();
  out.tag = string_member(object, "tag_name");
  out.number = parse_version(out.tag);
  if (!out.number.valid()) return false;
  out.prerelease = bool_member(object, "prerelease");
  out.page = string_member(object, "html_url");
  const boost::json::value *assets = object.if_contains("assets");
  if (assets && assets->is_array()) {
    for (const boost::json::value &entry : assets->as_array()) {
      if (!entry.is_object()) continue;
      const boost::json::object &item = entry.as_object();
      asset a;
      a.name = string_member(item, "name");
      a.url = string_member(item, "browser_download_url");
      a.sha256 = parse_digest(string_member(item, "digest"));
      const boost::json::value *size = item.if_contains("size");
      if (size && size->is_int64() && size->as_int64() > 0) a.size = static_cast<std::uint64_t>(size->as_int64());
      if (size && size->is_uint64()) a.size = size->as_uint64();
      if (a.name.empty() || a.url.empty()) continue;
      out.assets.push_back(a);
    }
  }
  return true;
}
}  // namespace detail

// Read what the releases API answered: one release (…/releases/latest,
// …/releases/tags/<tag>) or a list (…/releases). From a list the newest
// version wins, not the first entry: the API orders by creation date, and a
// late patch to an old line must not read as the latest release. Drafts are
// never considered, pre-releases only when asked for.
inline bool parse_releases(const std::string &payload, const bool include_prerelease, release &out, std::string &error) {
  try {
    const boost::json::value root = boost::json::parse(payload);
    if (root.is_object()) {
      release candidate;
      if (!detail::read_release(root.as_object(), candidate)) {
        error = "the answer names no usable release (a draft, or a tag that is not a version)";
        return false;
      }
      if (candidate.prerelease && !include_prerelease) {
        error = "release " + candidate.tag + " is a pre-release";
        return false;
      }
      out = candidate;
      return true;
    }
    if (root.is_array()) {
      bool found = false;
      for (const boost::json::value &entry : root.as_array()) {
        if (!entry.is_object()) continue;
        release candidate;
        if (!detail::read_release(entry.as_object(), candidate)) continue;
        if (candidate.prerelease && !include_prerelease) continue;
        if (!found || compare(out.number, candidate.number) < 0) out = candidate;
        found = true;
      }
      if (!found) error = include_prerelease ? "no releases found" : "no stable releases found";
      return found;
    }
    error = "unexpected JSON in the answer";
    return false;
  } catch (const std::exception &e) {
    error = std::string("the answer is not JSON: ") + utf8::utf8_from_native(e.what());
    return false;
  }
}

// The url to ask for a release: a given tag, or the newest. `base` is the
// `url` setting. Only a url that ends in /releases is taken to be the GitHub
// API (or a mirror of it) and extended; anything else is asked as given, and
// may answer with either shape.
inline std::string release_url(const std::string &base, const std::string &tag, const bool include_prerelease) {
  const std::string suffix = "/releases";
  const bool api = base.size() >= suffix.size() && base.compare(base.size() - suffix.size(), suffix.size(), suffix) == 0;
  if (!api) return base;
  if (!tag.empty()) return base + "/tags/" + tag;
  // /latest is the newest stable release; the list is the only place a
  // pre-release shows up.
  return include_prerelease ? base : base + "/latest";
}

// A tag goes into a url: keep it to what a tag of ours can hold.
inline bool valid_tag(const std::string &tag) {
  if (tag.empty() || tag.size() > 64) return false;
  for (const char c : tag) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '_') return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// The installer for this build
// ---------------------------------------------------------------------------

// The flavours a release ships an MSI for (the VERSION_ARCH and RELEASE_SUFFIX
// of the top-level CMakeLists.txt). A flavour is what stands between the
// version and ".msi" in the file name: NSCP-0.28.0-Win32-legacy-xp.msi.
inline bool has_installer(const std::string &flavour) { return flavour == "x64" || flavour == "Win32" || flavour == "ARM64" || flavour == "Win32-legacy-xp"; }

// Pick the installer of `flavour` out of a release. Matched on the whole
// name, so Win32 does not pick up Win32-legacy-xp, and refused unless exactly
// one file answers to it.
inline bool select_installer(const release &rel, const std::string &flavour, asset &out, std::string &error) {
  if (!has_installer(flavour)) {
    error = "there is no installer for this build (" + flavour + ")";
    return false;
  }
  const std::string wanted = "NSCP-" + rel.number.to_string() + "-" + flavour + ".msi";
  const std::string by_tag = "NSCP-" + rel.tag + "-" + flavour + ".msi";
  int matches = 0;
  for (const asset &a : rel.assets) {
    if (a.name != wanted && a.name != by_tag) continue;
    out = a;
    ++matches;
  }
  if (matches == 1) return true;
  error = matches == 0 ? "release " + rel.tag + " has no " + wanted : "release " + rel.tag + " lists " + wanted + " more than once";
  return false;
}

// ---------------------------------------------------------------------------
// Whether to install
// ---------------------------------------------------------------------------

struct decision {
  bool install = false;
  std::string reason;
};

// `force` is the operator saying "this version, whatever is installed": it
// allows a reinstall of the running version and a downgrade. The background
// updater never forces.
inline decision decide(const version &current, const version &target, const bool force) {
  decision d;
  const int order = compare(current, target);
  if (order < 0) {
    d.install = true;
    d.reason = target.to_string() + " is newer than the running " + current.to_string();
  } else if (order == 0) {
    d.install = force;
    d.reason = force ? "reinstalling " + target.to_string() : "already running " + current.to_string();
  } else {
    d.install = force;
    d.reason = force ? "downgrading from " + current.to_string() + " to " + target.to_string()
                     : target.to_string() + " is older than the running " + current.to_string();
  }
  return d;
}

// ---------------------------------------------------------------------------
// Urls
// ---------------------------------------------------------------------------

inline bool is_https(const std::string &url) { return url.compare(0, 8, "https://") == 0; }
inline bool is_http(const std::string &url) { return url.compare(0, 7, "http://") == 0; }

// Whether a url may be fetched at all. Plain http carries the release
// metadata - and with it the digest the installer is checked against - where
// anyone on the path can rewrite it, so it takes the boot.ini opt-in that
// allows a plaintext settings source.
inline bool allowed_url(const std::string &url, const bool allow_plaintext, std::string &error) {
  if (is_https(url)) return true;
  if (is_http(url)) {
    if (allow_plaintext) return true;
    error = "refusing the unencrypted url " + url + " (set [tls] allow plaintext = true in boot.ini to allow it)";
    return false;
  }
  error = "not an http(s) url: " + url;
  return false;
}

// Where a redirect leads. A Location is an absolute url, or a path on the
// host that sent it; anything else is not followed.
inline std::string resolve_redirect(const std::string &from, const std::string &location) {
  if (is_https(location) || is_http(location)) return location;
  if (location.empty() || location[0] != '/' || (location.size() > 1 && location[1] == '/')) return "";
  const std::size_t scheme = from.find("://");
  if (scheme == std::string::npos) return "";
  const std::size_t path = from.find('/', scheme + 3);
  return (path == std::string::npos ? from : from.substr(0, path)) + location;
}

// ---------------------------------------------------------------------------
// The maintenance window
// ---------------------------------------------------------------------------

// When the background updater may install: "02:00-04:30", local time. A
// window that ends before it starts runs past midnight. Empty is any time.
struct window {
  bool always = true;
  int from = 0;  // minutes into the day
  int to = 0;

  bool contains(const int minute_of_day) const {
    if (always) return true;
    if (from <= to) return minute_of_day >= from && minute_of_day < to;
    return minute_of_day >= from || minute_of_day < to;
  }
};

inline bool parse_window(const std::string &text, window &out, std::string &error) {
  out = window();
  std::string value;
  for (const char c : text) {
    if (!std::isspace(static_cast<unsigned char>(c))) value += c;
  }
  if (value.empty()) return true;
  const auto clock = [](const std::string &part, int &minutes) {
    if (part.size() != 5 || part[2] != ':') return false;
    for (const std::size_t i : {0u, 1u, 3u, 4u}) {
      if (!std::isdigit(static_cast<unsigned char>(part[i]))) return false;
    }
    const int hour = (part[0] - '0') * 10 + (part[1] - '0');
    const int minute = (part[3] - '0') * 10 + (part[4] - '0');
    if (hour > 23 || minute > 59) return false;
    minutes = hour * 60 + minute;
    return true;
  };
  const std::size_t dash = value.find('-');
  int from = 0, to = 0;
  if (dash == std::string::npos || !clock(value.substr(0, dash), from) || !clock(value.substr(dash + 1), to)) {
    error = "expected HH:MM-HH:MM, for instance 02:00-04:00";
    return false;
  }
  if (from == to) {
    error = "the window is empty: it starts and ends at " + value.substr(0, dash);
    return false;
  }
  out.always = false;
  out.from = from;
  out.to = to;
  return true;
}

// ---------------------------------------------------------------------------
// The previous attempt
// ---------------------------------------------------------------------------

// What is written next to the staged installer before it is started, and read
// back by the next process: the install replaces the one that started it, so
// this file is the only thing that survives to say how it went.
struct attempt {
  std::string from;    // version running when the installer was started
  std::string target;  // version it was to install
  std::int64_t started = 0;
  std::string log;        // the msiexec log
  bool reported = false;  // the outcome has been logged once already

  bool valid() const { return !target.empty(); }
};

inline std::string to_json(const attempt &a) {
  boost::json::object o;
  o["from"] = a.from;
  o["target"] = a.target;
  o["started"] = a.started;
  o["log"] = a.log;
  o["reported"] = a.reported;
  return boost::json::serialize(o);
}

inline attempt attempt_from_json(const std::string &text) {
  attempt a;
  try {
    const boost::json::value root = boost::json::parse(text);
    if (!root.is_object()) return attempt();
    const boost::json::object &o = root.as_object();
    a.from = detail::string_member(o, "from");
    a.target = detail::string_member(o, "target");
    a.log = detail::string_member(o, "log");
    a.reported = detail::bool_member(o, "reported");
    const boost::json::value *started = o.if_contains("started");
    if (started && started->is_int64()) a.started = started->as_int64();
  } catch (const std::exception &) {
    return attempt();
  }
  return a;
}

enum class outcome {
  none,       // nothing was attempted
  succeeded,  // the running version is the one the installer was to install
  failed,     // the installer was started and this is still another version
};

inline outcome assess(const attempt &a, const version &running) {
  if (!a.valid()) return outcome::none;
  const version target = parse_version(a.target);
  return target.valid() && compare(target, running) == 0 ? outcome::succeeded : outcome::failed;
}

// Whether the background updater leaves `target` alone because it already
// tried: an installer that failed once will fail the same way an hour later,
// and each try stops the service. The same version is tried again after
// `retry_seconds`, a newer one at once.
inline bool held_back(const attempt &a, const version &running, const version &target, const std::int64_t now, const std::int64_t retry_seconds) {
  if (assess(a, running) != outcome::failed) return false;
  if (compare(parse_version(a.target), target) != 0) return false;
  // A clock that went backwards must not hold a version back for good.
  if (now < a.started) return false;
  return now - a.started < retry_seconds;
}

// ---------------------------------------------------------------------------
// The installer command
// ---------------------------------------------------------------------------

// What msiexec is started with (argv[0] excluded). Quiet, because nobody is
// there to answer a dialog; no restart of the machine on our say-so; and a
// verbose log, which is all there is to read when it fails.
inline std::vector<std::string> installer_arguments(const std::string &msi, const std::string &log) { return {"/i", msi, "/qn", "/norestart", "/l*v", log}; }

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

struct config {
  bool automatic = false;
  bool experimental = false;
  std::string url = default_url;
  std::string tls_version = "tlsv1.2+";
  std::string verify_mode = "peer";
  std::string ca;
  unsigned int timeout_seconds = 60;
  unsigned long check_interval = 24 * 60 * 60;
  unsigned long retry_interval = 7 * 24 * 60 * 60;
  window when;
  bool require_signature = true;
  std::string folder;
  // From boot.ini, not from this section: see allowed_url().
  bool allow_plaintext = false;
  // Also from boot.ini ([proxy] url and no_proxy): the proxy the agent
  // reaches the outside world through is one answer for the whole agent.
  std::string proxy_url;
  std::string no_proxy;
};

// Declare one key and return its value; the same shape as fleet_settings.
typedef std::function<std::string(const char *key, const char *type, const char *title, const char *description, const char *fallback)> key_reader;

// [/settings/update], read in one place so each description sits next to what
// is made of the value. Whatever cannot be used is reported in `errors` and
// the default stays in force for that key.
inline config read(const key_reader &key, std::vector<std::string> &errors) {
  config c;
  c.automatic = settings::settings_interface::string_to_bool(
      key("automatic", "bool", "Install new releases automatically",
          "Let the running service install a newer release of NSClient++ by itself. Off by default. Only on Windows, and only for a copy installed "
          "by the MSI: the service downloads the installer for its own architecture, checks it against the published SHA-256 and the publisher's "
          "signature, and hands it to the Windows Installer, which stops the service, replaces it and starts it again. `nscp update` does the "
          "same thing once, by hand, whatever this is set to. Read when the service starts.",
          "false"));
  const std::string channel = key("channel", "string", "Release channel",
                                  "Which releases are considered: `stable` (the default) or `experimental`, which also takes pre-releases.", "stable");
  if (channel == "experimental") {
    c.experimental = true;
  } else if (channel != "stable") {
    errors.push_back("Invalid update 'channel' value '" + channel + "', falling back to stable: expected stable or experimental");
  }
  c.when = window();
  const std::string when = key("window", "string", "Maintenance window",
                               "When the service may install a release by itself, as HH:MM-HH:MM in local time (02:00-04:00; a window that ends "
                               "before it starts runs past midnight). Empty, the default, is any time. An install stops the service for as long as "
                               "the installer runs. `nscp update --install` is not held to the window.",
                               "");
  std::string window_error;
  if (!parse_window(when, c.when, window_error)) {
    // Not "any time": someone who asked for a window and mistyped it did not
    // ask for an install in the middle of the day.
    errors.push_back("Invalid update 'window' value '" + when + "': " + window_error + ". Automatic updates stay off until it is corrected");
    c.automatic = false;
  }
  const auto duration = [&key, &errors](const char *name, const char *title, const char *description, const char *fallback, const long least,
                                        unsigned long &target) {
    const std::string value = key(name, "string", title, description, fallback);
    try {
      const long seconds = str::format::stox_as_time_sec<long>(value, "s");
      if (seconds < least) throw std::invalid_argument("must be at least " + str::xtos(least) + "s");
      target = static_cast<unsigned long>(seconds);
    } catch (const std::exception &e) {
      errors.push_back(std::string("Invalid update '") + name + "' value '" + value + "', falling back to " + fallback + ": " +
                       utf8::utf8_from_native(e.what()));
    }
  };
  duration("check interval", "Check interval",
           "How often the service asks for the newest release while `automatic` is on. At least 1h: the GitHub API limits how often an address "
           "may ask.",
           "24h", 3600, c.check_interval);
  duration("retry interval", "Retry interval",
           "How long the service waits before it tries a release again after an install of it did not take. Each try stops the service, so a "
           "release that fails to install is not retried on every check. A newer release is tried at once.",
           "7d", 3600, c.retry_interval);
  unsigned long timeout = c.timeout_seconds;
  duration("timeout", "Request timeout", "How long a single read or write may take while asking for a release or downloading it.", "60s", 1, timeout);
  c.timeout_seconds = static_cast<unsigned int>(timeout);
  c.url = key("url", "string", "Release url",
              "Where releases are looked up: the GitHub releases API, or a mirror that answers the same way. The answer names the installer and "
              "its SHA-256; the installer itself is downloaded from the address the answer gives.",
              default_url);
  c.tls_version = key("tls version", "string", "Minimum TLS version", "The TLS version used for the lookup and the download.", "tlsv1.2+");
  c.verify_mode = key("verify mode", "string", "TLS verify mode",
                      "How the server certificate is verified. `peer` (the default) validates it against the CA bundle; with `none` nothing "
                      "says the release metadata came from where it claims to.",
                      "peer");
  c.ca = key("ca", "string", "CA bundle", "The CA bundle the server certificate is verified against.", "${ca-path}");
  c.require_signature = settings::settings_interface::string_to_bool(
      key("require signature", "bool", "Require the publisher's signature",
          "Only install an MSI that carries a valid Authenticode signature from the same publisher as the running nscp.exe. Turn this off only "
          "for builds of your own that are not signed: the SHA-256 from the release metadata is then the only check.",
          "true"));
  c.folder = key("folder", "string", "Download folder",
                 "Where the installer and its log are kept. On Windows the folder is restricted to SYSTEM and Administrators before anything is "
                 "written into it.",
                 "${cache-folder}/update");
  return c;
}

}  // namespace self_update
