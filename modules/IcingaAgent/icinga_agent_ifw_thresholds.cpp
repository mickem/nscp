// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "icinga_agent_ifw_thresholds.hpp"

#include <parsers/filter/threshold_shorthand.hpp>

#include <cmath>
#include <cstdlib>
#include <sstream>
#include <vector>

namespace icinga_agent {

namespace {

threshold_error refused(const std::string &whole, const std::string &why) {
  return threshold_error("'" + whole + "' " + why);
}

// A number printed the way a filter reads one: no exponent, no trailing
// zeros, and nothing after the point when there is nothing to say.
std::string plain(const long double value) {
  std::ostringstream ss;
  ss.setf(std::ios::fixed);
  ss.precision(6);
  ss << value;
  std::string s = ss.str();
  s.erase(s.find_last_not_of('0') + 1);
  if (!s.empty() && s.back() == '.') s.pop_back();
  if (s == "-0") s = "0";
  return s;
}

// The factor of a size unit, 0 when it is not one. KB is 1000 and KiB 1024,
// as ConvertTo-ByteSI and ConvertTo-ByteIEC have it; PT is the framework's
// own spelling of the petabyte.
long double size_factor(const std::string &unit) {
  static const char *const si[] = {"KB", "MB", "GB", "TB", "PB"};
  static const char *const iec[] = {"KiB", "MiB", "GiB", "TiB", "PiB"};
  if (unit == "B") return 1;
  if (unit == "PT") return std::pow(1000.0L, 5);
  for (int i = 0; i < 5; ++i) {
    if (unit == si[i]) return std::pow(1000.0L, i + 1);
    if (unit == iec[i]) return std::pow(1024.0L, i + 1);
  }
  return 0;
}

// The seconds in a time unit, 0 when it is not one. Case matters: m is a
// minute and M a month of 30 days (ConvertTo-Seconds).
long double duration_factor(const std::string &unit) {
  if (unit == "ms") return 0.001L;
  if (unit == "s") return 1;
  if (unit == "m") return 60;
  if (unit == "h") return 3600;
  if (unit == "d") return 86400;
  if (unit == "w") return 604800;
  if (unit == "M") return 2592000;
  if (unit == "y") return 31536000;
  return 0;
}

// One end of a range, converted. `whole` is the threshold it came from.
std::string convert(std::string text, const ifw_measure measure, const std::string &whole) {
  // The framework reads a decimal comma as a point.
  for (char &c : text) {
    if (c == ',') c = '.';
  }
  std::size_t digits_end = 0;
  if (digits_end < text.size() && text[digits_end] == '-') ++digits_end;
  const std::size_t first_digit = digits_end;
  while (digits_end < text.size() && ((text[digits_end] >= '0' && text[digits_end] <= '9') || text[digits_end] == '.')) ++digits_end;
  const std::string number = text.substr(0, digits_end);
  std::string unit = text.substr(digits_end);
  while (!unit.empty() && unit.front() == ' ') unit.erase(0, 1);
  char *end = nullptr;
  const long double value = std::strtold(number.c_str(), &end);
  if (digits_end == first_digit || end == nullptr || *end != '\0') {
    throw refused(whole, "is not a numeric threshold: a text to match or a date has no counterpart here");
  }

  switch (measure) {
    case ifw_measure::size: {
      if (unit == "%") return plain(value) + "%";
      const long double factor = unit.empty() ? 1 : size_factor(unit);
      if (factor == 0) throw refused(whole, "has the unit '" + unit + "', which is not a size (B, KB, MB, GB, TB, KiB, MiB, GiB, TiB) or %");
      // Whole bytes, with the suffix that makes a filter read them as bytes.
      return plain(std::round(value * factor)) + "b";
    }
    case ifw_measure::duration: {
      const long double factor = unit.empty() ? 1 : duration_factor(unit);
      if (factor == 0) throw refused(whole, "has the unit '" + unit + "', which is not a time (ms, s, m, h, d, w, M, y)");
      return plain(value * factor);
    }
    case ifw_measure::percent:
      if (!unit.empty() && unit != "%") throw refused(whole, "has the unit '" + unit + "' where a percentage is expected");
      return plain(value);
    case ifw_measure::count:
    default:
      if (!unit.empty()) throw refused(whole, "has the unit '" + unit + "' where a plain number is expected");
      return plain(value);
  }
}

}  // namespace

std::string ifw_range(const std::string &threshold, const ifw_measure measure) {
  std::string s;
  for (const char c : threshold) {
    if (c != ' ' || !s.empty()) s += c;
  }
  while (!s.empty() && s.back() == ' ') s.pop_back();
  // Values are sometimes quoted for PowerShell on the way in.
  if (s.size() >= 2 && s.front() == '\'' && s.back() == '\'') s = s.substr(1, s.size() - 2);
  if (s.empty()) throw threshold_error("An empty threshold");
  // A date is written with its colons escaped (2024/08/19 12`:42`:00).
  if (s.find('`') != std::string::npos) throw refused(threshold, "is a date, which has no counterpart here");

  bool inside = false;
  if (s.front() == '@') {
    inside = true;
    s = s.substr(1);
  }
  const std::size_t colon = s.find(':');
  if (colon == std::string::npos) {
    if (s.empty() || s == "~") throw refused(threshold, "is not a threshold");
    const std::string end = convert(s, measure, threshold);
    // "20" alerts above 20; "@20" inside 0..20.
    return inside ? "@" + end : "~:" + end;
  }
  if (s.find(':', colon + 1) != std::string::npos) throw refused(threshold, "has more than one ':'");
  const std::string start_text = s.substr(0, colon);
  const std::string end_text = s.substr(colon + 1);
  if (start_text.empty() && end_text.empty()) throw refused(threshold, "is not a threshold");
  const bool open_start = start_text == "~" || start_text.empty();
  if (open_start && end_text.empty()) throw refused(threshold, "bounds nothing");
  std::string out = inside ? "@" : "";
  // ":20" is read as "~:20" by the framework's split (an empty start).
  out += open_start ? "~" : convert(start_text, measure, threshold);
  out += ":";
  if (!end_text.empty()) out += convert(end_text, measure, threshold);
  return out;
}

std::string ifw_expression(const std::string &threshold, const ifw_measure measure, const std::string &keyword) {
  namespace sh = modern_filter::shorthand;
  const std::string range = ifw_range(threshold, measure);
  // A size keyword takes a percentage or a number with its "b"; the others a
  // plain number. Either way the value is handed on as it is written here.
  const sh::spec_list specs{sh::spec(keyword, sh::above, measure == ifw_measure::size ? sh::unit_percent : sh::unit_plain)};
  std::vector<std::string> expressions;
  std::string error;
  if (!sh::expand(specs, {}, sh::warning, range, expressions, error) || expressions.size() != 1) {
    throw refused(threshold, "cannot be written as a filter expression" + (error.empty() ? std::string() : ": " + error));
  }
  return expressions.front();
}

}  // namespace icinga_agent
