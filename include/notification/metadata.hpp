// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// What a result on a channel can say about the change it reports, for a
// channel handler that wants to know: header metadata under these keys.
// Whoever puts a result on a channel may set the ones it knows; a handler
// reads them when they are there and carries on when they are not. Nothing
// in the core sets them, and a plain scheduled result has none.
//
//   nscp.notification.kind      problem, reminder, recovery, change or removed
//   nscp.notification.previous  the status before the current one began
//   nscp.notification.since     when the current status began, in seconds
//                               since the epoch
//   nscp.notification.incident  the id of the problem-to-recovery span
//
// They are ordinary header metadata: nothing but the key says what they are,
// and anything that can submit to a channel can set them to anything. So
// read() is where they are checked - it hands a consumer, which may put them
// in a subject or a Message-ID, only values that problem_with() accepts. A
// producer does well to check with problem_with() too, to tell whoever set a
// value that cannot be instead of having it dropped on the way.
//
// LUAScript hands them to a simple_subscription handler as `kind`,
// `previous`, `since` and `incident` in its metadata table, and a script sets
// them under the same names in the table it gives Core:simple_submit.

#include <algorithm>
#include <cctype>
#include <nscapi/protobuf/command.hpp>
#include <string>
#include <utility>
#include <vector>

namespace notification {
namespace metadata {

static const char *const prefix = "nscp.notification.";

// The fields, by the short name a handler sees them under.
inline const std::vector<std::string> &fields() {
  static const std::vector<std::string> names{"kind", "previous", "since", "incident"};
  return names;
}

// What a text a submitter gave may hold: something, at most `most` bytes,
// and no control characters (a line break would end a mail header).
inline std::string problem_with_text(const std::string &name, const std::string &value, const std::size_t most = 256) {
  if (value.empty()) return name + " is empty";
  if (value.size() > most) return name + " is longer than " + std::to_string(most) + " bytes";
  for (const char c : value) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f) return name + " holds a control character";
  }
  return std::string();
}

// Why `value` cannot be the field `name` (by its short name), or nothing when
// it can.
inline std::string problem_with(const std::string &name, const std::string &value) {
  const std::string text = problem_with_text(name, value);
  if (!text.empty()) return text;
  if (name == "kind") {
    static const std::vector<std::string> kinds{"problem", "reminder", "recovery", "change", "removed"};
    if (std::find(kinds.begin(), kinds.end(), value) == kinds.end()) return "kind is one of problem, reminder, recovery, change and removed, not " + value;
  } else if (name == "previous") {
    static const std::vector<std::string> statuses{"OK", "WARNING", "CRITICAL", "UNKNOWN"};
    if (std::find(statuses.begin(), statuses.end(), value) == statuses.end()) return "previous is one of OK, WARNING, CRITICAL and UNKNOWN, not " + value;
  } else if (name == "since") {
    if (value.size() > 12 || !std::all_of(value.begin(), value.end(), [](const char c) { return c >= '0' && c <= '9'; }))
      return "since is a whole number of seconds since the epoch, not " + value;
  } else if (name == "incident") {
    if (value.size() > 64 || !std::all_of(value.begin(), value.end(),
                                          [](const char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '.' || c == '_' || c == '-'; }))
      return "incident is at most 64 letters, digits, dots, dashes and underscores";
  } else {
    return name + " is not a notification field";
  }
  return std::string();
}

// The short names and values of the fields the header carries. A value that
// cannot be that field (problem_with) is left out, as if it was not set.
inline std::vector<std::pair<std::string, std::string> > read(const PB::Common::Header &header) {
  std::vector<std::pair<std::string, std::string> > out;
  const std::string p(prefix);
  for (const std::string &name : fields()) {
    for (const PB::Common::KeyValue &kv : header.metadata()) {
      if (kv.key() == p + name) {
        if (problem_with(name, kv.value()).empty()) out.emplace_back(name, kv.value());
        break;
      }
    }
  }
  return out;
}

// Set one field (by its short name), replacing a value already there.
inline void write(PB::Common::Header &header, const std::string &name, const std::string &value) {
  const std::string key = std::string(prefix) + name;
  for (PB::Common::KeyValue &kv : *header.mutable_metadata()) {
    if (kv.key() == key) {
      kv.set_value(value);
      return;
    }
  }
  PB::Common::KeyValue *kv = header.add_metadata();
  kv->set_key(key);
  kv->set_value(value);
}

}  // namespace metadata
}  // namespace notification
