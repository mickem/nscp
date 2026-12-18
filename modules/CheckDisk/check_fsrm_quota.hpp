// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <list>
#include <nscapi/protobuf/command.hpp>
#include <parsers/where/node.hpp>
#include <string>
#include <vector>

namespace fsrm_quota_check {

// One File Server Resource Manager quota (MSFT_FSRMQuota in
// root\Microsoft\Windows\FSRM). A volume can have plenty of free space while
// a user's or a department's quota on it is full, which no volume-level check
// sees.
//
// Owns every value it exposes: the filter evaluates warning/critical after the
// fetch loop has returned.
struct fsrm_quota {
  std::string path;
  std::string description;
  std::string template_name;
  long long size;       // quota limit in bytes (Size)
  long long used;       // bytes charged to the quota (Usage)
  long long peak_used;  // highest usage seen (PeakUsage)
  bool soft_limit;      // SoftLimit: true = monitoring only, writes are not blocked
  bool disabled;
  bool matches_template;
  // Percentages of the notification thresholds configured on the quota
  // (MSFT_FSRMQuotaThreshold.Percentage), in the order WMI returned them.
  std::vector<long long> threshold_percentages;

  fsrm_quota() : size(0), used(0), peak_used(0), soft_limit(false), disabled(false), matches_template(false) {}

  std::string get_path() const { return path; }
  std::string get_description() const { return description; }
  std::string get_template() const { return template_name; }
  long long get_size() const { return size; }
  long long get_used() const { return used; }
  long long get_peak_used() const { return peak_used; }
  // Clamped: a soft quota can be over its limit, and "-3 GB free" is not a
  // number anyone thresholds on.
  long long get_free() const { return used >= size ? 0 : size - used; }
  // Not clamped at 100: a soft quota over its limit reports how far over.
  long long get_used_pct() const { return size <= 0 ? 0 : (used * 100 / size); }
  long long get_free_pct() const { return size <= 0 ? 0 : (get_free() * 100 / size); }
  long long get_soft_limit() const { return soft_limit ? 1 : 0; }
  long long get_disabled() const { return disabled ? 1 : 0; }
  long long get_matches_template() const { return matches_template ? 1 : 0; }

  // Comma separated configured threshold percentages, ascending ("85, 95").
  std::string get_thresholds() const;
  // The highest configured threshold the usage has reached (used >= pct% of
  // size, exact integer maths rather than the rounded used_pct), 0 if none.
  long long get_threshold_reached() const;
  // ok, threshold (a configured threshold is reached) or exceeded (used >= size).
  std::string get_quota_state() const;

  std::string get_size_human(parsers::where::evaluation_context context) const;
  std::string get_used_human(parsers::where::evaluation_context context) const;
  std::string get_free_human(parsers::where::evaluation_context context) const;
  std::string get_peak_used_human(parsers::where::evaluation_context context) const;

  std::string show() const { return path; }
};

typedef std::list<fsrm_quota> quotas_type;

// Platform data acquisition: WMI on Windows, empty list elsewhere. A host
// without the FSRM role service (namespace or class missing) yields an empty
// list; any other WMI failure (access denied, the FSRM service not answering,
// or any error once the query has been answered, such as a quota row that
// cannot be read) throws wmi_impl::wmi_exception so the check reports it
// instead of claiming there are no quotas, or fewer than there are.
quotas_type query();

namespace check {
// Testable variant over rows that were already read.
void check_fsrm_quota_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                           const quotas_type &quotas);
// Live check: check_fsrm_quota_from() over query(). query() runs only once the
// options have parsed.
void check_fsrm_quota(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
}  // namespace check

}  // namespace fsrm_quota_check
