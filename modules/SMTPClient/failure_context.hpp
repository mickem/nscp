// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// `include context = diagnostics`: what the machine looked like when a check
// failed, for the mail about it.
//
// The core records every failed check with a reference to its latest
// diagnostics snapshot (service/failed_check_store.hpp, when
// [/settings/core/failed checks] `capture diagnostics` is on). That snapshot
// is of the whole machine and shared by every failure recorded in the same
// diagnostics interval, so it does not matter which entry it is read from and
// nothing here matches an entry to the check the mail is about: the newest
// entry is asked for, and used when it is recent enough to be about the same
// moment as the result.
//
// Nothing in here fails a mail: whatever cannot be read - a core without the
// call, capture switched off, a snapshot released to stay within the budget -
// is a mail without context and a reason for the debug log.

#include <cctype>
#include <client/diagnostics_renderer.hpp>
#include <ctime>
#include <functional>
#include <notification/context.hpp>
#include <notification/document.hpp>
#include <nscapi/protobuf/failures.hpp>
#include <string>
#include <utility>
#include <vector>

namespace smtp_client {

// What a target's `include context` asks for.
enum class context_mode { none, diagnostics };

// The setting as written into a mode. False, with `mode` none, for a value
// that is neither: the load reports it and the target mails without context.
inline bool parse_context_mode(const std::string &value, context_mode &mode) {
  std::string v;
  for (const char c : value) {
    if (c != ' ' && c != '\t') v += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  mode = context_mode::none;
  if (v.empty() || v == "none") return true;
  if (v == "diagnostics") {
    mode = context_mode::diagnostics;
    return true;
  }
  return false;
}

// Whether a mail of this kind about this status carries context: one that
// says something is wrong now. Not a recovery or an OK result (the failure
// the newest snapshot belongs to is some other check's), not a removal
// (nothing was measured), not a heartbeat (it is about the target).
inline bool wants_context(const std::string &kind, const PB::Common::ResultCode status) {
  if (kind == "problem" || kind == "change" || kind == "reminder") return true;
  return kind == "result" && status != PB::Common::ResultCode::OK;
}

// How far apart the newest failure and the result a mail is about may be for
// the failure's snapshot to be shown with it. A snapshot is taken once a
// diagnostics interval, and the result reaches the channel after the check
// has returned; a mail that waited in a queue for an hour must not show what
// the machine looks like now as what it looked like then.
static const long long context_max_age_seconds = 120;

// A diagnostics snapshot as the tables of a mail, uncut. The cells are turned
// into text the way the `nscp test` prompt prints them
// (client/diagnostics_renderer.hpp), so a number reads the same in both.
inline notification::context diagnostics_tables(const PB::Diagnostics::DiagnosticsMessage &snapshot) {
  notification::context out;
  for (const PB::Diagnostics::Section &section : snapshot.sections()) {
    notification::context_table table;
    table.name = section.name();
    table.title = section.description().empty() ? section.name() : section.description();
    // A section that could not be collected is not the same as one with
    // nothing in it.
    if (!section.error().empty()) table.title += " (not collected: " + section.error() + ")";
    for (const PB::Diagnostics::Column &c : section.columns()) table.columns.push_back(c.unit().empty() ? c.name() : c.name() + " (" + c.unit() + ")");
    for (const PB::Diagnostics::Row &r : section.rows()) {
      std::vector<std::string> row;
      for (int i = 0; i < section.columns_size(); ++i)
        row.push_back(i < r.cells_size() ? client::diagnostics_detail::cell_text(r.cells(i), section.columns(i).type()) : std::string());
      table.rows.push_back(std::move(row));
    }
    out.tables.push_back(std::move(table));
  }
  return out;
}

// The two calls into the core, as nscapi::core_wrapper has them: the newest
// `limit` entries after `since`, and one entry with its snapshots. Both
// answer a serialised PB::Failures::FailuresResponseMessage, or nothing.
struct failure_source {
  std::function<std::string(unsigned long long since, unsigned int limit)> list;
  std::function<std::string(unsigned long long index)> entry;
};

// The context for a mail about a result received at `received` (seconds
// since the epoch), cut to what a mail carries. False, with `why` saying so
// for the log, when there is none to show.
inline bool read_failure_context(const failure_source &source, const std::time_t received, notification::context &out, std::string &why) {
  const auto first_entry = [&why](const std::string &envelope, PB::Failures::FailuresResponseMessage &message) {
    if (envelope.empty()) {
      why = "the core did not answer (it may predate the failed-check log)";
      return false;
    }
    if (!message.ParseFromString(envelope) || message.payload_size() == 0) {
      why = "the core's answer could not be read";
      return false;
    }
    if (message.payload(0).entries_size() == 0) {
      why = "the failed-check log holds no entry";
      return false;
    }
    return true;
  };
  if (received <= 0) {
    why = "it is not known when the result was received";
    return false;
  }
  if (!source.list || !source.entry) {
    why = "there is no core to ask";
    return false;
  }
  PB::Failures::FailuresResponseMessage listing;
  if (!first_entry(source.list(0, 1), listing)) return false;
  // Newest first.
  const PB::Failures::FailedCheck &newest = listing.payload(0).entries(0);
  if (newest.diagnostics().state() != PB::Failures::DiagnosticsContext::CAPTURED) {
    why = std::string("the newest failed check has no diagnostics (") + nscapi::failures::context_state_name(newest.diagnostics().state()) + ")";
    return false;
  }
  const long long apart = static_cast<long long>(newest.timestamp()) - static_cast<long long>(received);
  if (apart > context_max_age_seconds || apart < -context_max_age_seconds) {
    why = "the newest failed check is " + std::to_string(apart < 0 ? -apart : apart) + "s away from the result";
    return false;
  }
  PB::Failures::FailuresResponseMessage one;
  if (!first_entry(source.entry(newest.index()), one)) return false;
  const PB::Failures::DiagnosticsContext &diagnostics = one.payload(0).entries(0).diagnostics();
  if (diagnostics.state() != PB::Failures::DiagnosticsContext::CAPTURED || !diagnostics.has_snapshot()) {
    why = std::string("the diagnostics of the newest failed check are gone (") + nscapi::failures::context_state_name(diagnostics.state()) + ")";
    return false;
  }
  notification::context all = diagnostics_tables(diagnostics.snapshot());
  if (all.empty()) {
    why = "the diagnostics snapshot holds no table";
    return false;
  }
  if (diagnostics.captured_at() > 0) all.captured = notification::format_local_time(static_cast<std::time_t>(diagnostics.captured_at()));
  out = notification::cap_context(all);
  return true;
}

}  // namespace smtp_client
