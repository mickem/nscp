// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "helper_protocol.hpp"

#include <cerrno>
#include <cstdlib>
#include <sstream>

namespace check_screen {
namespace protocol {

namespace {

std::vector<std::string> split_tabs(const std::string &line) {
  std::vector<std::string> out;
  std::string::size_type start = 0;
  for (;;) {
    const std::string::size_type tab = line.find('\t', start);
    out.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
    if (tab == std::string::npos) break;
    start = tab + 1;
  }
  return out;
}

// Strict decimal: optional '-', digits only, within [lo, hi].
bool parse_long(const std::string &s, const long lo, const long hi, long &out) {
  if (s.empty() || s.size() > 12) return false;
  for (std::size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '-' && i == 0 && s.size() > 1) continue;
    if (c < '0' || c > '9') return false;
  }
  errno = 0;
  char *end = nullptr;
  const long long v = std::strtoll(s.c_str(), &end, 10);
  if (errno != 0 || end == nullptr || *end != 0) return false;
  if (v < lo || v > hi) return false;
  out = static_cast<long>(v);
  return true;
}

bool parse_flag(const std::string &s, bool &out) {
  if (s == "0") {
    out = false;
    return true;
  }
  if (s == "1") {
    out = true;
    return true;
  }
  return false;
}

// Coordinates of a virtual desktop are bounded by what Windows allows for
// one (32767 each way); anything bigger is not a monitor.
const long kMaxCoordinate = 65535;

std::string line_of(const std::vector<std::string> &fields) {
  std::string out;
  for (std::size_t i = 0; i < fields.size(); ++i) {
    if (i > 0) out.push_back('\t');
    out += escape(fields[i]);
  }
  out.push_back('\n');
  return out;
}

std::string num(const long long v) {
  std::ostringstream ss;
  ss << v;
  return ss.str();
}

std::string flag(const bool b) { return b ? "1" : "0"; }

}  // namespace

std::string escape(const std::string &field) {
  std::string out;
  out.reserve(field.size());
  for (const char c : field) {
    switch (c) {
      case '\\':
        out += "\\\\";
        break;
      case '\t':
        out += "\\t";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\n':
        out += "\\n";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) break;
        out.push_back(c);
    }
  }
  return out;
}

bool unescape(const std::string &field, std::string &out) {
  std::string res;
  res.reserve(field.size());
  for (std::size_t i = 0; i < field.size(); ++i) {
    const char c = field[i];
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) return false;
    if (c != '\\') {
      res.push_back(c);
      continue;
    }
    if (++i >= field.size()) return false;
    switch (field[i]) {
      case '\\':
        res.push_back('\\');
        break;
      case 't':
        res.push_back('\t');
        break;
      case 'r':
        res.push_back('\r');
        break;
      case 'n':
        res.push_back('\n');
        break;
      default:
        return false;
    }
  }
  if (res.size() > kMaxField) return false;
  out = res;
  return true;
}

std::vector<std::string> build_capture_args(const capture_request &request) {
  std::vector<std::string> args;
  args.push_back("capture");
  if (request.windows) args.push_back("--windows");
  for (const region_request &r : request.regions) {
    args.push_back("--region");
    args.push_back(r.name);
    args.push_back(num(r.monitor));
    args.push_back(to_string(r.area));
  }
  return args;
}

std::vector<std::string> build_snapshot_args(const snapshot_request &request) {
  std::vector<std::string> args;
  args.push_back("snapshot");
  args.push_back(request.path);
  args.push_back("--monitor");
  args.push_back(num(request.monitor));
  if (request.has_area) {
    args.push_back("--area");
    args.push_back(to_string(request.area));
  }
  return args;
}

bool parse_args(const std::vector<std::string> &args, capture_request &capture, snapshot_request &snapshot, bool &is_snapshot, std::string &error) {
  if (args.empty()) {
    error = "usage: nscp-screen-helper capture [--windows] [--region <name> <monitor> <x,y,w,h>]... | snapshot <file> [--monitor <n>] [--area <x,y,w,h>]";
    return false;
  }
  long monitor = 0;
  if (args[0] == "capture") {
    is_snapshot = false;
    capture = capture_request();
    for (std::size_t i = 1; i < args.size(); ++i) {
      if (args[i] == "--windows") {
        capture.windows = true;
      } else if (args[i] == "--region") {
        if (i + 3 >= args.size()) {
          error = "--region needs a name, a monitor and an area";
          return false;
        }
        region_request r;
        r.name = args[i + 1];
        if (r.name.empty() || r.name.size() > 256) {
          error = "invalid region name";
          return false;
        }
        if (!parse_long(args[i + 2], 0, static_cast<long>(kMaxMonitors) - 1, monitor)) {
          error = "invalid monitor for region " + r.name + ": " + args[i + 2];
          return false;
        }
        r.monitor = static_cast<int>(monitor);
        if (!parse_rect(args[i + 3], r.area, error)) return false;
        if (capture.regions.size() >= kMaxRegions) {
          error = "too many regions";
          return false;
        }
        capture.regions.push_back(r);
        i += 3;
      } else {
        error = "unknown argument: " + args[i];
        return false;
      }
    }
    return true;
  }
  if (args[0] == "snapshot") {
    is_snapshot = true;
    snapshot = snapshot_request();
    if (args.size() < 2 || args[1].empty()) {
      error = "snapshot needs a file name";
      return false;
    }
    snapshot.path = args[1];
    for (std::size_t i = 2; i < args.size(); ++i) {
      if (args[i] == "--monitor" && i + 1 < args.size()) {
        if (!parse_long(args[i + 1], 0, static_cast<long>(kMaxMonitors) - 1, monitor)) {
          error = "invalid monitor: " + args[i + 1];
          return false;
        }
        snapshot.monitor = static_cast<int>(monitor);
        ++i;
      } else if (args[i] == "--area" && i + 1 < args.size()) {
        if (!parse_rect(args[i + 1], snapshot.area, error)) return false;
        snapshot.has_area = true;
        ++i;
      } else {
        error = "unknown argument: " + args[i];
        return false;
      }
    }
    return true;
  }
  error = "unknown helper command: " + args[0];
  return false;
}

std::string render_output(const helper_output &out) {
  std::string text;
  text += line_of({kMagic, num(kVersion)});
  text += line_of({"session", num(static_cast<long long>(out.session))});
  text += line_of({"desktop", out.desktop});
  if (!out.snapshot.empty()) text += line_of({"snapshot", out.snapshot});
  for (const monitor_info &m : out.monitors) {
    text += line_of({"monitor", num(m.index), num(m.rect.left), num(m.rect.top), num(m.rect.width), num(m.rect.height), flag(m.primary)});
  }
  for (const region_result &r : out.regions) {
    if (r.ok)
      text += line_of({"region", r.name, "ok", num(r.width), num(r.height), to_hex(r.sig)});
    else
      text += line_of({"region", r.name, "error", r.error});
  }
  for (const window_info &w : out.windows) {
    text += line_of({"window", w.title, w.process, w.window_class, num(static_cast<long long>(w.pid)), flag(w.foreground), flag(w.dialog), flag(w.hung),
                     flag(w.topmost), flag(w.fullscreen), num(w.monitor)});
  }
  text += line_of({"end"});
  return text;
}

std::string render_failure(const std::string &message) {
  std::string text;
  text += line_of({kMagic, num(kVersion)});
  text += line_of({"failure", message});
  text += line_of({"end"});
  return text;
}

bool parse_output(const std::string &text, helper_output &out, std::string &error) {
  if (text.size() > kMaxOutputBytes) {
    error = "capture helper output is too large";
    return false;
  }
  helper_output res;
  bool header = false, trailer = false;
  std::string::size_type start = 0;
  while (start < text.size()) {
    std::string::size_type nl = text.find('\n', start);
    std::string line = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
    start = nl == std::string::npos ? text.size() : nl + 1;
    if (!line.empty() && line[line.size() - 1] == '\r') line.erase(line.size() - 1);
    if (line.empty()) continue;
    if (trailer) {
      error = "capture helper wrote past the end of its answer";
      return false;
    }

    const std::vector<std::string> raw = split_tabs(line);
    std::vector<std::string> f(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
      if (!unescape(raw[i], f[i])) {
        error = "capture helper output is malformed (bad field)";
        return false;
      }
    }
    const std::string &type = f[0];

    if (!header) {
      if (f.size() != 2 || type != kMagic || f[1] != num(kVersion)) {
        // Whatever ran is not the helper this agent speaks to, or it died
        // before writing anything of its own (the first line is then most
        // likely a Windows error). Say what came back, briefly.
        const std::string shown = line.size() > 200 ? line.substr(0, 200) + "..." : line;
        error = "unexpected capture helper output: " + escape(shown);
        return false;
      }
      header = true;
      continue;
    }

    long a = 0, b = 0, c = 0, d = 0, e = 0;
    if (type == "end" && f.size() == 1) {
      trailer = true;
    } else if (type == "failure" && f.size() == 2) {
      error = f[1].empty() ? "capture helper failed" : f[1];
      return false;
    } else if (type == "session" && f.size() == 2) {
      if (!parse_long(f[1], 0, 0x7fffffffL, a)) {
        error = "capture helper output is malformed (session)";
        return false;
      }
      res.session = static_cast<unsigned long>(a);
    } else if (type == "desktop" && f.size() == 2) {
      res.desktop = f[1];
    } else if (type == "snapshot" && f.size() == 2) {
      res.snapshot = f[1];
    } else if (type == "monitor" && f.size() == 7) {
      monitor_info m;
      bool primary = false;
      if (!parse_long(f[1], 0, static_cast<long>(kMaxMonitors) - 1, a) || !parse_long(f[2], -kMaxCoordinate, kMaxCoordinate, b) ||
          !parse_long(f[3], -kMaxCoordinate, kMaxCoordinate, c) || !parse_long(f[4], 1, kMaxCoordinate, d) || !parse_long(f[5], 1, kMaxCoordinate, e) ||
          !parse_flag(f[6], primary)) {
        error = "capture helper output is malformed (monitor)";
        return false;
      }
      if (res.monitors.size() >= kMaxMonitors) {
        error = "capture helper reported too many monitors";
        return false;
      }
      m.index = static_cast<int>(a);
      m.rect.left = b;
      m.rect.top = c;
      m.rect.width = d;
      m.rect.height = e;
      m.primary = primary;
      res.monitors.push_back(m);
    } else if (type == "region" && (f.size() == 4 || f.size() == 6)) {
      region_result r;
      r.name = f[1];
      if (f[2] == "ok" && f.size() == 6) {
        r.ok = true;
        if (!parse_long(f[3], 1, kMaxCoordinate, a) || !parse_long(f[4], 1, kMaxCoordinate, b) || !from_hex(f[5], r.sig)) {
          error = "capture helper output is malformed (region " + r.name + ")";
          return false;
        }
        r.width = a;
        r.height = b;
      } else if (f[2] == "error" && f.size() == 4) {
        r.ok = false;
        r.error = f[3].empty() ? "capture failed" : f[3];
      } else {
        error = "capture helper output is malformed (region " + r.name + ")";
        return false;
      }
      if (res.regions.size() >= kMaxRegions) {
        error = "capture helper reported too many regions";
        return false;
      }
      res.regions.push_back(r);
    } else if (type == "window" && f.size() == 11) {
      window_info w;
      w.title = f[1];
      w.process = f[2];
      w.window_class = f[3];
      if (!parse_long(f[4], 0, 0x7fffffffL, a) || !parse_flag(f[5], w.foreground) || !parse_flag(f[6], w.dialog) || !parse_flag(f[7], w.hung) ||
          !parse_flag(f[8], w.topmost) || !parse_flag(f[9], w.fullscreen) || !parse_long(f[10], -1, static_cast<long>(kMaxMonitors) - 1, b)) {
        error = "capture helper output is malformed (window)";
        return false;
      }
      w.pid = static_cast<unsigned long>(a);
      w.monitor = static_cast<int>(b);
      if (res.windows.size() >= kMaxWindows) {
        error = "capture helper reported too many windows";
        return false;
      }
      res.windows.push_back(w);
    } else {
      error = "capture helper output is malformed (unexpected '" + escape(type.substr(0, 40)) + "' record)";
      return false;
    }
  }
  if (!header) {
    error = "the capture helper wrote nothing";
    return false;
  }
  if (!trailer) {
    error = "capture helper output is truncated";
    return false;
  }
  out = res;
  return true;
}

}  // namespace protocol
}  // namespace check_screen
