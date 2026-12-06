// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <cctype>
#include <string>

namespace tasksched_filter {

// Seconds in an XML Schema duration as Task Scheduler stores them
// (ITaskSettings::ExecutionTimeLimit: "PT72H", "P3D", "PT2H30M", "PT0S").
// Years and months have no fixed length; they count as 365 and 30 days, which
// is what the Task Scheduler UI means by them. Returns -1 for anything that is
// not a duration, so a malformed limit never reads as "no limit" (0).
inline long long parse_task_duration(const std::string &text) {
  std::size_t i = 0;
  if (i >= text.size() || text[i] != 'P') return -1;
  ++i;
  bool time_part = false, any = false, any_time = false;
  long long total = 0;
  while (i < text.size()) {
    if (text[i] == 'T') {
      if (time_part) return -1;
      time_part = true;
      ++i;
      continue;
    }
    if (!std::isdigit(static_cast<unsigned char>(text[i]))) return -1;
    long long value = 0;
    while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) {
      value = value * 10 + (text[i] - '0');
      if (value > 100000000000LL) return -1;
      ++i;
    }
    // Fractional seconds ("PT1.5S") are legal; the fraction is dropped.
    if (i < text.size() && text[i] == '.' && time_part) {
      ++i;
      while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) ++i;
      if (i >= text.size() || text[i] != 'S') return -1;
    }
    if (i >= text.size()) return -1;
    const char unit = text[i++];
    long long factor = 0;
    if (!time_part) {
      if (unit == 'Y')
        factor = 365LL * 86400;
      else if (unit == 'M')
        factor = 30LL * 86400;
      else if (unit == 'W')
        factor = 7LL * 86400;
      else if (unit == 'D')
        factor = 86400;
    } else {
      if (unit == 'H')
        factor = 3600;
      else if (unit == 'M')
        factor = 60;
      else if (unit == 'S')
        factor = 1;
    }
    if (factor == 0) return -1;
    total += value * factor;
    any = true;
    if (time_part) any_time = true;
  }
  // A T must be followed by at least one time component ("P1DT" is not valid).
  if (time_part && !any_time) return -1;
  return any ? total : -1;
}

}  // namespace tasksched_filter
