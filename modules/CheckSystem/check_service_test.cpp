// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_service.h"

#include <gtest/gtest.h>

#include <boost/optional.hpp>
#include <boost/regex.hpp>
#include <algorithm>
#include <cstddef>
#include <functional>
#include <list>
#include <memory>
#include <nsclient/nsclient_exception.hpp>
#include <sstream>
#include <string>
#include <vector>
#include <win/services_paging.hpp>
#include <win/winsvc.hpp>

// ============================================================================
// check_state_is_perfect tests
// ============================================================================

TEST(CheckServiceStateIsPerfect, BootStartRunningIsPerfect) {
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_RUNNING, SERVICE_BOOT_START, false));
}

TEST(CheckServiceStateIsPerfect, BootStartStoppedIsNotPerfect) {
  EXPECT_FALSE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_STOPPED, SERVICE_BOOT_START, false));
}

TEST(CheckServiceStateIsPerfect, SystemStartRunningIsPerfect) {
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_RUNNING, SERVICE_SYSTEM_START, false));
}

TEST(CheckServiceStateIsPerfect, SystemStartStoppedIsNotPerfect) {
  EXPECT_FALSE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_STOPPED, SERVICE_SYSTEM_START, false));
}

TEST(CheckServiceStateIsPerfect, AutoStartRunningIsPerfect) {
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_RUNNING, SERVICE_AUTO_START, false));
}

TEST(CheckServiceStateIsPerfect, AutoStartStoppedIsNotPerfect) {
  EXPECT_FALSE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_STOPPED, SERVICE_AUTO_START, false));
}

TEST(CheckServiceStateIsPerfect, AutoStartWithTriggerAlwaysPerfect) {
  // Trigger services are always considered perfect for auto-start
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_STOPPED, SERVICE_AUTO_START, true));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_RUNNING, SERVICE_AUTO_START, true));
}

TEST(CheckServiceStateIsPerfect, DemandStartAlwaysPerfect) {
  // Demand-start services are always perfect regardless of state
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_STOPPED, SERVICE_DEMAND_START, false));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_RUNNING, SERVICE_DEMAND_START, false));
}

TEST(CheckServiceStateIsPerfect, DisabledStoppedIsPerfect) {
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_STOPPED, SERVICE_DISABLED, false));
}

TEST(CheckServiceStateIsPerfect, DisabledRunningIsNotPerfect) {
  EXPECT_FALSE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_RUNNING, SERVICE_DISABLED, false));
}

TEST(CheckServiceStateIsPerfect, UnknownStartTypeIsNotPerfect) {
  // Unknown start type should return false
  EXPECT_FALSE(service_checks::check_svc_filter::check_state_is_perfect(SERVICE_RUNNING, 999, false));
}

// ============================================================================
// check_state_is_ok tests
// ============================================================================

TEST(CheckServiceStateIsOk, PerfectStateIsAlsoOk) {
  // If state is perfect, it should also be ok
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_RUNNING, SERVICE_BOOT_START, false, false, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_RUNNING, SERVICE_SYSTEM_START, false, false, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_RUNNING, SERVICE_AUTO_START, false, false, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_DEMAND_START, false, false, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_DISABLED, false, false, 0));
}

TEST(CheckServiceStateIsOk, StartPendingIsOkForAutoServices) {
  // Services that are starting are considered ok for boot/system/auto start types
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_START_PENDING, SERVICE_BOOT_START, false, false, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_START_PENDING, SERVICE_SYSTEM_START, false, false, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_START_PENDING, SERVICE_AUTO_START, false, false, 0));
}

TEST(CheckServiceStateIsOk, StartPendingNotOkForDemandStart) {
  // Start pending for demand-start should still be ok (demand start is always perfect)
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_START_PENDING, SERVICE_DEMAND_START, false, false, 0));
}

TEST(CheckServiceStateIsOk, DelayedServiceIsOk) {
  // Delayed services are ok even if stopped for auto-start types
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_AUTO_START, true, false, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_BOOT_START, true, false, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_SYSTEM_START, true, false, 0));
}

TEST(CheckServiceStateIsOk, TriggerServiceIsOk) {
  // Trigger services are ok even if stopped for auto-start types
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_AUTO_START, false, true, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_BOOT_START, false, true, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_SYSTEM_START, false, true, 0));
}

TEST(CheckServiceStateIsOk, StoppedWithZeroExitCodeIsOk) {
  // Stopped services with exit code 0 are ok for auto-start types
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_AUTO_START, false, false, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_BOOT_START, false, false, 0));
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_SYSTEM_START, false, false, 0));
}

TEST(CheckServiceStateIsOk, StoppedWithNonZeroExitCodeIsNotOk) {
  // Stopped services with non-zero exit code are not ok (unless delayed/trigger)
  // Note: check_state_is_ok first checks delayed/trigger, then exit_code=0, then falls through to perfect
  // For auto-start, stopped is not perfect unless trigger=true
  EXPECT_FALSE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_AUTO_START, false, false, 1));
  EXPECT_FALSE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_BOOT_START, false, false, 1));
}

// ============================================================================
// is_problem (the services.problems diagnostics table)
// ============================================================================

TEST(CheckServiceIsProblem, WhatTheDefaultCriticalFlags) {
  using service_checks::check_svc_filter::is_problem;
  // An automatic service that crashed: the acme-sync case.
  EXPECT_TRUE(is_problem(SERVICE_STOPPED, SERVICE_AUTO_START, false, false, ERROR_PROCESS_ABORTED));
  EXPECT_TRUE(is_problem(SERVICE_STOPPED, SERVICE_AUTO_START, false, false, ERROR_SERVICE_NEVER_STARTED));
  EXPECT_TRUE(is_problem(SERVICE_RUNNING, SERVICE_DISABLED, false, false, 0));
  EXPECT_TRUE(is_problem(SERVICE_PAUSED, SERVICE_AUTO_START, false, false, 0));
}

TEST(CheckServiceIsProblem, AnyServiceThatStoppedOnAnError) {
  using service_checks::check_svc_filter::is_problem;
  EXPECT_TRUE(is_problem(SERVICE_STOPPED, SERVICE_DEMAND_START, false, false, ERROR_PROCESS_ABORTED));
  EXPECT_TRUE(is_problem(SERVICE_STOPPED, SERVICE_AUTO_START, true, false, 50));
  EXPECT_TRUE(is_problem(SERVICE_STOPPED, SERVICE_AUTO_START, false, true, ERROR_SERVICE_SPECIFIC_ERROR));
}

TEST(CheckServiceIsProblem, NotWhatAHealthyMachineLooksLike) {
  using service_checks::check_svc_filter::is_problem;
  EXPECT_FALSE(is_problem(SERVICE_RUNNING, SERVICE_AUTO_START, false, false, 0));
  EXPECT_FALSE(is_problem(SERVICE_START_PENDING, SERVICE_AUTO_START, false, false, 0));
  // Stopped cleanly, whatever the start type.
  EXPECT_FALSE(is_problem(SERVICE_STOPPED, SERVICE_AUTO_START, false, false, 0));
  EXPECT_FALSE(is_problem(SERVICE_STOPPED, SERVICE_DISABLED, false, false, ERROR_SERVICE_NEVER_STARTED));
  // A demand-start service nobody needed yet, and a delayed one not started yet.
  EXPECT_FALSE(is_problem(SERVICE_STOPPED, SERVICE_DEMAND_START, false, false, ERROR_SERVICE_NEVER_STARTED));
  EXPECT_FALSE(is_problem(SERVICE_STOPPED, SERVICE_AUTO_START, true, false, ERROR_SERVICE_NEVER_STARTED));
  EXPECT_FALSE(is_problem(SERVICE_STOPPED, SERVICE_AUTO_START, false, true, 0));
}

TEST(CheckServiceIsProblem, UnreadableConfigurationIsJudgedOnStatus) {
  using service_checks::check_svc_filter::is_problem;
  const DWORD unknown = win_list_services::start_type_unknown;
  EXPECT_FALSE(is_problem(SERVICE_STOPPED, unknown, false, false, ERROR_SERVICE_NEVER_STARTED));
  EXPECT_FALSE(is_problem(SERVICE_STOPPED, unknown, false, false, 0));
  EXPECT_TRUE(is_problem(SERVICE_STOPPED, unknown, false, false, ERROR_PROCESS_ABORTED));
}

// enum_services keeps a service it cannot open with start_type_unknown; the
// default check_service thresholds must not turn that into a critical.
TEST(CheckServiceStateIsOk, UnreadableConfigurationIsJudgedOnStatus) {
  using service_checks::check_svc_filter::check_state_is_ok;
  using service_checks::check_svc_filter::check_state_is_perfect;
  const DWORD unknown = win_list_services::start_type_unknown;
  EXPECT_TRUE(check_state_is_ok(SERVICE_RUNNING, unknown, false, false, 0));
  EXPECT_TRUE(check_state_is_ok(SERVICE_STOPPED, unknown, false, false, ERROR_SERVICE_NEVER_STARTED));
  EXPECT_FALSE(check_state_is_ok(SERVICE_STOPPED, unknown, false, false, ERROR_PROCESS_ABORTED));
  EXPECT_TRUE(check_state_is_perfect(SERVICE_RUNNING, unknown, false));
  EXPECT_TRUE(check_state_is_perfect(SERVICE_STOPPED, unknown, false));
  EXPECT_FALSE(check_state_is_perfect(SERVICE_START_PENDING, unknown, false));
}

TEST(CheckServiceIsProblem, BinaryPathLosesItsArguments) {
  using service_checks::check_svc_filter::binary_of;
  EXPECT_EQ(binary_of("\"C:\\Program Files\\Acme\\acme-sync.exe\""), "C:\\Program Files\\Acme\\acme-sync.exe");
  EXPECT_EQ(binary_of("\"C:\\Program Files\\Acme\\acme-sync.exe\" --password=hunter2"), "C:\\Program Files\\Acme\\acme-sync.exe");
  EXPECT_EQ(binary_of("C:\\Windows\\system32\\svchost.exe -k netsvcs -p"), "C:\\Windows\\system32\\svchost.exe");
  // The unquoted service path: spaces inside, then arguments.
  EXPECT_EQ(binary_of("C:\\Program Files\\Vendor App\\agent.EXE /token secret"), "C:\\Program Files\\Vendor App\\agent.EXE");
  EXPECT_EQ(binary_of("C:\\tools\\a.exe.config.exe"), "C:\\tools\\a.exe.config.exe");
  EXPECT_EQ(binary_of("\\SystemRoot\\System32\\drivers\\acpi.sys"), "\\SystemRoot\\System32\\drivers\\acpi.sys");
  EXPECT_EQ(binary_of("system32\\DRIVERS\\foo.sys extra"), "system32\\DRIVERS\\foo.sys");
  EXPECT_EQ(binary_of(""), "");
  EXPECT_EQ(binary_of("\"unterminated"), "unterminated");
}

TEST(CheckServiceIsProblem, ProblemRow) {
  win_list_services::service_info info("acme-sync", "Acme catalogue sync");
  info.state = SERVICE_STOPPED;
  info.exit_code = ERROR_PROCESS_ABORTED;
  info.binary_path = "\"C:\\Program Files\\Acme\\acme-sync.exe\" --verbose";
  info.account = "LocalSystem";
  const service_tables::service_row row = service_checks::check_svc_filter::to_problem_row(info, 0);
  EXPECT_EQ(row.name, "acme-sync");
  EXPECT_EQ(row.state, "stopped");
  EXPECT_TRUE(row.has_exit_code);
  EXPECT_EQ(row.exit_code, ERROR_PROCESS_ABORTED);
  EXPECT_EQ(row.binary_path, "C:\\Program Files\\Acme\\acme-sync.exe");
  EXPECT_EQ(row.account, "LocalSystem");
  EXPECT_EQ(row.started, 0);
  EXPECT_FALSE(row.has_restart_count);

  // A service-specific error reports the service's own code.
  info.exit_code = ERROR_SERVICE_SPECIFIC_ERROR;
  info.service_exit_code = 42;
  EXPECT_EQ(service_checks::check_svc_filter::to_problem_row(info, 1700000000).exit_code, 42);
  EXPECT_EQ(service_checks::check_svc_filter::to_problem_row(info, 1700000000).started, 1700000000);
}

TEST(CheckServiceStateIsOk, DelayedNotOkForDemandStart) {
  // Delayed flag doesn't help demand-start services (but demand start is always perfect anyway)
  EXPECT_TRUE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOPPED, SERVICE_DEMAND_START, true, false, 0));
}

TEST(CheckServiceStateIsOk, DisabledRunningIsNotOk) {
  // Disabled service that is running is not ok
  EXPECT_FALSE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_RUNNING, SERVICE_DISABLED, false, false, 0));
}

TEST(CheckServiceStateIsOk, PausedStateIsNotOk) {
  // Paused services are not ok for auto-start
  EXPECT_FALSE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_PAUSED, SERVICE_AUTO_START, false, false, 0));
}

TEST(CheckServiceStateIsOk, StopPendingIsNotOk) {
  // Stop pending services are not ok for auto-start
  EXPECT_FALSE(service_checks::check_svc_filter::check_state_is_ok(SERVICE_STOP_PENDING, SERVICE_AUTO_START, false, false, 0));
}

// ============================================================================
// service_info struct tests (via win_list_services)
// ============================================================================

TEST(ServiceInfo, Construction) {
  win_list_services::service_info info("TestService", "Test Service Display Name");
  EXPECT_EQ(info.get_name(), "TestService");
  EXPECT_EQ(info.get_desc(), "Test Service Display Name");
  EXPECT_EQ(info.pid, DWORD{0});
  EXPECT_EQ(info.state, DWORD{0});
  EXPECT_EQ(info.start_type, DWORD{0});
  EXPECT_FALSE(info.delayed);
  EXPECT_EQ(info.triggers, DWORD{0});
  EXPECT_EQ(info.exit_code, DWORD{0});
}

TEST(ServiceInfo, CopyConstruction) {
  win_list_services::service_info info("Svc", "Service");
  info.pid = 1234;
  info.state = SERVICE_RUNNING;
  info.start_type = SERVICE_AUTO_START;
  info.delayed = true;
  info.triggers = 2;
  info.exit_code = 0;

  win_list_services::service_info copy(info);
  EXPECT_EQ(copy.get_name(), "Svc");
  EXPECT_EQ(copy.pid, DWORD{1234});
  EXPECT_EQ(copy.state, DWORD{SERVICE_RUNNING});
  EXPECT_EQ(copy.start_type, DWORD{SERVICE_AUTO_START});
  EXPECT_TRUE(copy.delayed);
  EXPECT_EQ(copy.triggers, DWORD{2});
}

TEST(ServiceInfo, GetStateString) {
  win_list_services::service_info info("Svc", "Service");

  info.state = SERVICE_RUNNING;
  EXPECT_EQ(info.get_state_s(), "running");

  info.state = SERVICE_STOPPED;
  EXPECT_EQ(info.get_state_s(), "stopped");

  info.state = SERVICE_START_PENDING;
  EXPECT_EQ(info.get_state_s(), "starting");

  info.state = SERVICE_STOP_PENDING;
  EXPECT_EQ(info.get_state_s(), "stopping");

  info.state = SERVICE_PAUSED;
  EXPECT_EQ(info.get_state_s(), "paused");

  info.state = SERVICE_PAUSE_PENDING;
  EXPECT_EQ(info.get_state_s(), "pausing");

  info.state = SERVICE_CONTINUE_PENDING;
  EXPECT_EQ(info.get_state_s(), "continuing");

  info.state = 999;
  EXPECT_EQ(info.get_state_s(), "unknown");
}

TEST(ServiceInfo, GetLegacyStateString) {
  win_list_services::service_info info("Svc", "Service");

  info.state = SERVICE_RUNNING;
  EXPECT_EQ(info.get_legacy_state_s(), "Started");

  info.state = SERVICE_STOPPED;
  EXPECT_EQ(info.get_legacy_state_s(), "Stopped");
}

TEST(ServiceInfo, GetStartTypeString) {
  win_list_services::service_info info("Svc", "Service");

  info.start_type = SERVICE_AUTO_START;
  info.delayed = false;
  info.triggers = 0;
  EXPECT_EQ(info.get_start_type_s(), "auto");

  info.triggers = 1;
  EXPECT_EQ(info.get_start_type_s(), "auto_trigger");

  info.delayed = true;
  info.triggers = 0;
  EXPECT_EQ(info.get_start_type_s(), "delayed");

  info.triggers = 1;
  EXPECT_EQ(info.get_start_type_s(), "delayed_trigger");

  info.delayed = false;
  info.triggers = 0;
  info.start_type = SERVICE_DEMAND_START;
  EXPECT_EQ(info.get_start_type_s(), "demand");

  info.start_type = SERVICE_DISABLED;
  EXPECT_EQ(info.get_start_type_s(), "disabled");

  info.start_type = SERVICE_BOOT_START;
  EXPECT_EQ(info.get_start_type_s(), "boot");

  info.start_type = SERVICE_SYSTEM_START;
  EXPECT_EQ(info.get_start_type_s(), "system");
}

TEST(ServiceInfo, GetStartTypeStringDelayedOnlyHonoredForAutoStart) {
  // Regression for #362: the SERVICE_DELAYED_AUTO_START_INFO flag is only
  // meaningful for SERVICE_AUTO_START. For other start types, the value
  // returned by QueryServiceConfig2 is undefined and must not change the
  // rendered start_type (otherwise a "Manual" service can be reported as
  // "delayed").
  win_list_services::service_info info("Svc", "Service");
  info.delayed = true;
  info.triggers = 0;

  info.start_type = SERVICE_DEMAND_START;
  EXPECT_EQ(info.get_start_type_s(), "demand");

  info.start_type = SERVICE_BOOT_START;
  EXPECT_EQ(info.get_start_type_s(), "boot");

  info.start_type = SERVICE_SYSTEM_START;
  EXPECT_EQ(info.get_start_type_s(), "system");

  info.start_type = SERVICE_DISABLED;
  EXPECT_EQ(info.get_start_type_s(), "disabled");

  // delayed=true combined with a trigger must also not promote a non-auto
  // start type to "delayed_trigger".
  info.triggers = 1;

  info.start_type = SERVICE_DEMAND_START;
  EXPECT_EQ(info.get_start_type_s(), "demand");

  info.start_type = SERVICE_BOOT_START;
  EXPECT_EQ(info.get_start_type_s(), "boot");

  info.start_type = SERVICE_SYSTEM_START;
  EXPECT_EQ(info.get_start_type_s(), "system");

  info.start_type = SERVICE_DISABLED;
  EXPECT_EQ(info.get_start_type_s(), "disabled");
}

TEST(ServiceInfo, ParseState) {
  EXPECT_EQ(win_list_services::service_info::parse_state("running"), SERVICE_RUNNING);
  EXPECT_EQ(win_list_services::service_info::parse_state("started"), SERVICE_RUNNING);
  EXPECT_EQ(win_list_services::service_info::parse_state("stopped"), SERVICE_STOPPED);
  EXPECT_EQ(win_list_services::service_info::parse_state("starting"), SERVICE_START_PENDING);
  EXPECT_EQ(win_list_services::service_info::parse_state("stopping"), SERVICE_STOP_PENDING);
  EXPECT_EQ(win_list_services::service_info::parse_state("paused"), SERVICE_PAUSED);
  EXPECT_EQ(win_list_services::service_info::parse_state("pausing"), SERVICE_PAUSE_PENDING);
  EXPECT_EQ(win_list_services::service_info::parse_state("continuing"), SERVICE_CONTINUE_PENDING);
}

TEST(ServiceInfo, ParseStateInvalidThrows) { EXPECT_THROW(win_list_services::service_info::parse_state("invalid"), nsclient::nsclient_exception); }

TEST(ServiceInfo, ParseStartType) {
  EXPECT_EQ(win_list_services::service_info::parse_start_type("auto"), SERVICE_AUTO_START);
  EXPECT_EQ(win_list_services::service_info::parse_start_type("boot"), SERVICE_BOOT_START);
  EXPECT_EQ(win_list_services::service_info::parse_start_type("demand"), SERVICE_DEMAND_START);
  EXPECT_EQ(win_list_services::service_info::parse_start_type("disabled"), SERVICE_DISABLED);
  EXPECT_EQ(win_list_services::service_info::parse_start_type("system"), SERVICE_SYSTEM_START);
}

TEST(ServiceInfo, ParseStartTypeInvalidThrows) { EXPECT_THROW(win_list_services::service_info::parse_start_type("invalid"), nsclient::nsclient_exception); }

TEST(ServiceInfo, GetDelayed) {
  win_list_services::service_info info("Svc", "Service");
  info.delayed = false;
  EXPECT_EQ(info.get_delayed(), 0);
  info.delayed = true;
  EXPECT_EQ(info.get_delayed(), 1);
}

TEST(ServiceInfo, GetIsTrigger) {
  win_list_services::service_info info("Svc", "Service");
  info.triggers = 0;
  EXPECT_EQ(info.get_is_trigger(), 0);
  info.triggers = 1;
  EXPECT_EQ(info.get_is_trigger(), 1);
  info.triggers = 5;
  EXPECT_EQ(info.get_is_trigger(), 1);
}

TEST(ServiceInfo, ShowFormat) {
  win_list_services::service_info info("TestSvc", "Test Service");
  info.state = SERVICE_RUNNING;
  info.start_type = SERVICE_AUTO_START;
  info.delayed = false;
  info.triggers = 0;
  info.exit_code = 0;

  std::string s = info.show();
  EXPECT_NE(s.find("TestSvc"), std::string::npos);
  EXPECT_NE(s.find("Test Service"), std::string::npos);
  EXPECT_NE(s.find("running"), std::string::npos);
  EXPECT_NE(s.find("auto"), std::string::npos);
}

// ============================================================================
// parse_service_type and parse_service_state tests
// ============================================================================

TEST(ParseServiceType, SingleTypes) {
  EXPECT_EQ(win_list_services::parse_service_type("service"), DWORD{SERVICE_WIN32});
  EXPECT_EQ(win_list_services::parse_service_type("svc"), DWORD{SERVICE_WIN32});
  EXPECT_EQ(win_list_services::parse_service_type("driver"), DWORD{SERVICE_DRIVER});
  EXPECT_EQ(win_list_services::parse_service_type("drv"), DWORD{SERVICE_DRIVER});
}

TEST(ParseServiceType, CombinedTypes) {
  DWORD result = win_list_services::parse_service_type("service,driver");
  EXPECT_TRUE(result & SERVICE_WIN32);
  EXPECT_TRUE(result & SERVICE_DRIVER);
}

TEST(ParseServiceType, InvalidTypeThrows) { EXPECT_THROW(win_list_services::parse_service_type("invalid"), nsclient::nsclient_exception); }

TEST(ParseServiceState, AllStates) {
  EXPECT_EQ(win_list_services::parse_service_state("all"), DWORD{SERVICE_STATE_ALL});
  EXPECT_EQ(win_list_services::parse_service_state("active"), DWORD{SERVICE_ACTIVE});
  EXPECT_EQ(win_list_services::parse_service_state("inactive"), DWORD{SERVICE_INACTIVE});
}

TEST(ParseServiceState, InvalidStateThrows) { EXPECT_THROW(win_list_services::parse_service_state("invalid"), nsclient::nsclient_exception); }

// ============================================================================
// get_service_classification tests
// ============================================================================

TEST(ServiceClassification, EssentialServices) {
  win_list_services::init();
  EXPECT_EQ(win_list_services::get_service_classification("EventLog"), "essential");
  EXPECT_EQ(win_list_services::get_service_classification("RpcSs"), "essential");
  EXPECT_EQ(win_list_services::get_service_classification("Winmgmt"), "essential");
}

TEST(ServiceClassification, SystemServices) {
  win_list_services::init();
  EXPECT_EQ(win_list_services::get_service_classification("DcomLaunch"), "system");
  EXPECT_EQ(win_list_services::get_service_classification("Power"), "system");
}

TEST(ServiceClassification, IgnoredServices) {
  win_list_services::init();
  EXPECT_EQ(win_list_services::get_service_classification("VSS"), "ignored");
  EXPECT_EQ(win_list_services::get_service_classification("msiserver"), "ignored");
}

TEST(ServiceClassification, UnknownServiceIsCustom) {
  win_list_services::init();
  EXPECT_EQ(win_list_services::get_service_classification("MyCustomService"), "custom");
}

// ============================================================================
// enumerate_paged_services state-machine tests
//
// These exercise the paging loop extracted from enum_services so the
// regression behind #703 / #229 — treating bulk-call ERROR_MORE_DATA as a
// hard failure instead of paging through it — is locked down without
// needing a live SCM. The fetcher is a scripted sequence of probe / bulk
// outcomes.
// ============================================================================

namespace {

// One scripted step: what the next call to fetch should return. probe and
// bulk steps are interleaved in the same script — the harness consumes
// them in order so the test reads top-to-bottom like the real SCM dance.
struct fetch_step {
  bool success;
  DWORD last_error;
  DWORD bytes_needed;
  DWORD count;
  // For bulk steps only: the resume handle the SCM hands back. The probe
  // call doesn't update the handle in real life, so probe steps leave
  // this at 0 and the harness ignores it.
  DWORD next_handle;
};

// State recorded across calls into the fetch lambda. Kept separate from
// the lambda itself so tests can introspect it after enumerate returns.
//
// Note: was_probe uses char rather than bool to avoid the
// vector<bool>::reference proxy when reading entries back out.
struct fetch_state {
  std::vector<fetch_step> steps;
  std::size_t cursor = 0;

  std::vector<DWORD> handles_seen;     // resume handle as seen at the start of every call
  std::vector<char> was_probe;         // 1 if buf==nullptr on that call, 0 otherwise
  std::vector<DWORD> buf_sizes_seen;   // buf_size argument
  std::vector<DWORD> last_set_handle;  // resume handle as it left the call
};

// Builds the fetch lambda for `state`. The lambda captures by reference so
// every recorded call mutates `state` in place.
inline auto make_fetcher(fetch_state &state) {
  return [&state](LPBYTE buf, DWORD buf_size, DWORD &handle) -> win_list_services::detail::enum_page_status {
    const bool is_probe = (buf == nullptr);
    state.handles_seen.push_back(handle);
    state.was_probe.push_back(is_probe ? 1 : 0);
    state.buf_sizes_seen.push_back(buf_size);

    if (state.cursor >= state.steps.size()) {
      // Out of script — fail loudly with an unexpected error so a runaway
      // loop surfaces as a thrown exception rather than an infinite loop.
      state.last_set_handle.push_back(handle);
      win_list_services::detail::enum_page_status r;
      r.success = false;
      r.last_error = ERROR_GEN_FAILURE;
      r.bytes_needed = 0;
      r.count = 0;
      return r;
    }
    const fetch_step s = state.steps[state.cursor++];
    if (!is_probe) {
      // Bulk step: emulate the SCM advancing (or resetting) the handle.
      handle = s.next_handle;
    }
    state.last_set_handle.push_back(handle);
    win_list_services::detail::enum_page_status r;
    r.success = s.success;
    r.last_error = s.last_error;
    r.bytes_needed = s.bytes_needed;
    r.count = s.count;
    return r;
  };
}

inline auto make_recorder(std::vector<DWORD> &counts) {
  return [&counts](const BYTE * /*page*/, DWORD count) { counts.push_back(count); };
}

}  // namespace

TEST(EnumeratePagedServices, ProbeSucceedsImmediately_NoBulk_NoProcess) {
  // Empty SCM: probe call succeeds with no bytes_needed, no bulk follow-up.
  fetch_state fetch;
  fetch.steps = {{true, 0, 0, 0, 0}};
  std::vector<DWORD> counts;

  win_list_services::detail::enumerate_paged_services(make_fetcher(fetch), make_recorder(counts));

  EXPECT_EQ(fetch.cursor, static_cast<std::size_t>(1));
  ASSERT_EQ(fetch.was_probe.size(), static_cast<std::size_t>(1));
  EXPECT_EQ(fetch.was_probe[0], 1);
  EXPECT_TRUE(counts.empty());
}

TEST(EnumeratePagedServices, ProbeMoreData_BulkSuccess_OneBatch) {
  // The standard happy path: probe says ERROR_MORE_DATA with a sized
  // hint, bulk fills the buffer and returns success.
  fetch_state fetch;
  fetch.steps = {
      {false, ERROR_MORE_DATA, 128, 0, 0},  // probe
      {true, 0, 128, 5, 0},                 // bulk (resume handle reset)
  };
  std::vector<DWORD> counts;

  win_list_services::detail::enumerate_paged_services(make_fetcher(fetch), make_recorder(counts));

  EXPECT_EQ(fetch.cursor, static_cast<std::size_t>(2));
  ASSERT_EQ(fetch.was_probe.size(), static_cast<std::size_t>(2));
  EXPECT_EQ(fetch.was_probe[0], 1);
  EXPECT_EQ(fetch.was_probe[1], 0);
  EXPECT_EQ(fetch.buf_sizes_seen[0], static_cast<DWORD>(0));
  EXPECT_EQ(fetch.buf_sizes_seen[1], static_cast<DWORD>(128));
  ASSERT_EQ(counts.size(), static_cast<std::size_t>(1));
  EXPECT_EQ(counts[0], static_cast<DWORD>(5));
}

TEST(EnumeratePagedServices, BulkMoreData_LoopsToNextPage) {
  // Regression for #703 / #229: when bulk returns ERROR_MORE_DATA the old
  // code threw; the new code must process the partial batch and loop.
  fetch_state fetch;
  fetch.steps = {
      {false, ERROR_MORE_DATA, 128, 0, 0},   // page 1 probe
      {false, ERROR_MORE_DATA, 128, 4, 42},  // page 1 bulk: more data, advances handle to 42
      {false, ERROR_MORE_DATA, 64, 0, 0},    // page 2 probe (handle stays at 42)
      {true, 0, 64, 3, 0},                   // page 2 bulk: done, handle reset
  };
  std::vector<DWORD> counts;

  win_list_services::detail::enumerate_paged_services(make_fetcher(fetch), make_recorder(counts));

  EXPECT_EQ(fetch.cursor, static_cast<std::size_t>(4));
  ASSERT_EQ(counts.size(), static_cast<std::size_t>(2));
  EXPECT_EQ(counts[0], static_cast<DWORD>(4));
  EXPECT_EQ(counts[1], static_cast<DWORD>(3));
  // The probe for page 2 must see the handle the bulk for page 1 wrote.
  ASSERT_GE(fetch.handles_seen.size(), static_cast<std::size_t>(3));
  EXPECT_EQ(fetch.handles_seen[2], static_cast<DWORD>(42));
}

TEST(EnumeratePagedServices, ProbeBytesZeroWithMoreData_StopsCleanly) {
  // Defensive break: ERROR_MORE_DATA but bytes_needed=0 must not loop
  // forever and must not call bulk.
  fetch_state fetch;
  fetch.steps = {{false, ERROR_MORE_DATA, 0, 0, 0}};
  std::vector<DWORD> counts;

  win_list_services::detail::enumerate_paged_services(make_fetcher(fetch), make_recorder(counts));

  EXPECT_EQ(fetch.cursor, static_cast<std::size_t>(1));
  EXPECT_TRUE(counts.empty());
}

TEST(EnumeratePagedServices, ProbeNonMoreDataErrorThrows) {
  fetch_state fetch;
  fetch.steps = {{false, ERROR_ACCESS_DENIED, 0, 0, 0}};
  std::vector<DWORD> counts;

  EXPECT_THROW(win_list_services::detail::enumerate_paged_services(make_fetcher(fetch), make_recorder(counts)), nsclient::nsclient_exception);
  EXPECT_TRUE(counts.empty());
}

TEST(EnumeratePagedServices, BulkNonMoreDataErrorThrows) {
  // RPC_X_BAD_STUB_DATA == 0x6f7 — the exact failure mode reported in #703.
  const DWORD kRpcBadStubData = 0x6f7;
  fetch_state fetch;
  fetch.steps = {
      {false, ERROR_MORE_DATA, 256, 0, 0},
      {false, kRpcBadStubData, 256, 0, 0},
  };
  std::vector<DWORD> counts;

  EXPECT_THROW(win_list_services::detail::enumerate_paged_services(make_fetcher(fetch), make_recorder(counts)), nsclient::nsclient_exception);
  EXPECT_TRUE(counts.empty());
}

TEST(EnumeratePagedServices, ManyPagesAllProcessedInOrder) {
  // Three-page run: bulk hits ERROR_MORE_DATA twice then succeeds. The
  // process callback must see counts {7, 5, 2} in order.
  fetch_state fetch;
  fetch.steps = {
      {false, ERROR_MORE_DATA, 1024, 0, 0},   {false, ERROR_MORE_DATA, 1024, 7, 100}, {false, ERROR_MORE_DATA, 1024, 0, 100},
      {false, ERROR_MORE_DATA, 1024, 5, 200}, {false, ERROR_MORE_DATA, 512, 0, 200},  {true, 0, 512, 2, 0},
  };
  std::vector<DWORD> counts;

  win_list_services::detail::enumerate_paged_services(make_fetcher(fetch), make_recorder(counts));

  ASSERT_EQ(counts.size(), static_cast<std::size_t>(3));
  EXPECT_EQ(counts[0], static_cast<DWORD>(7));
  EXPECT_EQ(counts[1], static_cast<DWORD>(5));
  EXPECT_EQ(counts[2], static_cast<DWORD>(2));
}

namespace {

// A fake SCM holding `total` services of `entry` bytes each, which - like
// EnumServicesStatusEx - refuses a buffer over 256 KB with
// RPC_X_BAD_STUB_DATA (0x6f7) and otherwise hands back as many entries as
// fit, advancing the resume handle.
struct capped_scm {
  static constexpr DWORD kRpcBadStubData = 0x6f7;
  DWORD total;
  DWORD entry;
  std::vector<DWORD> bulk_sizes;

  win_list_services::detail::enum_page_status operator()(LPBYTE buf, DWORD buf_size, DWORD &handle) {
    const DWORD remaining = total - handle;
    win_list_services::detail::enum_page_status r{false, ERROR_MORE_DATA, remaining * entry, 0};
    if (buf == nullptr) {
      if (remaining == 0) r.success = true;
      return r;
    }
    bulk_sizes.push_back(buf_size);
    if (buf_size > 256 * 1024) {
      r.last_error = kRpcBadStubData;
      return r;
    }
    r.count = (std::min)(remaining, buf_size / entry);
    handle += r.count;
    r.bytes_needed = (total - handle) * entry;
    if (handle == total) {
      r.success = true;
      handle = 0;
    }
    return r;
  }
};

}  // namespace

TEST(EnumeratePagedServices, LargeServiceListIsPagedUnderTheBufferLimit) {
  // #703: the probe asked for ~1 MB and the bulk call was handed all of it,
  // which EnumServicesStatusEx refuses with 0x6f7. Every request must stay
  // within 256 KB and the pages must add up to every service.
  capped_scm scm{2000, 512, {}};
  std::vector<DWORD> counts;

  win_list_services::detail::enumerate_paged_services(std::ref(scm), make_recorder(counts));

  ASSERT_FALSE(scm.bulk_sizes.empty());
  for (const DWORD size : scm.bulk_sizes) EXPECT_LE(size, win_list_services::detail::max_enum_buffer);
  EXPECT_GT(counts.size(), static_cast<std::size_t>(1));
  DWORD seen = 0;
  for (const DWORD c : counts) seen += c;
  EXPECT_EQ(seen, static_cast<DWORD>(2000));
}

TEST(EnumeratePagedServices, SmallServiceListAsksForWhatItNeeds) {
  // The cap is an upper bound only: a small list is still fetched in one
  // request sized by the probe.
  capped_scm scm{10, 512, {}};
  std::vector<DWORD> counts;

  win_list_services::detail::enumerate_paged_services(std::ref(scm), make_recorder(counts));

  ASSERT_EQ(scm.bulk_sizes.size(), static_cast<std::size_t>(1));
  EXPECT_EQ(scm.bulk_sizes[0], static_cast<DWORD>(10 * 512));
  ASSERT_EQ(counts.size(), static_cast<std::size_t>(1));
  EXPECT_EQ(counts[0], static_cast<DWORD>(10));
}

TEST(EnumeratePagedServices, EmptyPageWithMoreDataThrowsInsteadOfLooping) {
  fetch_state fetch;
  fetch.steps = {
      {false, ERROR_MORE_DATA, 128, 0, 0},
      {false, ERROR_MORE_DATA, 128, 0, 0},
  };
  std::vector<DWORD> counts;

  EXPECT_THROW(win_list_services::detail::enumerate_paged_services(make_fetcher(fetch), make_recorder(counts)), nsclient::nsclient_exception);
  EXPECT_TRUE(counts.empty());
}

// ============================================================================
// Empty result set (#1499)
// ============================================================================

// When nothing matched the filter, modern_filter::match_post() force-evaluates
// the warn/crit expressions with no object bound to the context so that mixed
// expressions such as `state = 'stopped' or count = 0` still get a verdict. The
// default warn/crit of check_service are `not state_is_perfect()` /
// `not state_is_ok()`, and those read the service straight off the context: with
// no object that dereferenced an empty optional, resurrected a freed shared_ptr
// control block and corrupted the heap, killing the whole agent on any filter
// that happened to match no service.

TEST(CheckServiceEmptyResult, StateIsOkWithoutObjectIsUnsureFalse) {
  const auto context = std::make_shared<service_checks::check_svc_filter::filter_obj_handler>();
  const parsers::where::node_type result = service_checks::check_svc_filter::state_is_ok(parsers::where::type_bool, context, parsers::where::node_type());

  ASSERT_TRUE(static_cast<bool>(result));
  const parsers::where::value_container value = result->get_value(context, parsers::where::type_int);
  EXPECT_FALSE(value.is_true());
  // Unsure, so the engine knows the verdict did not rest on a real service.
  EXPECT_TRUE(value.is_unsure);
}

TEST(CheckServiceEmptyResult, StateIsPerfectWithoutObjectIsUnsureFalse) {
  const auto context = std::make_shared<service_checks::check_svc_filter::filter_obj_handler>();
  const parsers::where::node_type result = service_checks::check_svc_filter::state_is_perfect(parsers::where::type_bool, context, parsers::where::node_type());

  ASSERT_TRUE(static_cast<bool>(result));
  const parsers::where::value_container value = result->get_value(context, parsers::where::type_int);
  EXPECT_FALSE(value.is_true());
  EXPECT_TRUE(value.is_unsure);
}

TEST(CheckServiceEmptyResult, GetObjectWithoutObjectThrows) {
  // The last line of defence: the context reads its optional through value(),
  // so an accessor that forgets the has_object() guard throws — and every
  // evaluate() catches std::exception and reports it — instead of running into
  // undefined behaviour.
  service_checks::check_svc_filter::filter_obj_handler context;
  EXPECT_FALSE(context.has_object());
  EXPECT_THROW(context.get_object(), boost::bad_optional_access);
}

TEST(CheckServiceEmptyResult, FilterMatchingNoServiceReturnsUnknown) {
  // The reported reproduction: a filter which excludes every service. Runs the
  // real check against the live service database; "nosuchservice-1499" cannot
  // match, so the empty-state contract (UNKNOWN + "No services found") applies
  // regardless of what the host happens to be running.
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_service");
  request.add_arguments("filter=name = 'nosuchservice-1499'");

  PB::Commands::QueryResponseMessage::Response response;
  service_checks::check(request, &response);

  ASSERT_EQ(response.lines_size(), 1);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN) << response.lines(0).message();
  EXPECT_EQ(response.lines(0).message(), "UNKNOWN: No services found");
}

TEST(CheckServiceFetchOnly, ListsEveryServiceTheAccountCanEnumerate) {
  // The Checkmk <<<services>>> body. Run unelevated, some services refuse
  // SERVICE_QUERY_CONFIG; that used to fail the whole command, and Checkmk lost
  // the section. Every enumerable service must be listed either way.
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_service");
  request.add_arguments("fetch-only");

  PB::Commands::QueryResponseMessage::Response response;
  service_checks::check(request, &response);

  ASSERT_EQ(response.lines_size(), 1);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << response.lines(0).message();
  const std::string &body = response.lines(0).message();
  ASSERT_FALSE(body.empty());
  // `name state/start_type display name`, one per service.
  const boost::regex line_shape("^.+ [a-z]+/[a-z_]+ .+$");
  std::istringstream lines(body);
  for (std::string line; std::getline(lines, line);) EXPECT_TRUE(boost::regex_match(line, line_shape)) << line;
}

TEST(CheckServiceEmptyResult, NamedServiceExcludedByFilterReturnsUnknown) {
  // The other reported shape: the service is collected but the filter drops it.
  const std::vector<std::string> no_excludes;
  const std::list<win_list_services::service_info> all = win_list_services::enum_services(
      "", win_list_services::parse_service_type("service"), win_list_services::parse_service_state("all"), no_excludes);
  ASSERT_FALSE(all.empty());

  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_service");
  request.add_arguments("service=" + all.front().name);
  request.add_arguments("filter=name = 'nosuchservice-1499'");

  PB::Commands::QueryResponseMessage::Response response;
  service_checks::check(request, &response);

  ASSERT_EQ(response.lines_size(), 1);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN) << response.lines(0).message();
  EXPECT_EQ(response.lines(0).message(), "UNKNOWN: No services found");
}
