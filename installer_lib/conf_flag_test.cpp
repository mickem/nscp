// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "conf_flag.hpp"

#include <gtest/gtest.h>

using installer::conf_flag::normalise;

TEST(conf_flag, every_spelling_of_on_is_one) {
  for (const char *on : {"1", "enabled", "Enabled", "ENABLED", "true", "yes", "on"}) {
    EXPECT_EQ("1", normalise(on)) << on;
  }
}

TEST(conf_flag, every_spelling_of_off_is_zero) {
  for (const char *off : {"0", "disabled", "Disabled", "false", "no", "off"}) {
    EXPECT_EQ("0", normalise(off)) << off;
  }
}

TEST(conf_flag, surrounding_blanks_are_ignored) {
  EXPECT_EQ("1", normalise(" enabled "));
  EXPECT_EQ("0", normalise("\t0 "));
}

TEST(conf_flag, an_empty_value_stays_empty) {
  // Empty means "not given": the caller leaves KEY_<prop> alone for it.
  EXPECT_EQ("", normalise(""));
  EXPECT_EQ("", normalise("   "));
}

TEST(conf_flag, an_unknown_value_is_kept_as_typed) {
  // Not on, so every reader treats it as off - but the log shows the typo.
  EXPECT_EQ("enbaled", normalise(" enbaled"));
  EXPECT_EQ("2", normalise("2"));
}
