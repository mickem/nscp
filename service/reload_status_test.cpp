// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "reload_status.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using nsclient::core::reload_outcome;
using nsclient::core::reload_status;

namespace {
typedef std::vector<std::string> names;
}

TEST(reload_status, nothing_has_been_reloaded_at_start) {
  const reload_status status;

  const reload_outcome o = status.get();

  EXPECT_EQ(o.generation, 0u);
  EXPECT_EQ(o.requested, 0u);
  EXPECT_EQ(o.finished, 0);
  EXPECT_TRUE(o.success);
  EXPECT_TRUE(o.failed.empty());
  EXPECT_TRUE(o.raced.empty());
}

// The whole point: a caller is handed a number when it asks, and that number
// is not reached until the reload has run.
TEST(reload_status, a_requested_reload_is_not_finished_until_it_has_run) {
  reload_status status;

  const unsigned long long wait_for = status.request();
  EXPECT_EQ(wait_for, 1u);
  EXPECT_LT(status.get().generation, wait_for) << "queued, not applied";

  status.begin();
  EXPECT_LT(status.get().generation, wait_for) << "running, not applied";

  status.finish("service", true, 1700000000);
  const reload_outcome o = status.get();
  EXPECT_EQ(o.generation, wait_for);
  EXPECT_EQ(o.finished, 1700000000);
  EXPECT_EQ(o.scope, "service");
  EXPECT_TRUE(o.success);
}

TEST(reload_status, a_reload_behind_another_waits_for_both) {
  reload_status status;

  const unsigned long long first = status.request();
  const unsigned long long second = status.request();
  EXPECT_EQ(second, first + 1);

  status.begin();
  status.finish("service", true);
  EXPECT_GE(status.get().generation, first);
  EXPECT_LT(status.get().generation, second);

  status.begin();
  status.finish("service", true);
  EXPECT_GE(status.get().generation, second);
}

TEST(reload_status, every_scope_counts) {
  reload_status status;
  for (const char *scope : {"settings", "service", "CheckDisk"}) {
    status.request();
    status.begin();
    status.finish(scope, true);
    EXPECT_EQ(status.get().scope, scope);
  }
  EXPECT_EQ(status.get().generation, 3u);
}

// do_reload() is public; a reload nobody announced must not leave the next
// caller waiting for a generation that has already passed.
TEST(reload_status, an_unannounced_reload_keeps_requested_level_with_generation) {
  reload_status status;

  status.begin();
  status.finish("settings", true);

  EXPECT_EQ(status.get().generation, 1u);
  EXPECT_EQ(status.get().requested, 1u);
  EXPECT_EQ(status.request(), 2u);
}

TEST(reload_status, names_the_modules_that_failed_and_raced) {
  reload_status status;
  status.request();
  status.begin();
  status.module_failed("NRPEServer");
  status.module_failed("NRPEServer");  // refused the reload, then the fresh load
  status.module_failed("CheckDisk");
  status.module_raced("CheckExternalScripts");
  EXPECT_TRUE(status.get().failed.empty()) << "not published until the reload is over";

  status.finish("service", true);

  const reload_outcome o = status.get();
  EXPECT_EQ(o.failed, (names{"NRPEServer", "CheckDisk"}));
  EXPECT_EQ(o.raced, (names{"CheckExternalScripts"}));
  EXPECT_TRUE(o.success) << "the reload ran; what it left behind is in `failed`";
}

TEST(reload_status, a_failed_reload_still_counts) {
  reload_status status;
  const unsigned long long wait_for = status.request();
  status.begin();
  status.module_failed("NoSuchModule");

  status.finish("NoSuchModule", false);

  const reload_outcome o = status.get();
  EXPECT_EQ(o.generation, wait_for) << "or the caller waits for ever";
  EXPECT_FALSE(o.success);
  EXPECT_EQ(o.failed, (names{"NoSuchModule"}));
}

TEST(reload_status, a_module_that_failed_at_boot_is_not_blamed_on_the_reload) {
  reload_status status;
  status.module_failed("BrokenAtBoot");

  status.request();
  status.begin();
  status.finish("service", true);

  EXPECT_TRUE(status.get().failed.empty());
}

TEST(reload_status, the_next_reload_replaces_the_outcome) {
  reload_status status;
  status.begin();
  status.module_failed("NRPEServer");
  status.module_raced("CheckDisk");
  status.finish("service", true);

  status.begin();
  status.finish("service", true);

  EXPECT_TRUE(status.get().failed.empty());
  EXPECT_TRUE(status.get().raced.empty());
}

TEST(reload_status, a_module_that_came_back_is_not_reported_failed) {
  reload_status status;
  status.begin();
  status.module_failed("NRPEServer");
  status.module_failed("CheckDisk");

  status.retain_failed([](const std::string &module) { return module == "CheckDisk"; });
  status.finish("service", true);

  EXPECT_EQ(status.get().failed, (names{"CheckDisk"}));
}

TEST(reload_status, a_reload_that_could_not_be_queued_is_not_waited_for) {
  reload_status status;
  status.request();
  status.begin();
  status.finish("service", true);

  status.request();
  status.withdraw();

  EXPECT_EQ(status.get().requested, status.get().generation);
  EXPECT_EQ(status.request(), 2u) << "the next one is the second reload, not the third";
}

TEST(reload_status, withdrawing_never_drops_below_what_has_finished) {
  reload_status status;
  status.begin();
  status.finish("service", true);

  status.withdraw();

  EXPECT_EQ(status.get().requested, 1u);
}
