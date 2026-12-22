// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// Text <-> number and case conversions that never consult a locale.
//
// The agent calls setlocale(LC_ALL, "") at startup (service/cli_parser.cpp),
// so every C-level conversion follows the host: on a Swedish or German host
// std::strtod / std::stod / std::atof read "1.5" as 1 and snprintf("%f")
// writes "1,5". std::tolower / boost::to_lower follow it as well, and applied
// byte by byte can mangle UTF-8. That is right for nothing the agent reads or
// writes on the wire: thresholds, perfdata, JSON, /proc fields, check output
// another check parses back, option values that are compared.
//
// Everything here is the C ("classic") rendering, whatever the host is. Reach
// for these instead of a hand-rolled istringstream + imbue(classic()), and
// never for text meant for a human in their own locale - that is
// str::number_format's job (str/number_format.hpp).
//
// The parse_* functions all take the whole string: no surrounding space, no
// trailing junk ("3.75 kg", "3,75"), and they never throw. On failure `out` is
// left as it was. Trim first when the input may carry space.

#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <str/saturate.hpp>
#include <string>

namespace str {
namespace no_locale {

// The largest number of decimals that is ever meaningful: a double carries at
// most ~17 significant digits, so anything past this is noise. It also bounds
// the width of a rendered number - std::setprecision(N) makes the stream build
// an N-digit fraction, so an unbounded N (a config typo, or a hostile REST
// argument) would try to allocate a huge string and crash the check. Callers
// that take a decimals value from outside reject anything larger; fixed()
// clamps to it as a last-resort backstop so no path can trigger that.
constexpr int max_decimals = 15;

//
// Parsing
//

// A non-negative decimal integer made of digits only: no sign, no space, no
// separators. False for an empty string, any other character, or a value that
// does not fit. For text that comes from outside, such as a query parameter or
// a /proc field.
inline bool parse_unsigned(const std::string &text, unsigned long long &out) {
  if (text.empty()) return false;
  const unsigned long long limit = (std::numeric_limits<unsigned long long>::max)();
  unsigned long long value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    const unsigned long long digit = static_cast<unsigned long long>(c - '0');
    if (value > (limit - digit) / 10) return false;
    value = value * 10 + digit;
  }
  out = value;
  return true;
}

// A decimal integer with an optional leading '+' or '-'. False for anything
// parse_unsigned refuses after the sign, and for a value outside long long.
inline bool parse_integer(const std::string &text, long long &out) {
  if (text.empty()) return false;
  const bool negative = text[0] == '-';
  const bool sign = negative || text[0] == '+';
  unsigned long long magnitude = 0;
  if (!parse_unsigned(sign ? text.substr(1) : text, magnitude)) return false;
  const unsigned long long max_positive = static_cast<unsigned long long>((std::numeric_limits<long long>::max)());
  if (negative) {
    if (magnitude > max_positive + 1) return false;
    // -(max+1) is representable but its magnitude is not; go through max.
    out = magnitude == max_positive + 1 ? (std::numeric_limits<long long>::min)() : -static_cast<long long>(magnitude);
  } else {
    if (magnitude > max_positive) return false;
    out = static_cast<long long>(magnitude);
  }
  return true;
}

// A finite decimal number with a '.' radix: "1", "-2.5", ".5", "1e3". False
// for an empty string, a decimal comma, leading or trailing space or junk,
// "inf"/"nan", and a value out of the range of a double.
inline bool parse_double(const std::string &text, double &out) {
  if (text.empty()) return false;
  // operator>> skips leading space; the whole-string contract does not.
  const char first = text[0];
  if (first == ' ' || first == '\t' || first == '\n' || first == '\r' || first == '\v' || first == '\f') return false;
  std::istringstream in(text);
  in.imbue(std::locale::classic());
  double value = 0;
  in >> value;
  if (in.fail() || in.peek() != std::char_traits<char>::eof() || !std::isfinite(value)) return false;
  out = value;
  return true;
}

//
// Rendering
//

// `value` with exactly `decimals` decimals ("25.19"). A negative `decimals`
// means "up to three, trailing zeros stripped" ("1", "70.874") - the
// rendering every byte value has used since forever.
inline std::string fixed(const double value, const int decimals) {
  // Clamp as a backstop: the option and function-argument parsers already
  // reject anything above max_decimals, but a settings key or an internal
  // caller must never be able to hand setprecision an unbounded width.
  const int precision = decimals < 0 ? 3 : (decimals > max_decimals ? max_decimals : decimals);
  std::ostringstream ss;
  ss.imbue(std::locale::classic());
  ss << std::fixed << std::setprecision(precision) << value;
  std::string ret = ss.str();
  if (decimals >= 0) return ret;
  const std::string::size_type pos = ret.find_last_not_of('0');
  if (pos == std::string::npos) return ret;
  if (ret[pos] != '.') return ret.substr(0, pos + 1);
  // Everything after the radix point was a zero: drop the point as well, and
  // keep a leading "0" for a string that is nothing but the fraction.
  return pos == 0 ? std::string("0") : ret.substr(0, pos);
}

// The shortest decimal string that reads back as the very same double, never
// in scientific notation for an integral value.
//
// This exists because `str::xtos(double)` is a bare `stringstream <<`, which
// means six significant digits: a 16 GB memory reading leaves as
// "1.6554e+10" and a byte counter is rounded to the nearest 100 KB. That is
// fine for a human-readable message and wrong for a machine-read exposition
// such as OpenMetrics, where the scraped sample must equal the number the
// JSON endpoint reports for the same metric.
//
// Integral values that fit an int64 are rendered as integers ("12592123904"),
// matching what the JSON endpoints already do (see `gauge_to_json`).
// Otherwise the shortest round-tripping representation wins: precisions are
// tried in turn and the first one that parses back bit-identical is kept, so
// 0.1 stays "0.1" rather than becoming "0.10000000000000001".
//
// Non-finite values are the caller's problem - each exposition format spells
// them differently (OpenMetrics wants "NaN", "+Inf", "-Inf") - and are only
// handled here so that no input can produce an empty string.
inline std::string shortest(const double value) {
  std::ostringstream ss;
  ss.imbue(std::locale::classic());
  if (!std::isfinite(value)) {
    ss << value;
    return ss.str();
  }
  // Range first, then integrality: casting an out-of-range double to long long
  // is undefined behaviour, so `fits_int64` has to gate the cast rather than
  // sit beside it.
  if (fits_int64(value) && std::trunc(value) == value) {
    ss << static_cast<long long>(value);
    return ss.str();
  }
  // A double needs at most 17 significant decimal digits to round trip and
  // almost always fewer, so start at 15 rather than at 1: the default float
  // format drops trailing zeros, so 0.1 comes out "0.1" at any precision that
  // round trips, and the loop costs at most three iterations instead of
  // seventeen. Both streams are built once and reused - this runs per gauge on
  // the metrics thread, once per `metrics interval`.
  //
  // std::to_chars(double) answers this in one call, but its floating-point
  // overload needs a newer standard library than the oldest toolchain this
  // project still builds with (the XP target); swap to it once that goes.
  std::istringstream back;
  back.imbue(std::locale::classic());
  for (int precision = 15; precision <= 17; ++precision) {
    ss.str(std::string());
    ss.clear();
    ss << std::setprecision(precision) << value;
    const std::string candidate = ss.str();
    back.clear();
    back.str(candidate);
    double parsed = 0;
    back >> parsed;
    if (!back.fail() && parsed == value) return candidate;
  }
  return ss.str();
}

//
// Case
//

// A-Z only; every other byte, UTF-8 included, is left as it is. For text that
// is compared rather than shown: option values, host names, unit names,
// metric keys.
inline std::string lower(std::string text) {
  for (char &c : text) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return text;
}

inline std::string upper(std::string text) {
  for (char &c : text) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  }
  return text;
}

// Python's str.capitalize() for ASCII: the first letter upper-cased, the rest
// lower-cased ("LINUX" -> "Linux", "memory usage" -> "Memory usage").
inline std::string capitalize(const std::string &text) {
  std::string out = lower(text);
  if (!out.empty() && out[0] >= 'a' && out[0] <= 'z') out[0] = static_cast<char>(out[0] - 'a' + 'A');
  return out;
}

}  // namespace no_locale
}  // namespace str
