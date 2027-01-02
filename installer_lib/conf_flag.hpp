// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <algorithm>
#include <cctype>
#include <string>

// The on/off value of a CONF_* installer property (CONF_NRPE, CONF_CHECKS, ...),
// as a decision free of MSI so it can be unit tested (see conf_flag_test.cpp).
//
// The properties are read in more than one place and the places did not agree
// on what "on" is. The module writer took `1` or `enabled`; the block that
// writes the six check modules, and the test that decides whether the NRPE
// transport-security preset is applied, compared with `1` alone. So
// CONF_CHECKS=enabled switched the check modules *off*, and CONF_NRPE=enabled
// enabled the NRPE server without the preset. Normalising the command-line
// value once, where ImportConfig copies it into KEY_<prop>, leaves every
// reader looking at the same two values the dialog's check boxes produce.
namespace installer {
namespace conf_flag {

// "1" for a value that means on, "0" for one that means off, and the value
// itself (trimmed) for anything else - which every reader treats as off, as it
// always has, and which then shows up in the log as what the operator typed.
inline std::string normalise(const std::string &value) {
  const std::string::size_type first = value.find_first_not_of(" \t");
  if (first == std::string::npos) return "";
  const std::string trimmed = value.substr(first, value.find_last_not_of(" \t") - first + 1);
  std::string lower = trimmed;
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (lower == "1" || lower == "enabled" || lower == "true" || lower == "yes" || lower == "on") return "1";
  if (lower == "0" || lower == "disabled" || lower == "false" || lower == "no" || lower == "off") return "0";
  return trimmed;
}

}  // namespace conf_flag
}  // namespace installer
