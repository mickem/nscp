// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// systemd timers as check_tasksched sees them: the pure parsers, unit-tested on
// every platform. task_source_linux.cpp runs systemctl and feeds them.
//
// systemctl is run with TZ=UTC and LC_ALL=C, so every timestamp it prints
// reads "Sun 2026-12-06 05:12:47 UTC" whatever the host's zone and systemd
// version (--timestamp=unix needs systemd 251).

#include <string>
#include <vector>

namespace systemd_timers {

struct timer {
  std::string unit;  // backup.timer
  std::string description;
  std::string load_state;
  std::string active_state;     // of the timer: active (waiting) or inactive
  std::string unit_file_state;  // enabled, disabled, static, transient, ...
  bool transient = false;
  std::string service;         // the unit the timer activates (Unit=)
  long long last_trigger = 0;  // epoch seconds, 0 when it never fired
  long long next_elapse = 0;   // epoch seconds, 0 when it will not fire

  // From the activated service; service_loaded is false when it is missing.
  bool service_loaded = false;
  std::string service_active_state;  // inactive, activating, active, failed, ...
  std::string service_result;        // success, exit-code, signal, timeout, ...
  std::string application;           // ExecStart path
  std::string parameters;            // ExecStart argv after argv[0]
  std::string working_directory;
  int exec_main_code = 0;  // CLD_EXITED 1, CLD_KILLED 2, CLD_DUMPED 3; 0 never ran
  long long exec_main_status = 0;
  long long exec_main_start = 0;  // epoch seconds, 0 never
  long long exec_main_exit = 0;   // epoch seconds, 0 never or still running
};

// The properties read, for `systemctl show --property=`.
std::string timer_properties();
std::string service_properties();

// Unit names from `systemctl list-units --type=timer --all --no-legend --plain`
// or `systemctl list-unit-files --type=timer --no-legend` (the first column of
// either). Template units (foo@.timer) are skipped: they are not timers until
// instantiated, and an instance shows up under its own name. Throws on a row
// whose first column is not a timer unit name.
std::vector<std::string> parse_unit_names(const std::string &output);

// "Sun 2026-12-06 05:12:47 UTC" to epoch seconds. 0 for an empty value or
// "n/a" (never). -1 for anything else, which the caller must not take as never.
long long parse_timestamp(const std::string &text);

// A systemd timespan ("4d 17h 45min 59.783726s", "0", "infinity") in
// microseconds. -1 for "infinity", -2 for anything that does not parse.
long long parse_timespan_us(const std::string &text);

// Splits `ExecStart={ path=/usr/bin/x ; argv[]=/usr/bin/x -a b ; ... }` into
// the path and the arguments after argv[0]. Only the first command is read.
void parse_exec_start(const std::string &value, std::string &application, std::string &parameters);

// The timers of a `systemctl show --property=<timer_properties()>` response.
// `now` and `monotonic_now` (CLOCK_REALTIME and CLOCK_MONOTONIC, seconds)
// place a monotonic next elapse on the wall clock. Throws on a timestamp it
// cannot read. Units systemd does not know (LoadState=not-found) are dropped,
// and so is every block after the first with the same Id (an aliased timer is
// asked for under each of its names).
std::vector<timer> parse_timers(const std::string &output, long long now, long long monotonic_now);

// Fills the service fields of `timers` from a `systemctl show
// --property=<service_properties()>` response over their services.
void attach_services(std::vector<timer> &timers, const std::string &output);

// The keyword values, from one timer.
std::string title_of(const timer &t);  // unit without .timer
bool is_enabled(const timer &t);
// ready 3, running 4, disabled 1, failed 5 (the Windows TASK_STATE values
// where the meaning is the same).
long long status_of(const timer &t);
std::string status_name(long long status);
bool status_value(const std::string &name, long long &value);
// ExecMainStatus; a run killed by a signal reads as minus the signal, so the
// default critical (exit_code < 0) catches a crash. 0 when it never ran.
long long exit_code_of(const timer &t);
// Seconds the last run took; still running counts up to `now`; -1 never ran.
long long duration_of(const timer &t, long long now);

}  // namespace systemd_timers
