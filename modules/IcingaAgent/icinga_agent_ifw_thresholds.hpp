// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// The thresholds of the Icinga for Windows plugins (Invoke-IcingaCheck*), as
// Convert-IcingaPluginThresholds and Compare-IcingaPluginValueToThreshold in
// the Icinga PowerShell Framework read them, in the terms of a filter check.
//
// They are ranges in the monitoring plugins format, which is also what the
// -w / -c of a filter check take, so the shape carries over as it is:
//
//   20       alert above 20 (and below 0)
//   20:      alert below 20
//   ~:20     alert above 20
//   10:20    alert outside 10..20
//   @10:20   alert inside 10..20, both ends included
//
// What does not carry over is the unit. The framework converts every value to
// the base of its unit before it compares - bytes, with KB / MB / GB as powers
// of 1000 and KiB / MiB / GiB as powers of 1024, or seconds - and a filter
// reads "5g" as 5 * 1024^3 and a bare number on a size keyword as something
// else again. So the values are converted here, to what the keyword takes.
//
// Kept free of everything but the standard library.

#include <string>

#include "icinga_agent_thresholds.hpp"

namespace icinga_agent {

// What the plugin measures with the value the threshold is compared with.
enum class ifw_measure {
  count,     // a plain number: processes, updates, cores
  percent,   // a percentage held as a number (CPU load): "80" and "80%" alike
  size,      // bytes, or a percentage of the total when written with %
  duration,  // seconds
};

// The threshold as a -w / -c range for a keyword that takes `measure`, with
// every value converted: sizes to bytes with the "b" suffix a filter needs to
// read a number as bytes, durations to seconds. A bare number is written
// "~:N", so the range says which side alerts whatever the check's own short
// form leans to. Throws threshold_error for a threshold the framework would
// refuse, and for the forms that have no counterpart (a date, a text to
// match, a network rate).
std::string ifw_range(const std::string &threshold, ifw_measure measure);

// The same threshold as a filter expression on `keyword`, for a check whose
// short form bounds another keyword.
std::string ifw_expression(const std::string &threshold, ifw_measure measure, const std::string &keyword);

}  // namespace icinga_agent
