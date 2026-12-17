// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// What a result on a channel can say about the change it reports, for a
// channel handler that wants to know: header metadata under these keys. A
// producer that tracks state (client/notification_tracker.hpp) sets the ones
// it knows; a handler reads them when they are there and carries on when
// they are not - nothing in the core sets them, and a plain scheduled result
// has none.
//
//   nscp.notification.kind      problem, reminder, recovery, change or removed
//   nscp.notification.previous  the status before the current one began
//   nscp.notification.since     when the current status began, local time
//   nscp.notification.incident  the id of the problem-to-recovery span
//
// LUAScript hands them to a simple_subscription handler as `kind`,
// `previous`, `since` and `incident` in its metadata table.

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

// The short names and values of the fields the header carries.
inline std::vector<std::pair<std::string, std::string> > read(const PB::Common::Header &header) {
  std::vector<std::pair<std::string, std::string> > out;
  const std::string p(prefix);
  for (const std::string &name : fields()) {
    for (const PB::Common::KeyValue &kv : header.metadata()) {
      if (kv.key() == p + name && !kv.value().empty()) {
        out.emplace_back(name, kv.value());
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
