// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <settings/settings_env.hpp>
#include <string>

using settings::env_overlay;

TEST(settings_env, a_key_is_named_after_its_path_and_itself) {
  EXPECT_EQ(env_overlay::variable_name("/settings/NRPE/server", "allowed hosts"), "NSCP_SETTINGS_NRPE_SERVER_ALLOWED_HOSTS");
  EXPECT_EQ(env_overlay::variable_name("/settings/default", "password"), "NSCP_SETTINGS_DEFAULT_PASSWORD");
  EXPECT_EQ(env_overlay::variable_name("/settings", "use credential manager"), "NSCP_SETTINGS_USE_CREDENTIAL_MANAGER");
}

TEST(settings_env, everything_but_letters_and_digits_becomes_one_underscore) {
  EXPECT_EQ(env_overlay::variable_name("/settings/external scripts/scripts", "check_foo-bar.v2"),
            "NSCP_SETTINGS_EXTERNAL_SCRIPTS_SCRIPTS_CHECK_FOO_BAR_V2");
  EXPECT_EQ(env_overlay::variable_name("/settings/WEB/server/", "  tls  version  "), "NSCP_SETTINGS_WEB_SERVER_TLS_VERSION");
  // Bytes outside ASCII are a gap like any other; they never reach the name.
  EXPECT_EQ(env_overlay::variable_name("/settings/x", "gr\xc3\xa4ns v\xc3\xa4rde"), "NSCP_SETTINGS_X_GR_NS_V_RDE");
}

TEST(settings_env, a_name_is_the_same_however_the_key_is_cased) {
  // The stores read paths and keys without regard to case.
  EXPECT_EQ(env_overlay::variable_name("/Settings/nrpe/Server", "Allowed Hosts"), env_overlay::variable_name("/settings/NRPE/server", "allowed hosts"));
}

TEST(settings_env, only_keys_under_settings_have_a_name) {
  EXPECT_EQ(env_overlay::variable_name("/modules", "CheckSystem"), "");
  EXPECT_EQ(env_overlay::variable_name("/includes", "fleet"), "");
  EXPECT_EQ(env_overlay::variable_name("", "key"), "");
  // A sibling that merely starts the same way is not under /settings.
  EXPECT_EQ(env_overlay::variable_name("/settingsfoo", "key"), "");
  EXPECT_FALSE(env_overlay::is_eligible("/settingsfoo/bar"));
  EXPECT_TRUE(env_overlay::is_eligible("/settings"));
  EXPECT_TRUE(env_overlay::is_eligible("/settings/default"));
}

TEST(settings_env, a_key_with_nothing_to_name_it_has_no_name) {
  EXPECT_EQ(env_overlay::variable_name("/settings/default", ""), "");
  EXPECT_EQ(env_overlay::variable_name("/settings/default", "---"), "");
}

TEST(settings_env, the_prefix_of_a_path_covers_the_keys_and_sections_below_it) {
  const std::string prefix = env_overlay::variable_prefix("/settings/external scripts/scripts");
  EXPECT_EQ(prefix, "NSCP_SETTINGS_EXTERNAL_SCRIPTS_SCRIPTS_");
  EXPECT_EQ(env_overlay::variable_name("/settings/external scripts/scripts", "foo").compare(0, prefix.size(), prefix), 0);
  EXPECT_EQ(env_overlay::variable_name("/settings/external scripts/scripts/foo", "command").compare(0, prefix.size(), prefix), 0);
  EXPECT_EQ(env_overlay::variable_prefix("/modules"), "");
}

TEST(settings_env, an_overlay_finds_a_key_by_the_variable_named_after_it) {
  const env_overlay overlay(env_overlay::variables_type{{"NSCP_SETTINGS_NRPE_SERVER_PORT", "15666"}});
  const auto found = overlay.find("/settings/NRPE/server", "port");
  ASSERT_TRUE(found.has_value());
  EXPECT_EQ(found.value().variable, "NSCP_SETTINGS_NRPE_SERVER_PORT");
  EXPECT_EQ(found.value().value, "15666");
  EXPECT_FALSE(overlay.find("/settings/NRPE/server", "allowed hosts").has_value());
  EXPECT_FALSE(overlay.find("/modules", "NRPEServer").has_value());
}

TEST(settings_env, an_empty_variable_overrides_with_an_empty_value) {
  const env_overlay overlay(env_overlay::variables_type{{"NSCP_SETTINGS_NRPE_SERVER_ALLOWED_HOSTS", ""}});
  const auto found = overlay.find("/settings/NRPE/server", "allowed hosts");
  ASSERT_TRUE(found.has_value());
  EXPECT_EQ(found.value().value, "");
}

TEST(settings_env, an_empty_overlay_overrides_nothing) {
  const env_overlay overlay;
  EXPECT_TRUE(overlay.empty());
  EXPECT_FALSE(overlay.find("/settings/NRPE/server", "port").has_value());
}
