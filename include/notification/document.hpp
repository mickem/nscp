// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// The notification document: one check result as the tree of values every
// template is rendered against, whichever client sends it. A client builds
// it once per result and hands it to notification::render_line() for a
// one-line template and to mustache::render() for a template file - so a
// field added here is available to all of them, in both syntaxes, and no
// client keeps a list of placeholders of its own.
//
//   host        the host the result is about
//   time        when it was rendered, local time
//   alias       the name the result was submitted under: the schedule's name
//               for a scheduled check, the command when there is none
//   source      the same - what %source% has always meant
//   command     the check that ran
//   status      OK, WARNING, CRITICAL or UNKNOWN
//   is_ok, is_warning, is_critical, is_unknown, is_problem
//               so a template can branch without comparing
//   output      the check's text without performance data, one line per
//               line of the result
//   perfdata    the performance data alone, in Nagios syntax
//   message     both, as the Nagios plugin string: what %message% has always
//               meant
//   has_perf    whether any line carries performance data
//   lines[]     message, and perf[]: alias, value, unit, warn, crit, min, max,
//               warn_unit, crit_unit
//               warn_unit/crit_unit are the unit when that threshold is a
//               plain number and empty when it is a range or absent, so
//               {{warn}}{{warn_unit}} reads "85%" but never "10:20%"
//
// The fields that describe a change of state (kind, previous, since, ...)
// arrive with the state tracking; nothing here knows the previous result.

#include <mustache/mustache.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <str/xtos.hpp>
#include <string>

namespace notification {

inline std::string status_name(const PB::Common::ResultCode code) {
  switch (code) {
    case PB::Common::ResultCode::OK:
      return "OK";
    case PB::Common::ResultCode::WARNING:
      return "WARNING";
    case PB::Common::ResultCode::CRITICAL:
      return "CRITICAL";
    default:
      return "UNKNOWN";
  }
}

namespace detail {
inline mustache::value perf_value(const PB::Common::PerformanceData &perf) {
  mustache::value item = mustache::value::object();
  item.set("alias", perf.alias());
  if (perf.has_float_value()) {
    const auto &v = perf.float_value();
    item.set("value", str::xtos_non_sci(v.value()));
    item.set("unit", v.unit());
    // The range as the check wrote it ("10:20", "@0:90") when there is one:
    // the number beside it is only its lower bound.
    // The unit only goes after a plain number: "10:20%" reads as malformed.
    if (!v.warning_range().empty()) {
      item.set("warn", v.warning_range());
      item.set("warn_unit", std::string());
    } else {
      item.set("warn", v.has_warning() ? str::xtos_non_sci(v.warning().value()) : std::string());
      item.set("warn_unit", v.has_warning() ? v.unit() : std::string());
    }
    if (!v.critical_range().empty()) {
      item.set("crit", v.critical_range());
      item.set("crit_unit", std::string());
    } else {
      item.set("crit", v.has_critical() ? str::xtos_non_sci(v.critical().value()) : std::string());
      item.set("crit_unit", v.has_critical() ? v.unit() : std::string());
    }
    item.set("min", v.has_minimum() ? str::xtos_non_sci(v.minimum().value()) : std::string());
    item.set("max", v.has_maximum() ? str::xtos_non_sci(v.maximum().value()) : std::string());
  } else {
    item.set("value", perf.has_string_value() ? perf.string_value().value() : std::string());
    for (const char *key : {"unit", "warn", "crit", "min", "max", "warn_unit", "crit_unit"}) item.set(key, std::string());
  }
  return item;
}
}  // namespace detail

inline mustache::value build_document(const PB::Commands::QueryResponseMessage::Response &result, const std::string &host, const std::string &time) {
  mustache::value doc = mustache::value::object();
  const std::string alias = result.alias().empty() ? result.command() : result.alias();
  doc.set("host", host);
  doc.set("time", time);
  doc.set("alias", alias);
  doc.set("source", alias);
  doc.set("command", result.command());

  const PB::Common::ResultCode code = result.result();
  doc.set("status", status_name(code));
  doc.set("is_ok", code == PB::Common::ResultCode::OK);
  doc.set("is_warning", code == PB::Common::ResultCode::WARNING);
  doc.set("is_critical", code == PB::Common::ResultCode::CRITICAL);
  doc.set("is_unknown", code != PB::Common::ResultCode::OK && code != PB::Common::ResultCode::WARNING && code != PB::Common::ResultCode::CRITICAL);
  doc.set("is_problem", code != PB::Common::ResultCode::OK);

  std::string output, perfdata;
  bool has_perf = false;
  mustache::value lines = mustache::value::list();
  for (const auto &line : result.lines()) {
    mustache::value item = mustache::value::object();
    item.set("message", line.message());
    mustache::value perf = mustache::value::list();
    for (const auto &p : line.perf()) perf.push_back(detail::perf_value(p));
    if (line.perf_size() > 0) {
      has_perf = true;
      if (!perfdata.empty()) perfdata += " ";
      perfdata += nscapi::protobuf::functions::build_performance_data(line, nscapi::protobuf::functions::no_truncation);
    }
    item.set("perf", std::move(perf));
    lines.push_back(std::move(item));
    if (!output.empty()) output += "\n";
    output += line.message();
  }
  doc.set("output", output);
  doc.set("perfdata", perfdata);
  doc.set("message", nscapi::protobuf::functions::query_data_to_nagios_string(result, nscapi::protobuf::functions::no_truncation));
  doc.set("has_perf", has_perf);
  doc.set("lines", std::move(lines));
  return doc;
}

}  // namespace notification
