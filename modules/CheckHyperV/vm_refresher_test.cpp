// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The `vm metrics` switch: vm_refresher with a fake walk, so the thread's
// life cycle (never started while off, one thread however often it is asked,
// stopped by turning it off and by the destructor) is tested on every
// platform without WMI.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>

#include "vm_refresher.hpp"

namespace {

// Long enough that a test never sees a second walk from the interval itself.
const std::chrono::seconds kNoSecondWalk(3600);

struct fake_walk {
  std::atomic<int> walks{0};
  std::atomic<long long> last_counted{-2};

  vm_refresher::walk_function function() {
    return [this](const long long counted, const threads::stop_signal &) {
      last_counted = counted;
      ++walks;
      vm_refresher::snapshot s;
      s.vms.resize(2);
      s.usable = true;
      return s;
    };
  }
};

// Polls instead of sleeping a fixed time: the walk runs on its own thread.
template <class Predicate>
bool eventually(Predicate p) {
  const auto due = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (std::chrono::steady_clock::now() < due) {
    if (p()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return p();
}

}  // namespace

TEST(VmRefresher, StartsNothingUntilEnabled) {
  fake_walk walk;
  vm_refresher refresher(kNoSecondWalk, walk.function());
  refresher.ensure_started(3);
  refresher.ensure_started(3);
  EXPECT_FALSE(refresher.running());
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(walk.walks.load(), 0);
  EXPECT_EQ(refresher.get(), nullptr);
}

TEST(VmRefresher, EnablingAloneStartsNothing) {
  fake_walk walk;
  vm_refresher refresher(kNoSecondWalk, walk.function());
  refresher.set_enabled(true);
  EXPECT_FALSE(refresher.running());
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(walk.walks.load(), 0);
}

TEST(VmRefresher, EnabledStartsOneThreadHoweverOftenItIsAsked) {
  fake_walk walk;
  vm_refresher refresher(kNoSecondWalk, walk.function());
  refresher.set_enabled(true);
  refresher.ensure_started(4);
  ASSERT_TRUE(eventually([&]() { return refresher.get() != nullptr; }));
  EXPECT_TRUE(refresher.running());
  EXPECT_EQ(walk.last_counted.load(), 4);
  EXPECT_EQ(refresher.get()->vms.size(), 2u);
  EXPECT_TRUE(refresher.get()->usable);

  // Every metrics interval asks again, and a reload that leaves the switch
  // on says so again: neither starts a second thread (which would walk again
  // right away).
  for (int i = 0; i < 5; ++i) {
    refresher.ensure_started(4);
    refresher.set_enabled(true);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_EQ(walk.walks.load(), 1);
}

TEST(VmRefresher, DisablingStopsTheThreadAndDropsTheSnapshot) {
  fake_walk walk;
  vm_refresher refresher(kNoSecondWalk, walk.function());
  refresher.set_enabled(true);
  refresher.ensure_started(1);
  ASSERT_TRUE(eventually([&]() { return refresher.get() != nullptr; }));

  refresher.set_enabled(false);
  EXPECT_FALSE(refresher.running());
  EXPECT_EQ(refresher.get(), nullptr);

  // The metrics thread keeps calling; nothing starts again while it is off.
  refresher.ensure_started(1);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_FALSE(refresher.running());
  EXPECT_EQ(walk.walks.load(), 1);
}

TEST(VmRefresher, ReEnablingStartsAFreshThread) {
  fake_walk walk;
  vm_refresher refresher(kNoSecondWalk, walk.function());
  refresher.set_enabled(true);
  refresher.ensure_started(1);
  ASSERT_TRUE(eventually([&]() { return walk.walks.load() == 1; }));
  refresher.set_enabled(false);
  refresher.set_enabled(true);
  refresher.ensure_started(2);
  // A fresh, unsignalled abort signal: the new thread walks rather than
  // exiting on the old stop.
  ASSERT_TRUE(eventually([&]() { return refresher.get() != nullptr; }));
  EXPECT_EQ(walk.walks.load(), 2);
  EXPECT_EQ(walk.last_counted.load(), 2);
  EXPECT_TRUE(refresher.running());
}

TEST(VmRefresher, StopAbortsAWalkInFlight) {
  std::atomic<bool> walking{false};
  std::atomic<bool> aborted{false};
  vm_refresher refresher(kNoSecondWalk, [&](long long, const threads::stop_signal &stop) -> vm_refresher::snapshot {
    walking = true;
    // What the WMI walk does between rows: give up when the signal fires.
    if (stop.wait_for(std::chrono::seconds(30)) == threads::stop_signal::wait_result::signalled) {
      aborted = true;
      throw threads::stop_requested();
    }
    return vm_refresher::snapshot();
  });
  refresher.set_enabled(true);
  refresher.ensure_started(1);
  ASSERT_TRUE(eventually([&]() { return walking.load(); }));
  const auto before = std::chrono::steady_clock::now();
  refresher.set_enabled(false);
  EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(10));
  EXPECT_TRUE(aborted.load());
  EXPECT_FALSE(refresher.running());
  EXPECT_EQ(refresher.get(), nullptr);
}

TEST(VmRefresher, TheDestructorStopsARunningThread) {
  fake_walk walk;
  {
    vm_refresher refresher(kNoSecondWalk, walk.function());
    refresher.set_enabled(true);
    refresher.ensure_started(1);
    ASSERT_TRUE(eventually([&]() { return refresher.get() != nullptr; }));
    // Waiting out the hour-long interval now; the destructor must not.
  }
  EXPECT_EQ(walk.walks.load(), 1);
}

TEST(VmRefresher, AWalkThatThrowsKeepsTheThreadAlive) {
  std::atomic<int> walks{0};
  vm_refresher refresher(std::chrono::seconds(1), [&](long long, const threads::stop_signal &) -> vm_refresher::snapshot {
    if (++walks == 1) throw std::runtime_error("transient");
    vm_refresher::snapshot s;
    s.usable = true;
    return s;
  });
  refresher.set_enabled(true);
  refresher.ensure_started(0);
  ASSERT_TRUE(eventually([&]() { return refresher.get() != nullptr; }));
  EXPECT_GE(walks.load(), 2);
  EXPECT_TRUE(refresher.running());
}
