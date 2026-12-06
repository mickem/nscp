// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// presence::services() for Windows: the SCM enumeration check_service and the
// `services` fact set use, with the state the fact set leaves out.
#include <discovery/presence.hpp>
#include <win/services.hpp>

namespace presence {
std::vector<service> services() {
  std::vector<service> result;
  for (const auto &s : win_list_services::enum_services("", SERVICE_WIN32, SERVICE_STATE_ALL, {}, true)) {
    result.push_back({s.name, s.displayname, s.get_start_type_s(), s.get_state_s()});
  }
  return result;
}
}  // namespace presence
