// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <functional>
#include <set>
#include <string>
#include <vector>

// Which checks to propose, from what is found on the host.
//
// The sibling of the module recommender (discovery/recommender.hpp), one
// level down: that one says "SQL Server runs here, so enable CheckMSSQL",
// this one says "the service MSSQLSERVER starts automatically, so check that
// it runs", "C: is a fixed NTFS volume, so check its free space", "the task
// \Backup\Nightly is enabled, so check its last result". Every proposal comes
// from something that was read off the host and says what that was.
//
// The modules do not propose anything themselves. They report facts through
// their presence probes - host.services and host.software (the system
// module), host.volumes (CheckDisk), host.tasks (CheckTaskSched) - and the
// rules here turn the facts into checks. One table in one place, so the
// rules can be read, argued about and tested together.
//
// The checks every host could have (check_cpu, check_memory, ...) are not
// evidence of anything: they are listed apart, flagged `baseline`, and never
// preselected. check_drivesize for all drives is left out of them when every
// volume of the host got a check of its own.
//
// Pure: the facts and the module list come in as arguments.
namespace discovery_checks {

static const char *const tier_recommended = "recommended";
static const char *const tier_optional = "optional";
static const char *const default_interval = "5m";

// --- What the probes said ---------------------------------------------------

struct service {
  std::string name;
  std::string display_name;
  // As the platform spells it: auto, delayed, demand, disabled (Windows);
  // enabled, static, disabled (systemd); enabled, on-demand (launchd).
  std::string start_type;
  // running, stopped, ...; empty when not known.
  std::string state;
};

struct volume {
  // The `drive` of check_drivesize: `C:\`, `/`, `/home`.
  std::string id;
  std::string filesystem;
  // fixed, remote, removable, cdrom, ramdisk, unknown.
  std::string type;
  unsigned long long size_bytes = 0;
};

struct task {
  // The full registered path, \Backup\Nightly; a unit name for a systemd
  // timer, which no check is proposed for.
  std::string id;
  std::string name;
  bool enabled = false;
  bool hidden = false;
};

struct host {
  std::vector<service> services;
  std::set<std::string> software;
  std::vector<volume> volumes;
  std::vector<task> tasks;
};

// --- What is proposed -------------------------------------------------------

// A full check, not a command name.
struct check {
  // Stable, lower case, [a-z0-9_]: the alias or schedule entry it becomes.
  std::string id;
  std::string module;
  std::string command;
  // As they are typed after the command.
  std::string arguments;
  // What was found on the host that the check is proposed for, as a sentence.
  std::string why;
  // recommended or optional. Only a recommended check that is not `baseline`
  // is preselected.
  std::string tier;
  // A suggested schedule for passive targets, e.g. 5m.
  std::string interval;
  // Offered to every host rather than found on this one.
  bool baseline = false;

  std::string command_line() const { return arguments.empty() ? command : command + " " + arguments; }
};

// --- The rules --------------------------------------------------------------

// Software whose services are worth a "this service is running" check, and -
// on Windows - the events that say it is in trouble.
struct software_rule {
  // "SQL Server", without an article.
  std::string what;
  // Service names, compared without case; a trailing `*` matches a prefix.
  std::vector<std::string> services;
  // check_eventlog for a host with this role: the log and the event ids
  // known to mean trouble, with the source they come from (a substring,
  // empty for any). No ids, no event check.
  std::string event_log;
  std::string event_source;
  std::vector<int> event_ids;
  // What the events mean, for the reason.
  std::string event_what;
};
const std::vector<software_rule> &software();

// Whether `id` can name an alias or a schedule entry.
bool valid_id(const std::string &id);

// Exposed for the tests.
// `C:\` -> disk_c, `/` -> disk_root, `/var/log` -> disk_var_log.
std::string drive_id(const std::string &drive);
// What follows `drive=`: `C:` for a drive letter (a trailing backslash is an
// escape on an alias line), a unix path as it is. Empty for a drive that
// cannot be written on an alias line (spaces, quotes, backslashes).
std::string drive_argument(const std::string &drive);
// starts when the host does: auto and delayed (Windows), enabled (systemd,
// launchd).
bool starts_automatically(const std::string &start_type);

// The checks for this host: what was found first (services of known
// software, volumes, the checks of modules whose software is here, scheduled
// tasks, events of the roles the host has), then the checks every host is
// offered. Only for modules this installation can load (`available`); ids
// are unique - two checks whose names make the same id are numbered. A check
// that had to be left out is said in `notes`, when given.
std::vector<check> recommend(const host &found, const std::function<bool(const std::string &module)> &available,
                             std::vector<std::string> *notes = nullptr);

}  // namespace discovery_checks
