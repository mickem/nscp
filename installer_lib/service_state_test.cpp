// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "service_state.hpp"

#include <gtest/gtest.h>

using namespace installer::service_state;

namespace {
const unsigned long kRunning = 4;
const unsigned long kStartPending = 2;
const unsigned long kPaused = 7;
}  // namespace

// What a default install looks like: nothing to put back, started as before.
TEST(InstallerServiceState, AutomaticAndRunningIsLeftToThePackage) {
  const decision d = decide(kStartAuto, kRunning);
  EXPECT_EQ(0u, d.restore_start);
  EXPECT_FALSE(d.keep_stopped);
}

TEST(InstallerServiceState, ManualAndStoppedIsKept) {
  const decision d = decide(kStartManual, kStateStopped);
  EXPECT_EQ(kStartManual, d.restore_start);
  EXPECT_TRUE(d.keep_stopped);
}

// The two are independent: a manual service someone started is started again.
TEST(InstallerServiceState, ManualAndRunningIsStartedAgain) {
  const decision d = decide(kStartManual, kRunning);
  EXPECT_EQ(kStartManual, d.restore_start);
  EXPECT_FALSE(d.keep_stopped);
}

// A crashed or stopped automatic service is not started behind the operator's
// back, but its start type needs no restoring.
TEST(InstallerServiceState, AutomaticAndStoppedStaysStopped) {
  const decision d = decide(kStartAuto, kStateStopped);
  EXPECT_EQ(0u, d.restore_start);
  EXPECT_TRUE(d.keep_stopped);
}

TEST(InstallerServiceState, StoppingCountsAsStopped) { EXPECT_TRUE(decide(kStartAuto, kStateStopPending).keep_stopped); }

TEST(InstallerServiceState, StartingAndPausedCountAsRunning) {
  EXPECT_FALSE(decide(kStartAuto, kStartPending).keep_stopped);
  EXPECT_FALSE(decide(kStartAuto, kPaused).keep_stopped);
}

// Starting a disabled service fails, and a failed start fails the upgrade: so
// it is never started, even when it was running.
TEST(InstallerServiceState, DisabledIsNeverStarted) {
  const decision stopped = decide(kStartDisabled, kStateStopped);
  EXPECT_EQ(kStartDisabled, stopped.restore_start);
  EXPECT_TRUE(stopped.keep_stopped);
  const decision running = decide(kStartDisabled, kRunning);
  EXPECT_EQ(kStartDisabled, running.restore_start);
  EXPECT_TRUE(running.keep_stopped);
}

// Boot and system start are for drivers; not something to write back.
TEST(InstallerServiceState, DriverStartTypesAreNotRestored) {
  EXPECT_EQ(0u, decide(0, kRunning).restore_start);
  EXPECT_EQ(0u, decide(1, kRunning).restore_start);
}

TEST(InstallerServiceState, StartNames) {
  EXPECT_EQ("automatic", start_name(kStartAuto));
  EXPECT_EQ("manual", start_name(kStartManual));
  EXPECT_EQ("disabled", start_name(kStartDisabled));
  EXPECT_EQ("start type 9", start_name(9));
}

TEST(InstallerServiceState, ParsesWhatTheInstallerHandsOver) {
  unsigned long start = 0;
  std::wstring service;
  ASSERT_TRUE(parse_restore_data(L"3nscp", start, service));
  EXPECT_EQ(kStartManual, start);
  EXPECT_EQ(L"nscp", service);
  ASSERT_TRUE(parse_restore_data(L"4My Agent|2", start, service));
  EXPECT_EQ(kStartDisabled, start);
  EXPECT_EQ(L"My Agent|2", service);
}

// Anything else writes nothing: an empty PREVIOUS_SERVICE_START leaves only
// the name, which must not be read as a start type.
TEST(InstallerServiceState, RefusesAnythingElse) {
  unsigned long start = 0;
  std::wstring service;
  EXPECT_FALSE(parse_restore_data(L"", start, service));
  EXPECT_FALSE(parse_restore_data(L"3", start, service));
  EXPECT_FALSE(parse_restore_data(L"nscp", start, service));
  EXPECT_FALSE(parse_restore_data(L"2nscp", start, service));
  EXPECT_FALSE(parse_restore_data(L"0nscp", start, service));
}
