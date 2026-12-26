// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "named_config.hpp"

#include <gtest/gtest.h>

using installer::named_config::is_listed;
using installer::named_config::judge;
using installer::named_config::load_result;
using installer::named_config::verdict;

namespace {

// The named context is the active one unless a test says otherwise: that is the
// ordinary case, and the one the rest of the rule is about.
load_result result(const bool booted, const bool has_errors, const bool host_already_uses_it, const bool named_is_active = true) {
  load_result r;
  r.booted = booted;
  r.has_errors = has_errors;
  r.host_already_uses_it = host_already_uses_it;
  r.named_is_active = named_is_active;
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

// boot.ini points at a dead settings server and the operator names a local ini
// that does not exist yet. The core skips the ini, boots the dead server and
// logs its error - which is not the named configuration's.
TEST(named_config, errors_from_a_boot_ini_fallback_are_not_the_named_configurations) {
  EXPECT_EQ(verdict::loaded_with_errors, judge(result(true, true, false, false)));
}

// A plain http source is refused by the agent with a warning, not an error, so
// the load looks clean. On a host that is not on that url yet it is as much a
// failure as a fetch that went wrong.
TEST(named_config, a_refused_plain_http_source_fails_on_a_host_that_does_not_use_it_yet) {
  load_result r = result(true, false, false);
  r.refused_plaintext = true;
  EXPECT_EQ(verdict::failed, judge(r));
  r.has_errors = true;
  EXPECT_EQ(verdict::failed, judge(r));
}

// A host configured with an http url before the agent started refusing them:
// it runs on its cached copy and must stay upgradable.
TEST(named_config, a_refused_plain_http_source_the_host_already_runs_does_not_fail) {
  load_result r = result(true, false, true);
  r.refused_plaintext = true;
  EXPECT_EQ(verdict::loaded_with_errors, judge(r));
}

TEST(named_config, a_refusal_of_a_context_that_is_not_the_active_one_does_not_fail) {
  load_result r = result(true, false, false, false);
  r.refused_plaintext = true;
  EXPECT_EQ(verdict::loaded_with_errors, judge(r));
}

TEST(named_config, plain_http_is_refused_unless_boot_ini_allows_it) {
  using installer::named_config::is_refused_plaintext;
  EXPECT_TRUE(is_refused_plaintext("http://cfg.example.com/nsclient.ini", false));
  EXPECT_TRUE(is_refused_plaintext(" HTTP://cfg.example.com/nsclient.ini", false));
  EXPECT_FALSE(is_refused_plaintext("http://cfg.example.com/nsclient.ini", true));
}

TEST(named_config, nothing_but_plain_http_is_refused) {
  using installer::named_config::is_refused_plaintext;
  EXPECT_FALSE(is_refused_plaintext("https://cfg.example.com/nsclient.ini", false));
  EXPECT_FALSE(is_refused_plaintext("ini://${shared-path}/nsclient.ini", false));
  EXPECT_FALSE(is_refused_plaintext("registry://HKEY_LOCAL_MACHINE/software/NSClient++", false));
  EXPECT_FALSE(is_refused_plaintext("ini", false));
  EXPECT_FALSE(is_refused_plaintext("", false));
  // A path that merely mentions it.
  EXPECT_FALSE(is_refused_plaintext("ini://c:/http://nsclient.ini", false));
}

TEST(named_config, a_message_never_carries_the_urls_credentials) {
  using installer::named_config::log_safe;
  EXPECT_EQ("https://cfg/nsclient.php", log_safe("https://cfg/nsclient.php?token=SECRET"));
  EXPECT_EQ("https://cfg/nsclient.ini", log_safe("https://user:SECRET@cfg/nsclient.ini"));
  EXPECT_EQ("https://cfg/a", log_safe("https://user:SECRET@cfg/a?x=1#frag"));
  EXPECT_EQ("https://cfg", log_safe("https://user@cfg"));
}

TEST(named_config, a_context_without_credentials_is_left_alone) {
  using installer::named_config::log_safe;
  EXPECT_EQ("ini://${shared-path}/nsclient.ini", log_safe("ini://${shared-path}/nsclient.ini"));
  EXPECT_EQ("registry://HKEY_LOCAL_MACHINE/software/NSClient++", log_safe("registry://HKEY_LOCAL_MACHINE/software/NSClient++"));
  // An @ in the path is part of the path, not user info.
  EXPECT_EQ("https://cfg/hosts/a@b.ini", log_safe("https://cfg/hosts/a@b.ini"));
  EXPECT_EQ("nsclient.ini", log_safe("nsclient.ini"));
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
