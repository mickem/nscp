// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "vcredist.hpp"

#include <gtest/gtest.h>

using installer::vcredist::describe;
using installer::vcredist::is_sufficient;
using installer::vcredist::registration;

namespace {

registration registered(unsigned long installed, unsigned long version_major, unsigned long version_minor) {
  registration r;
  r.present = true;
  r.has_installed = true;
  r.installed = installed;
  r.has_version_major = true;
  r.version_major = version_major;
  r.has_version_minor = true;
  r.version_minor = version_minor;
  return r;
}

}  // namespace

TEST(vcredist, nothing_registered_is_not_sufficient) {
  EXPECT_FALSE(is_sufficient(registration()));
  EXPECT_EQ("not registered", describe(registration()));
}

TEST(vcredist, the_toolset_runtime_and_newer_are_sufficient) {
  EXPECT_TRUE(is_sufficient(registered(1, 14, 16)));
  EXPECT_TRUE(is_sufficient(registered(1, 14, 29)));
  EXPECT_TRUE(is_sufficient(registered(1, 14, 44)));
  // A version_minor with three digits: an integer comparison, not a string one.
  EXPECT_TRUE(is_sufficient(registered(1, 14, 100)));
  EXPECT_TRUE(is_sufficient(registered(1, 15, 0)));
}

// Every 14.x redistributable since Visual Studio 2015 registers under the same
// key; the agent is built with v141 and needs 14.16.
TEST(vcredist, an_older_redistributable_is_not_sufficient) {
  EXPECT_FALSE(is_sufficient(registered(1, 14, 0)));
  EXPECT_FALSE(is_sufficient(registered(1, 14, 10)));
  EXPECT_FALSE(is_sufficient(registered(1, 14, 15)));
  EXPECT_FALSE(is_sufficient(registered(1, 12, 40)));
}

// The key outlives an uninstall, with Installed = 0.
TEST(vcredist, an_uninstalled_redistributable_is_not_sufficient) {
  EXPECT_FALSE(is_sufficient(registered(0, 14, 44)));
  EXPECT_FALSE(is_sufficient(registered(2, 14, 44)));
}

TEST(vcredist, a_registration_without_its_values_is_not_sufficient) {
  registration no_installed = registered(1, 14, 44);
  no_installed.has_installed = false;
  EXPECT_FALSE(is_sufficient(no_installed));

  registration no_version_major = registered(1, 14, 44);
  no_version_major.has_version_major = false;
  EXPECT_FALSE(is_sufficient(no_version_major));

  registration no_version_minor = registered(1, 14, 44);
  no_version_minor.has_version_minor = false;
  EXPECT_FALSE(is_sufficient(no_version_minor));
}

TEST(vcredist, describe_says_what_was_found_and_whether_it_is_enough) {
  EXPECT_EQ("Installed=1, version 14.29 (sufficient)", describe(registered(1, 14, 29)));
  EXPECT_EQ("Installed=1, version 14.0 (needs Installed=1 and at least 14.16)", describe(registered(1, 14, 0)));
  EXPECT_EQ("Installed=0, version 14.44 (needs Installed=1 and at least 14.16)", describe(registered(0, 14, 44)));

  registration no_version = registered(1, 14, 44);
  no_version.has_version_minor = false;
  EXPECT_EQ("Installed=1, no version (needs Installed=1 and at least 14.16)", describe(no_version));
}
