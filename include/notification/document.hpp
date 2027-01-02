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
// What the mail is about, from the client's state tracking
// (client/notification_tracker.hpp), or `result` where there is none:
//
//   kind        problem, reminder, recovery, change or removed; result for a
//               client that sends every result (notify = all, and every
//               command line or REST submission)
//   kind_title  PROBLEM, REMINDER, RECOVERY, CHANGE or REMOVED, and
//               NSClient++ for a result: what the default subject puts in
//               brackets
//   is_result, is_new_problem, is_reminder, is_recovery, is_change,
//   is_removed  the kind as flags, so a template can branch without
//               comparing (is_problem is taken: it is about the status)
//   previous    the status before the current one began; absent when there
//               was none. For removed, the status the check was last in.
//   since       when the current status began, local time; absent for
//               removed
//   duration    how long ago that was: 45s, 12m, 2h 5m, 3d 4h. For removed,
//               how long the check has not reported
//   count       results in the current status, the first included
//   incident    the id of one problem-to-recovery span; the mails of one
//               incident share it
// All but kind and kind_title are absent for a result.
//
// A heartbeat (kind heartbeat, kind_title Heartbeat, is_heartbeat) is about
// the target rather than a check. Its status is OK with no incident open and
// the worst open one otherwise, it has no incident, and it adds:
//
//   checks      how many checks the target tracks
//   problems    how many of them have an incident open
//   summary     both in words: "12 checks, 1 problem"
//   every       how often a heartbeat is sent: 24h, 1d
//   has_open    whether any incident is open
//   open[]      the open incidents, worst first: alias, status (what the
//               recipient was told), since and duration (absent when the check
//               has moved on and the mail saying so has not gone out yet)
//   more        how many open incidents open[] leaves out; absent for none
//
// What the machine looked like, when the client has it (SMTPClient's
// `include context`; notification/context.hpp) - absent otherwise, and never
// part of a heartbeat:
//
//   has_context whether there is any
//   context.captured
//               when the tables were taken, local time; absent when not known
//   context.tables[]
//               one per table: name ("processes.top_cpu"), title (what it
//               holds, in words), columns[] (the column names), rows[][]
//               (the cells of each row, in column order, as text), empty
//               (whether it has no rows), more (rows left out; absent for
//               none) and text (the same table as plain text, its columns
//               aligned, for a template that is not HTML)
//   context.truncated
//               whether tables, columns or rows were left out for size

#include <boost/date_time/c_local_time_adjustor.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <ctime>
#include <mustache/mustache.hpp>
#include <notification/context.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <str/format.hpp>
#include <str/xtos.hpp>
#include <string>
#include <vector>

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

// What a mail is about, beyond the result it carries. Default-constructed it
// is a plain result: every result sent as it arrives.
// One open incident, as a heartbeat lists it.
struct incident_line {
  std::string alias;
  std::string status;
  std::string since;
  std::string duration;
};

struct state {
  std::string kind = "result";
  std::string previous;
  std::string since;
  std::string duration;
  long long count = 0;
  std::string incident;
  // A heartbeat's alone.
  long long checks = 0;
  long long problems = 0;
  std::string summary;
  std::string every;
  std::vector<incident_line> open;
  long long more = 0;
};

inline std::string kind_title(const std::string &kind) {
  if (kind == "problem") return "PROBLEM";
  if (kind == "reminder") return "REMINDER";
  if (kind == "recovery") return "RECOVERY";
  if (kind == "change") return "CHANGE";
  if (kind == "removed") return "REMOVED";
  // Not an alert: not shouted.
  if (kind == "heartbeat") return "Heartbeat";
  // A result has no kind worth a word: the bracket says who sent it, as the
  // subject always has.
  return "NSClient++";
}

// A span of time as a person reads it: the two largest units, no zeros at
// the end. 45s, 12m, 2h 5m, 3d 4h.
inline std::string format_duration(long long seconds) {
  if (seconds < 0) seconds = 0;
  const long long d = seconds / 86400, h = (seconds % 86400) / 3600, m = (seconds % 3600) / 60, s = seconds % 60;
  const auto pair = [](const long long a, const char *ua, const long long b, const char *ub) {
    std::string out = std::to_string(a) + ua;
    if (b > 0) out += " " + std::to_string(b) + ub;
    return out;
  };
  if (d > 0) return pair(d, "d", h, "h");
  if (h > 0) return pair(h, "h", m, "m");
  if (m > 0) return pair(m, "m", s, "s");
  return std::to_string(s) + "s";
}

// A point in time as `time` spells it: local time, to the second.
inline std::string format_local_time(const std::time_t t) {
  const boost::posix_time::ptime utc = boost::posix_time::from_time_t(t);
  return str::format::format_date(boost::date_time::c_local_adjustor<boost::posix_time::ptime>::utc_to_local(utc));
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

inline mustache::value context_value(const context &extra) {
  mustache::value node = mustache::value::object();
  if (!extra.captured.empty()) node.set("captured", extra.captured);
  mustache::value tables = mustache::value::list();
  for (const context_table &t : extra.tables) {
    mustache::value table = mustache::value::object();
    table.set("name", t.name);
    table.set("title", t.title);
    mustache::value columns = mustache::value::list();
    for (const std::string &c : t.columns) columns.push_back(c);
    table.set("columns", std::move(columns));
    mustache::value rows = mustache::value::list();
    for (const std::vector<std::string> &r : t.rows) {
      mustache::value row = mustache::value::list();
      for (const std::string &cell : r) row.push_back(cell);
      rows.push_back(std::move(row));
    }
    table.set("rows", std::move(rows));
    table.set("empty", t.rows.empty());
    // The document's own `more` is a heartbeat's, which has no context, so a
    // template's {{#more}} inside a table finds this one or none.
    if (t.more > 0) table.set("more", static_cast<unsigned long long>(t.more));
    table.set("text", context_table_text(t));
    tables.push_back(std::move(table));
  }
  node.set("tables", std::move(tables));
  node.set("truncated", extra.truncated);
  return node;
}
}  // namespace detail

// `extra` is the context to put in the document, already cut to size
// (cap_context()); null or empty for none.
inline mustache::value build_document(const PB::Commands::QueryResponseMessage::Response &result, const std::string &host, const std::string &time,
                                      const state &about = state(), const context *extra = nullptr) {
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

  doc.set("kind", about.kind);
  doc.set("kind_title", kind_title(about.kind));
  doc.set("is_result", about.kind == "result");
  doc.set("is_new_problem", about.kind == "problem");
  doc.set("is_reminder", about.kind == "reminder");
  doc.set("is_recovery", about.kind == "recovery");
  doc.set("is_change", about.kind == "change");
  doc.set("is_removed", about.kind == "removed");
  doc.set("is_heartbeat", about.kind == "heartbeat");
  // Left out rather than set empty: `${since}` in a one-line template then
  // stays as written for a result, the way an unknown name does, and a
  // Mustache section on it is simply false.
  if (about.kind != "result") {
    if (!about.previous.empty()) doc.set("previous", about.previous);
    if (!about.since.empty()) doc.set("since", about.since);
    if (!about.duration.empty()) doc.set("duration", about.duration);
    if (about.count > 0) doc.set("count", about.count);
    if (!about.incident.empty()) doc.set("incident", about.incident);
  }
  if (about.kind == "heartbeat") {
    doc.set("checks", about.checks);
    doc.set("problems", about.problems);
    doc.set("summary", about.summary);
    if (!about.every.empty()) doc.set("every", about.every);
    doc.set("has_open", !about.open.empty());
    mustache::value open = mustache::value::list();
    for (const incident_line &l : about.open) {
      mustache::value item = mustache::value::object();
      item.set("alias", l.alias);
      item.set("status", l.status);
      if (!l.since.empty()) item.set("since", l.since);
      if (!l.duration.empty()) item.set("duration", l.duration);
      open.push_back(std::move(item));
    }
    doc.set("open", std::move(open));
    if (about.more > 0) doc.set("more", about.more);
  }
  // A heartbeat is about the target, not about a moment on the machine.
  const bool has_context = extra != nullptr && !extra->empty() && about.kind != "heartbeat";
  doc.set("has_context", has_context);
  if (has_context) doc.set("context", detail::context_value(*extra));
  return doc;
}

}  // namespace notification
