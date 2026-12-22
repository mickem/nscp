// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "named_config.hpp"

#include <gtest/gtest.h>

using installer::named_config::is_listed;
using installer::named_config::judge;
using installer::named_config::load_result;
using installer::named_config::verdict;

namespace {

load_result result(const bool booted, const bool has_errors, const bool host_already_uses_it) {
  load_result r;
  r.booted = booted;
  r.has_errors = has_errors;
  r.host_already_uses_it = host_already_uses_it;
  return r;
}

}  // namespace

TEST(named_config, a_clean_load_is_loaded) {
  EXPECT_EQ(verdict::loaded, judge(result(true, false, false)));
  EXPECT_EQ(verdict::loaded, judge(result(true, false, true)));
}

// The reported case: a fresh host, an https source whose certificate did not
// verify. The store boots and is the active context, so only the error says
// the fetch failed - and there is nothing on the host to carry on with.
TEST(named_config, errors_on_a_host_that_does_not_use_it_yet_fail) { EXPECT_EQ(verdict::failed, judge(result(true, true, false))); }

// A deployment that repeats CONFIGURATION_TYPE on every upgrade, on a host
// whose nsclient.ini has an include that cannot be read, or whose settings
// server is down for the afternoon. It was running like that before the
// upgrade and must be upgradable.
TEST(named_config, errors_in_the_configuration_the_host_already_runs_do_not_fail) {
  EXPECT_EQ(verdict::loaded_with_errors, judge(result(true, true, true)));
}

TEST(named_config, a_context_that_will_not_boot_fails_whoever_uses_it) {
  EXPECT_EQ(verdict::failed, judge(result(false, true, true)));
  EXPECT_EQ(verdict::failed, judge(result(false, false, false)));
}

TEST(named_config, a_listed_context_is_found) {
  const std::vector<std::string> boot = {"https://cfg.example.com/nsclient.ini", "ini://${shared-path}/nsclient.ini"};
  EXPECT_TRUE(is_listed("ini://${shared-path}/nsclient.ini", boot));
  EXPECT_TRUE(is_listed(" HTTPS://cfg.example.com/nsclient.ini ", boot));
}

TEST(named_config, another_context_is_not_listed) {
  const std::vector<std::string> boot = {"ini://${shared-path}/nsclient.ini"};
  EXPECT_FALSE(is_listed("https://cfg.example.com/nsclient.ini", boot));
  // A prefix is another file, not the same one.
  EXPECT_FALSE(is_listed("ini://${shared-path}/nsclient", boot));
}

TEST(named_config, nothing_is_listed_on_a_fresh_host) {
  EXPECT_FALSE(is_listed("https://cfg.example.com/nsclient.ini", {}));
  EXPECT_FALSE(is_listed("", {""}));
}
