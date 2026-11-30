// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// presence::services() for macOS: the launchd jobs the `services` fact set
// lists. Without a state: the inventory reader does not read one. The
// recommender reads an empty state as unknown, so a matching job is reported
// as installed - never as running or stopped, which nobody observed.
#include <discovery/presence.hpp>
#include <facts/service_facts.hpp>

namespace presence {
std::vector<service> services() {
  std::vector<service> result;
  for (const auto &s : service_facts::gather()) result.push_back({s.name, s.display_name, s.start_type, ""});
  return result;
}
}  // namespace presence
