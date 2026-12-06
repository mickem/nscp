// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "systemd_timers.hpp"

#include <gtest/gtest.h>

#include <stdexcept>

using namespace systemd_timers;

namespace {
// 2026-12-06 06:00:00 UTC, and the monotonic clock at that instant.
const long long NOW = 1796536800;
const long long MONO_NOW = 400000;

// Captured from systemd 255 (Ubuntu 24.04) with TZ=UTC LC_ALL=C.
const char *const TIMERS =
    "Unit=logrotate.service\n"
    "NextElapseUSecRealtime=Sun 2026-12-06 23:00:00 UTC\n"
    "NextElapseUSecMonotonic=0\n"
    "LastTriggerUSec=Sat 2026-12-05 23:00:12 UTC\n"
    "Id=logrotate.timer\n"
    "Description=Daily rotation of log files\n"
    "LoadState=loaded\n"
    "ActiveState=active\n"
    "UnitFileState=enabled\n"
    "Transient=no\n"
    "\n"
    "Unit=fstrim.service\n"
    "NextElapseUSecRealtime=\n"
    "NextElapseUSecMonotonic=infinity\n"
    "LastTriggerUSec=\n"
    "Id=fstrim.timer\n"
    "Description=Discard unused filesystem blocks once a week\n"
    "LoadState=loaded\n"
    "ActiveState=inactive\n"
    "UnitFileState=enabled\n"
    "Transient=no\n"
    "\n"
    "Unit=nscp-probe.service\n"
    "NextElapseUSecRealtime=\n"
    "NextElapseUSecMonotonic=4d 17h 45min 59.783726s\n"
    "LastTriggerUSec=\n"
    "Id=nscp-probe.timer\n"
    "Description=/bin/sh -c exit 3\n"
    "LoadState=loaded\n"
    "ActiveState=active\n"
    "UnitFileState=transient\n"
    "Transient=yes\n"
    "\n"
    "Unit=\n"
    "NextElapseUSecRealtime=\n"
    "NextElapseUSecMonotonic=infinity\n"
    "LastTriggerUSec=\n"
    "Id=nosuch.timer\n"
    "Description=nosuch.timer\n"
    "LoadState=not-found\n"
    "ActiveState=inactive\n"
    "UnitFileState=\n"
    "Transient=no\n";

const char *const SERVICES =
    "Type=oneshot\n"
    "Result=success\n"
    "ExecMainStartTimestamp=Sat 2026-12-05 23:00:12 UTC\n"
    "ExecMainExitTimestamp=Sat 2026-12-05 23:00:14 UTC\n"
    "ExecMainCode=1\n"
    "ExecMainStatus=0\n"
    "ExecStart={ path=/usr/sbin/logrotate ; argv[]=/usr/sbin/logrotate /etc/logrotate.conf ; ignore_errors=no ; start_time=[Sat 2026-12-05 23:00:12 UTC] ; "
    "stop_time=[Sat 2026-12-05 23:00:12 UTC] ; pid=1491024 ; code=exited ; status=0 }\n"
    "WorkingDirectory=\n"
    "Id=logrotate.service\n"
    "LoadState=loaded\n"
    "ActiveState=inactive\n"
    "\n"
    "Result=success\n"
    "ExecMainStartTimestamp=\n"
    "ExecMainExitTimestamp=\n"
    "ExecMainCode=0\n"
    "ExecMainStatus=0\n"
    "ExecStart={ path=/sbin/fstrim ; argv[]=/sbin/fstrim --listed-in /etc/fstab:/proc/self/mountinfo --verbose --quiet-unsupported ; ignore_errors=no ; "
    "start_time=[n/a] ; stop_time=[n/a] ; pid=0 ; code=(null) ; status=0/0 }\n"
    "WorkingDirectory=/var/tmp\n"
    "Id=fstrim.service\n"
    "LoadState=loaded\n"
    "ActiveState=inactive\n"
    "\n"
    "Result=exit-code\n"
    "ExecMainStartTimestamp=Sun 2026-12-06 05:59:00 UTC\n"
    "ExecMainExitTimestamp=Sun 2026-12-06 05:59:03 UTC\n"
    "ExecMainCode=1\n"
    "ExecMainStatus=3\n"
    "ExecStart={ path=/bin/sh ; argv[]=/bin/sh -c sleep 0; exit 3 ; ignore_errors=no ; start_time=[Sun 2026-12-06 05:59:00 UTC] ; stop_time=[Sun "
    "2026-12-06 05:59:03 UTC] ; pid=1521465 ; code=exited ; status=3 }\n"
    "Id=nscp-probe.service\n"
    "LoadState=loaded\n"
    "ActiveState=failed\n";

std::vector<timer> parsed() {
  auto timers = parse_timers(TIMERS, NOW, MONO_NOW);
  attach_services(timers, SERVICES);
  return timers;
}
}  // namespace

TEST(systemd_timers, timestamps_are_utc_and_never_is_zero) {
  EXPECT_EQ(parse_timestamp("Sun 2026-12-06 06:00:00 UTC"), NOW);
  EXPECT_EQ(parse_timestamp("Thu 1970-01-01 00:00:01 UTC"), 1);
  EXPECT_EQ(parse_timestamp("Wed 2099-07-15 13:45:00 UTC"), 4087806300LL);
  EXPECT_EQ(parse_timestamp("2026-12-06 06:00:00 UTC"), NOW);
  EXPECT_EQ(parse_timestamp(""), 0);
  EXPECT_EQ(parse_timestamp("n/a"), 0);
}

TEST(systemd_timers, a_timestamp_in_another_zone_or_shape_is_refused) {
  for (const char *bad : {"Sun 2026-12-06 06:00:00 CET", "Sun 2026-12-06 06:00:00", "Sun 2026-12-06 06:00 UTC", "Sun 2026-13-06 06:00:00 UTC",
                          "Sun 26-12-06 06:00:00 UTC", "@1796536800", "garbage"}) {
    EXPECT_EQ(parse_timestamp(bad), -1) << bad;
  }
}

TEST(systemd_timers, timespans) {
  EXPECT_EQ(parse_timespan_us("0"), 0);
  EXPECT_EQ(parse_timespan_us("infinity"), -1);
  EXPECT_EQ(parse_timespan_us("4d 17h 45min 59.783726s"), ((4LL * 24 + 17) * 3600 + 45 * 60 + 59) * 1000000 + 783726);
  EXPECT_EQ(parse_timespan_us("1w 2ms 3us"), 604800000000LL + 2003);
  EXPECT_EQ(parse_timespan_us(""), -2);
  EXPECT_EQ(parse_timespan_us("5 parsecs"), -2);
  EXPECT_EQ(parse_timespan_us("1.h"), -2);
}

TEST(systemd_timers, exec_start_keeps_semicolons_inside_arguments) {
  std::string app, params;
  parse_exec_start("{ path=/bin/sh ; argv[]=/bin/sh -c sleep 0; exit 3 ; ignore_errors=no ; start_time=[n/a] }", app, params);
  EXPECT_EQ(app, "/bin/sh");
  EXPECT_EQ(params, "-c sleep 0; exit 3");
  parse_exec_start("{ path=/usr/bin/true ; argv[]=/usr/bin/true ; ignore_errors=no }", app, params);
  EXPECT_EQ(app, "/usr/bin/true");
  EXPECT_EQ(params, "");
  parse_exec_start("", app, params);
  EXPECT_EQ(app, "");
  EXPECT_EQ(params, "");
}

TEST(systemd_timers, unit_lists_from_list_units_and_list_unit_files) {
  const auto loaded = parse_unit_names(
      "apt-daily.timer              loaded active   waiting Daily apt download activities\n"
      "fstrim.timer                 loaded inactive dead    Discard unused filesystem blocks once a week\n");
  EXPECT_EQ(loaded, (std::vector<std::string>{"apt-daily.timer", "fstrim.timer"}));
  const auto files = parse_unit_names(
      "systemd-sysupdate.timer        disabled enabled\n"
      "systemd-tmpfiles-clean.timer   static   -\n"
      "getty@.timer                   disabled enabled\n"
      "\n");
  EXPECT_EQ(files, (std::vector<std::string>{"systemd-sysupdate.timer", "systemd-tmpfiles-clean.timer"}));
  EXPECT_THROW(parse_unit_names("0 timers listed.\n"), std::runtime_error);
  EXPECT_THROW(parse_unit_names("foo.service loaded active\n"), std::runtime_error);
}

TEST(systemd_timers, a_waiting_timer_whose_last_run_succeeded) {
  const auto timers = parsed();
  ASSERT_EQ(timers.size(), 3u);  // nosuch.timer is not-found
  const timer &t = timers[0];
  EXPECT_EQ(title_of(t), "logrotate");
  EXPECT_EQ(t.description, "Daily rotation of log files");
  EXPECT_TRUE(is_enabled(t));
  EXPECT_FALSE(t.transient);
  EXPECT_EQ(status_name(status_of(t)), "ready");
  EXPECT_EQ(t.last_trigger, NOW - 7 * 3600 + 12);
  EXPECT_EQ(t.next_elapse, NOW + 17 * 3600);
  EXPECT_TRUE(t.service_loaded);
  EXPECT_EQ(t.application, "/usr/sbin/logrotate");
  EXPECT_EQ(t.parameters, "/etc/logrotate.conf");
  EXPECT_EQ(t.service_result, "success");
  EXPECT_EQ(exit_code_of(t), 0);
  EXPECT_EQ(duration_of(t, NOW), 2);
}

TEST(systemd_timers, a_stopped_timer_is_disabled_and_has_no_next_run) {
  const auto timers = parsed();
  const timer &t = timers[1];
  EXPECT_EQ(title_of(t), "fstrim");
  EXPECT_TRUE(is_enabled(t));  // installed as enabled; it is the timer that is stopped
  EXPECT_EQ(status_name(status_of(t)), "disabled");
  EXPECT_EQ(t.next_elapse, 0);
  EXPECT_EQ(t.last_trigger, 0);
  EXPECT_EQ(duration_of(t, NOW), -1);
  EXPECT_EQ(t.working_directory, "/var/tmp");
}

TEST(systemd_timers, a_monotonic_transient_timer_whose_service_failed) {
  const auto timers = parsed();
  const timer &t = timers[2];
  EXPECT_TRUE(t.transient);
  EXPECT_TRUE(is_enabled(t));
  // 4d 17h 45min 59s on the monotonic clock, which reads 400000 s now.
  EXPECT_EQ(t.next_elapse, NOW + ((4LL * 24 + 17) * 3600 + 45 * 60 + 59) - MONO_NOW);
  EXPECT_EQ(status_name(status_of(t)), "failed");
  EXPECT_EQ(t.service_result, "exit-code");
  EXPECT_EQ(exit_code_of(t), 3);
  EXPECT_EQ(duration_of(t, NOW), 3);
}

TEST(systemd_timers, running_and_signals) {
  timer t;
  t.active_state = "active";
  t.service_active_state = "activating";
  t.exec_main_start = NOW - 30;
  EXPECT_EQ(status_name(status_of(t)), "running");
  EXPECT_EQ(duration_of(t, NOW), 30);
  // A running job reads running even when its timer has been stopped.
  t.active_state = "inactive";
  EXPECT_EQ(status_name(status_of(t)), "running");
  t.exec_main_code = 2;  // CLD_KILLED
  t.exec_main_status = 9;
  EXPECT_EQ(exit_code_of(t), -9);
  t.exec_main_code = 3;  // CLD_DUMPED
  t.exec_main_status = 11;
  EXPECT_EQ(exit_code_of(t), -11);
}

TEST(systemd_timers, status_names_round_trip) {
  for (const char *name : {"disabled", "ready", "running", "failed"}) {
    long long value = 0;
    ASSERT_TRUE(status_value(name, value)) << name;
    EXPECT_EQ(status_name(value), name);
  }
  long long value = 0;
  EXPECT_FALSE(status_value("queued", value));
}

TEST(systemd_timers, unreadable_values_throw_rather_than_read_as_never) {
  EXPECT_THROW(parse_timers("Id=a.timer\nLoadState=loaded\nLastTriggerUSec=yesterday\n", NOW, MONO_NOW), std::runtime_error);
  EXPECT_THROW(parse_timers("Id=a.timer\nLoadState=loaded\nNextElapseUSecMonotonic=soon\n", NOW, MONO_NOW), std::runtime_error);
  EXPECT_THROW(parse_timers("LoadState=loaded\n", NOW, MONO_NOW), std::runtime_error);
  auto timers = parse_timers("Id=a.timer\nLoadState=loaded\nActiveState=active\nUnit=a.service\n", NOW, MONO_NOW);
  EXPECT_THROW(attach_services(timers, "Id=a.service\nLoadState=loaded\nExecMainStatus=x\n"), std::runtime_error);
}

TEST(systemd_timers, a_timer_without_a_loaded_service_has_no_service_fields) {
  auto timers = parse_timers("Id=a.timer\nLoadState=loaded\nActiveState=active\nUnit=a.service\n", NOW, MONO_NOW);
  attach_services(timers, "Id=a.service\nLoadState=not-found\n");
  ASSERT_EQ(timers.size(), 1u);
  EXPECT_FALSE(timers[0].service_loaded);
  EXPECT_EQ(timers[0].application, "");
  EXPECT_EQ(status_name(status_of(timers[0])), "ready");
}

TEST(systemd_timers, an_aliased_timer_is_listed_once) {
  // list-unit-files names both logrotate.timer and its Alias=rotate.timer;
  // show answers each name with the same unit.
  const std::string block =
      "Id=logrotate.timer\nLoadState=loaded\nActiveState=active\nUnitFileState=enabled\nUnit=logrotate.service\n"
      "NextElapseUSecRealtime=Sun 2026-12-06 23:00:00 UTC\nNextElapseUSecMonotonic=0\nLastTriggerUSec=\n";
  const auto timers = parse_timers(block + "\n" + block, NOW, MONO_NOW);
  ASSERT_EQ(timers.size(), 1u);
  EXPECT_EQ(timers[0].unit, "logrotate.timer");
}

TEST(systemd_timers, a_service_that_failed_before_its_main_process_ran) {
  // An ExecStartPre= that failed: the main process never ran, so the exit
  // status reads 0, and only the failed state says the run did not succeed.
  auto timers = parse_timers("Id=b.timer\nLoadState=loaded\nActiveState=active\nUnit=b.service\n", NOW, MONO_NOW);
  attach_services(timers,
                  "Id=b.service\nLoadState=loaded\nActiveState=failed\nResult=exit-code\nExecMainCode=0\nExecMainStatus=0\n"
                  "ExecMainStartTimestamp=\nExecMainExitTimestamp=\n");
  ASSERT_EQ(timers.size(), 1u);
  EXPECT_EQ(exit_code_of(timers[0]), 0);
  EXPECT_EQ(timers[0].service_result, "exit-code");
  EXPECT_EQ(status_name(status_of(timers[0])), "failed");
}
