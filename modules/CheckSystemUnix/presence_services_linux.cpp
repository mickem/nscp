// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// presence::services() for Linux: the systemd units check_service reads, with
// their state. Loaded and installed services both: list-units (every loaded
// unit, running or not) is what tells a running service from an installed
// one, which is all the recommender asks.
#include <discovery/presence.hpp>

#include "exec_command.h"
#include "systemd_units_linux.hpp"

namespace presence {
std::vector<service> services() {
  const systemd_units::command_runner run = [](const std::vector<std::string> &args) {
    std::vector<std::string> argv = {"systemctl"};
    argv.insert(argv.end(), args.begin(), args.end());
    return system_exec::run_inventory_command(argv);
  };
  std::vector<service> result;
  for (const auto &row : systemd_units::show_services(systemd_units::list_services(run), run,
                                                      "Id,Description,UnitFileState,LoadState,ActiveState,SubState")) {
    if (row.load_state == "not-found") continue;
    // check_service's state folds the unit-file state in (a running unit with
    // a static unit file reads `static`); presence asks only whether it runs.
    result.push_back({row.name, row.desc, row.start_type, row.sub_state == "running" ? std::string("running") : row.state});
  }
  return result;
}
}  // namespace presence
