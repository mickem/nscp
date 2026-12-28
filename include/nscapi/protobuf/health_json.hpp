// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/json.hpp>
#include <cstdint>
#include <nscapi/protobuf/failures.hpp>
#include <nscapi/protobuf/failures_json.hpp>
#include <nscapi/protobuf/health.hpp>

// System health as JSON, in the vocabulary of the failed-check log: `status`
// is the Nagios number and `result` the word for it. Header-only, so that
// whatever sends it off the host spells it the way /api/v2/health does.
namespace health_json {

inline boost::json::object check(const PB::Health::CheckState &c) {
  boost::json::object node;
  node["id"] = static_cast<std::int64_t>(c.id());
  node["name"] = c.name();
  node["command"] = c.command();
  node["kind"] = c.kind() == PB::Health::CheckState::PASSIVE ? "passive" : "active";
  node["status"] = failures_json::status_number(c.status());
  node["result"] = nscapi::failures::status_name(c.status());
  node["confirmed"] = c.confirmed();
  if (c.changed())
    node["previous_result"] = nscapi::failures::status_name(c.previous());
  else
    node["previous_result"] = nullptr;
  node["since"] = c.since();
  node["duration"] = c.duration();
  node["last_seen"] = c.last_seen();
  node["age"] = c.age();
  node["message"] = c.message();
  node["subject"] = c.subject();
  boost::json::array arguments;
  for (const std::string &a : c.arguments()) arguments.emplace_back(a);
  node["arguments"] = arguments;
  return node;
}

inline boost::json::object counts(const PB::Health::Counts &c) {
  boost::json::object node;
  node["total"] = static_cast<std::int64_t>(c.total());
  node["ok"] = static_cast<std::int64_t>(c.ok());
  node["warning"] = static_cast<std::int64_t>(c.warning());
  node["critical"] = static_cast<std::int64_t>(c.critical());
  node["unknown"] = static_cast<std::int64_t>(c.unknown());
  node["pending"] = static_cast<std::int64_t>(c.pending());
  return node;
}

// Everything but the checks. While nothing is tracked the status is UNKNOWN
// rather than OK: a reader that only looks at `status` must not take an agent
// that does not know for one that is well.
inline boost::json::object overall(const PB::Health::HealthResponseMessage::Response &r) {
  const PB::Common::ResultCode status = r.enabled() ? r.status() : PB::Common::ResultCode::UNKNOWN;
  boost::json::object node;
  node["enabled"] = r.enabled();
  node["state"] = !r.enabled() ? "disabled" : status == PB::Common::ResultCode::OK ? "ok" : "degraded";
  node["status"] = failures_json::status_number(status);
  node["result"] = nscapi::failures::status_name(status);
  node["since"] = r.since();
  node["duration"] = r.duration();
  node["revision"] = static_cast<std::int64_t>(r.revision());
  node["counts"] = counts(r.counts());
  node["remove_after"] = r.remove_after();
  node["max_entries"] = static_cast<std::int64_t>(r.max_entries());
  node["confirm"] = static_cast<std::int64_t>(r.confirm());
  node["dropped"] = static_cast<std::int64_t>(r.dropped());
  return node;
}

}  // namespace health_json
