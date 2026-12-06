// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "systemd_timers.hpp"

#include <cctype>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <systemd/show_parser.hpp>

namespace systemd_timers {

namespace {

std::string get(const systemd::property_block &block, const char *key) {
  const auto it = block.find(key);
  return it == block.end() ? std::string() : it->second;
}

bool ends_with(const std::string &text, const std::string &suffix) {
  return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Days since 1970-01-01 of a proleptic Gregorian date (Howard Hinnant's
// days_from_civil): timegm() is not on every platform this is tested on.
long long days_from_civil(long long y, unsigned m, unsigned d) {
  y -= m <= 2;
  const long long era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<long long>(doe) - 719468;
}

bool read_number(const std::string &text, std::size_t &pos, std::size_t digits, int &out) {
  if (pos + digits > text.size()) return false;
  out = 0;
  for (std::size_t i = 0; i < digits; ++i) {
    const char c = text[pos + i];
    if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    out = out * 10 + (c - '0');
  }
  pos += digits;
  return true;
}

bool expect_char(const std::string &text, std::size_t &pos, char c) {
  if (pos >= text.size() || text[pos] != c) return false;
  ++pos;
  return true;
}

long long timestamp_or_throw(const systemd::property_block &block, const char *key, const std::string &unit) {
  const std::string value = get(block, key);
  const long long t = parse_timestamp(value);
  if (t < 0) throw std::runtime_error("Unreadable " + std::string(key) + " of " + unit + ": " + value);
  return t;
}

bool is_unit_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == '@' || c == ':' || c == '\\'; }

}  // namespace

std::string timer_properties() {
  return "Id,Description,LoadState,ActiveState,UnitFileState,Transient,Unit,LastTriggerUSec,NextElapseUSecRealtime,NextElapseUSecMonotonic";
}

std::string service_properties() {
  return "Id,LoadState,ActiveState,Result,ExecStart,WorkingDirectory,ExecMainCode,ExecMainStatus,ExecMainStartTimestamp,ExecMainExitTimestamp";
}

std::vector<std::string> parse_unit_names(const std::string &output) {
  std::vector<std::string> names;
  std::istringstream lines(output);
  std::string line;
  while (std::getline(lines, line)) {
    std::istringstream row(line);
    std::string name;
    if (!(row >> name)) continue;
    bool valid = ends_with(name, ".timer") && name.size() > 6;
    for (const char c : name) valid = valid && is_unit_char(c);
    if (!valid) throw std::runtime_error("Invalid systemctl timer row: " + line);
    if (name.find("@.") != std::string::npos) continue;
    names.push_back(name);
  }
  return names;
}

long long parse_timestamp(const std::string &text) {
  if (text.empty() || text == "n/a") return 0;
  std::size_t pos = 0;
  // An optional weekday ("Sun "): systemd always prints one, but nothing below
  // depends on it.
  if (pos < text.size() && std::isalpha(static_cast<unsigned char>(text[pos]))) {
    while (pos < text.size() && std::isalpha(static_cast<unsigned char>(text[pos]))) ++pos;
    if (!expect_char(text, pos, ' ')) return -1;
  }
  int year, month, day, hour, minute, second;
  if (!read_number(text, pos, 4, year) || !expect_char(text, pos, '-') || !read_number(text, pos, 2, month) || !expect_char(text, pos, '-') ||
      !read_number(text, pos, 2, day) || !expect_char(text, pos, ' ') || !read_number(text, pos, 2, hour) || !expect_char(text, pos, ':') ||
      !read_number(text, pos, 2, minute) || !expect_char(text, pos, ':') || !read_number(text, pos, 2, second))
    return -1;
  // The zone must be the one systemctl was asked for: a local zone name here
  // would mean TZ did not reach it, and the value would be hours off.
  if (text.compare(pos, std::string::npos, " UTC") != 0) return -1;
  if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) return -1;
  return days_from_civil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) * 86400 + hour * 3600LL + minute * 60LL + second;
}

long long parse_timespan_us(const std::string &text) {
  if (text == "infinity") return -1;
  if (text.empty()) return -2;
  static const std::map<std::string, long long> units = {
      {"y", 31557600000000LL}, {"month", 2629800000000LL}, {"w", 604800000000LL}, {"d", 86400000000LL}, {"h", 3600000000LL},
      {"min", 60000000LL},     {"s", 1000000LL},           {"ms", 1000LL},        {"us", 1LL},          {"", 1LL},
  };
  long long total = 0;
  std::istringstream parts(text);
  std::string part;
  while (parts >> part) {
    std::size_t pos = 0;
    long long whole = 0;
    while (pos < part.size() && std::isdigit(static_cast<unsigned char>(part[pos]))) whole = whole * 10 + (part[pos++] - '0');
    if (pos == 0) return -2;
    double fraction = 0, scale = 0.1;
    if (pos < part.size() && part[pos] == '.') {
      ++pos;
      if (pos >= part.size() || !std::isdigit(static_cast<unsigned char>(part[pos]))) return -2;
      while (pos < part.size() && std::isdigit(static_cast<unsigned char>(part[pos]))) {
        fraction += (part[pos++] - '0') * scale;
        scale /= 10;
      }
    }
    const auto unit = units.find(part.substr(pos));
    if (unit == units.end()) return -2;
    total += whole * unit->second + static_cast<long long>(fraction * static_cast<double>(unit->second));
  }
  return total;
}

void parse_exec_start(const std::string &value, std::string &application, std::string &parameters) {
  application.clear();
  parameters.clear();
  const std::size_t path_at = value.find("path=");
  if (path_at == std::string::npos) return;
  const std::size_t path_end = value.find(" ;", path_at);
  application = value.substr(path_at + 5, path_end == std::string::npos ? std::string::npos : path_end - path_at - 5);
  const std::size_t argv_at = value.find("argv[]=", path_at);
  if (argv_at == std::string::npos) return;
  // An argument may contain " ; " itself ("sh -c 'a ; b'"): the list ends at
  // the field systemd always prints after it.
  std::size_t argv_end = value.find(" ; ignore_errors=", argv_at);
  if (argv_end == std::string::npos) argv_end = value.find(" ;", argv_at);
  const std::string argv = value.substr(argv_at + 7, argv_end == std::string::npos ? std::string::npos : argv_end - argv_at - 7);
  const std::size_t first_space = argv.find(' ');
  if (first_space != std::string::npos) parameters = argv.substr(first_space + 1);
}

std::vector<timer> parse_timers(const std::string &output, const long long now, const long long monotonic_now) {
  std::vector<timer> timers;
  std::set<std::string> seen;
  for (const auto &block : systemd::parse_show(output)) {
    timer t;
    t.unit = get(block, "Id");
    t.load_state = get(block, "LoadState");
    if (t.unit.empty()) throw std::runtime_error("systemctl show returned a timer without an Id");
    if (t.load_state == "not-found") continue;
    // A timer with an Alias= is listed under each of its names, and show
    // answers every one of them with the same unit (and Id).
    if (!seen.insert(t.unit).second) continue;
    t.description = get(block, "Description");
    t.active_state = get(block, "ActiveState");
    t.unit_file_state = get(block, "UnitFileState");
    t.transient = get(block, "Transient") == "yes";
    t.service = get(block, "Unit");
    t.last_trigger = timestamp_or_throw(block, "LastTriggerUSec", t.unit);
    t.next_elapse = timestamp_or_throw(block, "NextElapseUSecRealtime", t.unit);
    // A monotonic trigger (OnBootSec=, OnUnitActiveSec=, ...) elapses on
    // CLOCK_MONOTONIC: move it onto the wall clock, and keep whichever of the
    // two fires first.
    const std::string monotonic_text = get(block, "NextElapseUSecMonotonic");
    const long long monotonic = parse_timespan_us(monotonic_text.empty() ? "infinity" : monotonic_text);
    if (monotonic == -2) throw std::runtime_error("Unreadable NextElapseUSecMonotonic of " + t.unit + ": " + monotonic_text);
    if (monotonic > 0) {
      const long long at = now + (monotonic / 1000000 - monotonic_now);
      if (t.next_elapse == 0 || at < t.next_elapse) t.next_elapse = at;
    }
    // An inactive timer has stopped: a stale NextElapse would promise a run.
    if (t.active_state != "active") t.next_elapse = 0;
    timers.push_back(t);
  }
  return timers;
}

void attach_services(std::vector<timer> &timers, const std::string &output) {
  std::map<std::string, systemd::property_block> services;
  for (const auto &block : systemd::parse_show(output)) services[get(block, "Id")] = block;
  for (auto &t : timers) {
    const auto it = services.find(t.service);
    if (t.service.empty() || it == services.end()) continue;
    const auto &block = it->second;
    if (get(block, "LoadState") == "not-found") continue;
    t.service_loaded = true;
    t.service_active_state = get(block, "ActiveState");
    t.service_result = get(block, "Result");
    t.working_directory = get(block, "WorkingDirectory");
    parse_exec_start(get(block, "ExecStart"), t.application, t.parameters);
    const std::string code = get(block, "ExecMainCode"), status = get(block, "ExecMainStatus");
    try {
      t.exec_main_code = code.empty() ? 0 : std::stoi(code);
      t.exec_main_status = status.empty() ? 0 : std::stoll(status);
    } catch (const std::exception &) {
      throw std::runtime_error("Unreadable exit status of " + t.service + ": " + code + "/" + status);
    }
    t.exec_main_start = timestamp_or_throw(block, "ExecMainStartTimestamp", t.service);
    t.exec_main_exit = timestamp_or_throw(block, "ExecMainExitTimestamp", t.service);
  }
}

std::string title_of(const timer &t) { return ends_with(t.unit, ".timer") ? t.unit.substr(0, t.unit.size() - 6) : t.unit; }

bool is_enabled(const timer &t) {
  const std::string &s = t.unit_file_state;
  return s == "enabled" || s == "enabled-runtime" || s == "static" || s == "transient" || s == "generated" || s == "alias";
}

long long status_of(const timer &t) {
  const std::string &service = t.service_active_state;
  if (service == "activating" || service == "active" || service == "deactivating" || service == "reloading" || service == "refreshing") return 4;
  if (t.active_state != "active") return 1;
  if (service == "failed") return 5;
  return 3;
}

std::string status_name(const long long status) {
  switch (status) {
    case 1:
      return "disabled";
    case 3:
      return "ready";
    case 4:
      return "running";
    case 5:
      return "failed";
    default:
      return std::to_string(status);
  }
}

bool status_value(const std::string &name, long long &value) {
  for (const long long s : {1LL, 3LL, 4LL, 5LL}) {
    if (status_name(s) == name) {
      value = s;
      return true;
    }
  }
  return false;
}

long long exit_code_of(const timer &t) {
  // CLD_KILLED and CLD_DUMPED: the status is the signal.
  if (t.exec_main_code == 2 || t.exec_main_code == 3) return -t.exec_main_status;
  return t.exec_main_status;
}

long long duration_of(const timer &t, const long long now) {
  if (t.exec_main_start == 0) return -1;
  if (t.exec_main_exit < t.exec_main_start) return now - t.exec_main_start;
  return t.exec_main_exit - t.exec_main_start;
}

}  // namespace systemd_timers
