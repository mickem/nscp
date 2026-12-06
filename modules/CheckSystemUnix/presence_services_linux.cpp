// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// presence::services() for Linux: every service systemd knows, with its state.
#include "presence_services_linux.hpp"

#include <process/exec_command.hpp>
#include <set>
#include <sstream>

namespace presence {
namespace {
bool ends_with(const std::string &s, const std::string &suffix) {
  return s.size() > suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
}  // namespace

std::vector<service> systemd_services(const systemd_units::command_runner &run) {
  // list-units --all lists only the units systemd has loaded, which leaves out
  // a service that is installed but disabled and never started - exactly the
  // "installed but not running" case worth suggesting. So the unit files are
  // listed too, and the two are asked together.
  std::set<std::string> names;
  std::istringstream files(run({"list-unit-files", "--type=service", "--no-legend", "--no-pager"}));
  std::string line;
  while (std::getline(files, line)) {
    std::istringstream row(line);
    std::string name;
    if (!(row >> name)) continue;
    // A bare template (getty@.service) is no service until instantiated, and
    // `show` cannot be asked about one.
    if (!ends_with(name, ".service") || ends_with(name, "@.service")) continue;
    if (!checks::check_svc_filter::is_safe_unit_name(name)) continue;
    names.insert(name);
  }
  for (const std::string &name : systemd_units::list_services(run)) names.insert(name);

  std::vector<service> result;
  for (const auto &row : systemd_units::show_services(std::vector<std::string>(names.begin(), names.end()), run,
                                                      "Id,Description,UnitFileState,LoadState,ActiveState,SubState")) {
    if (row.load_state == "not-found") continue;
    // check_service's state folds the unit-file state in (a running unit with
    // a static unit file reads `static`); presence asks only whether it runs,
    // and an inactive unit is plainly stopped.
    std::string state = row.state;
    if (row.sub_state == "running") {
      state = "running";
    } else if (row.active == "inactive" || row.active == "failed") {
      state = "stopped";
    }
    result.push_back({row.name, row.desc, row.start_type, state});
  }
  return result;
}

std::vector<service> services() {
  return systemd_services([](const std::vector<std::string> &args) {
    std::vector<std::string> argv = {"systemctl"};
    argv.insert(argv.end(), args.begin(), args.end());
    return system_exec::run_inventory_command(argv);
  });
}
}  // namespace presence
