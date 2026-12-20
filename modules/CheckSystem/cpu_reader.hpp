// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

// Which reader check_cpu takes its load from on Windows, and how the PDH
// reader's instances turn into the rows check_cpu reports.
namespace cpu_reader {

struct choice {
  bool use_pdh;
  // Why PDH was chosen when the setting did not ask for it; empty otherwise.
  std::string reason;
  // Set when the host needs PDH but the configuration rules it out, so the
  // native reader stays and only sees one group.
  std::string warning;
};

// The native reader (NtQuerySystemInformation with SYSTEM_BASIC_INFORMATION)
// only sees the processor group the agent runs in, which is at most 64
// logical CPUs. On a host with more than one group the PDH counters are the
// only source that covers every CPU, so they are used even though the setting
// is off (#780) - unless `disable` turns off the PDH collector (the counters
// would never be read) or CPU sampling itself (check_cpu must keep refusing).
inline choice choose(const unsigned long processor_groups, const bool use_pdh_setting, const bool pdh_disabled, const bool cpu_disabled) {
  if (use_pdh_setting) return {true, "", ""};
  if (processor_groups <= 1 || cpu_disabled) return {false, "", ""};
  const std::string groups = std::to_string(processor_groups);
  if (pdh_disabled) {
    return {false, "",
            "this host has " + groups +
                " processor groups and the native CPU reader only sees one of them, but 'disable' turns off pdh, so check_cpu reports only that group"};
  }
  return {true, "this host has " + groups + " processor groups and the native CPU reader only sees one of them, so CPU load is read from PDH counters",
          ""};
}

namespace detail {
// A CPU or group number as PDH writes it. Anything else, including a number
// too long to be one, is not a number here, so parsing can never throw.
inline bool parse_number(const std::string &s, unsigned long &out) {
  if (s.empty() || s.size() > 6 || s.find_first_not_of("0123456789") != std::string::npos) return false;
  out = std::stoul(s);
  return true;
}
}  // namespace detail

// A row check_cpu reports: its name, and the CPU's number (0 for the total,
// as this reader has always given it).
struct row {
  std::string name;
  int core;
};

// Maps the instance tags of the expanded "\Processor Information(*)"
// counters (<group>,<cpu>, <group>,_Total and _Total) to the row check_cpu
// reports them as: "total", or "core <n>" where n is the CPU's number counted
// across every group. A per-group total, and a tag that is neither, map to
// nothing.
//
// The name is the one the native reader gives the same CPU ("core 0",
// "core 1", ...), so a `core = '...'` filter, a perfdata label or a
// system.cpu.<core>.* metric key does not depend on which reader answered.
//
// Pass the tags of every counter that will be shown on the same rows (kernel
// and total time), so a CPU gets the same row from both even if one counter
// is missing an instance.
//
// PDH numbers the CPUs of each group from 0, so taking the number after the
// comma, as this used to, folded group 1's CPUs onto group 0's. On a host
// with one group the numbers are the same as before.
inline std::map<std::string, row> rows(const std::set<std::string> &tags) {
  std::map<std::string, row> ret;
  // group -> (tag, cpu within the group)
  std::map<unsigned long, std::vector<std::pair<std::string, unsigned long>>> cpus;
  for (const std::string &tag : tags) {
    const auto comma = tag.find(',');
    if (comma == std::string::npos) {
      if (tag == "_Total") ret[tag] = row{"total", 0};
      continue;
    }
    unsigned long group = 0, cpu = 0;
    if (!detail::parse_number(tag.substr(0, comma), group) || !detail::parse_number(tag.substr(comma + 1), cpu)) continue;
    cpus[group].emplace_back(tag, cpu);
  }
  unsigned long offset = 0;
  for (const auto &group : cpus) {
    unsigned long size = 0;
    for (const auto &entry : group.second) {
      const unsigned long number = offset + entry.second;
      ret[entry.first] = row{"core " + std::to_string(number), static_cast<int>(number)};
      if (entry.second + 1 > size) size = entry.second + 1;
    }
    offset += size;
  }
  return ret;
}

}  // namespace cpu_reader
