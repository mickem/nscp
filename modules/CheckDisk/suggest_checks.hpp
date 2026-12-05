// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>
#include <vector>

#include "storage_facts.hpp"

// The checks CheckDisk proposes for this host: the answer of its `disk.checks`
// discovery probe (kind `suggest`), which the setup wizard reads
// (discovery/setup.hpp). One free-space check per volume worth watching.
//
// Pure: the volumes come in as the `storage` fact set reads them
// (storage_facts::gather()), so what is proposed is unit tested without a
// disk.
namespace suggest_checks {

struct check {
  // The alias or schedule entry the check becomes: disk_c, disk_root.
  std::string id;
  std::string command;
  std::string arguments;
  std::string why;
  // recommended, optional or noisy.
  std::string tier;
  std::string interval;
};

// The id for a volume: `C:\` -> disk_c, `/` -> disk_root, `/var/log` ->
// disk_var_log. Empty when the name leaves nothing to build one from.
std::string drive_id(const std::string &drive);

// What check_drivesize takes as `drive=` for a volume, or nothing when the
// volume cannot be named on an alias line without quoting (a space, a quote,
// a folder mount on Windows): those are left for a person to add.
std::string drive_argument(const std::string &drive);

// A fixed volume is recommended; a removable or remote one is optional (it
// comes and goes, and a check of a remote one waits on its server). Optical
// drives, RAM disks and anything unknown are not proposed.
std::vector<check> for_volumes(const std::vector<storage_facts::volume> &volumes);

}  // namespace suggest_checks
