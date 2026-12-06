// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// `systemctl show` output: one block of Key=Value lines per unit, separated by
// a blank line. Platform-neutral so its callers' parsers are unit-tested on
// every platform; the readers that run systemctl live in *_linux.cpp files.

#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace systemd {

using property_block = std::map<std::string, std::string>;

inline std::vector<property_block> parse_show(const std::string &output) {
  std::vector<property_block> blocks;
  property_block current;
  std::istringstream lines(output);
  std::string line;
  while (std::getline(lines, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) {
      if (!current.empty()) blocks.push_back(current);
      current.clear();
      continue;
    }
    const std::size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    current[line.substr(0, eq)] = line.substr(eq + 1);
  }
  if (!current.empty()) blocks.push_back(current);
  return blocks;
}

}  // namespace systemd
