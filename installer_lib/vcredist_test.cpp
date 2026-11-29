// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "vcredist.hpp"

#include <gtest/gtest.h>

using installer::vcredist::describe;
using installer::vcredist::is_sufficient;
using installer::vcredist::registration;
using installer::vcredist::runtime_version;

namespace {

registration registered(unsigned long installed, unsigned long version_major, unsigned long version_minor, unsigned long build = 0) {
  registration r;
  r.present = true;
  r.has_installed = true;
  r.installed = installed;
  r.has_version_major = true;
  r.version_major = version_major;
  r.has_version_minor = true;
  r.version_minor = version_minor;
  r.has_build = true;
  r.build = build;
  return r;
}

// No vcruntime140.dll in the system folder.
const runtime_version none;

}  // namespace

TEST(vcredist, nothing_registered_is_not_sufficient) {
  EXPECT_FALSE(is_sufficient(registration(), none));
  EXPECT_EQ("not registered", describe(registration(), none));
}

TEST(vcredist, the_toolset_runtime_and_newer_are_sufficient) {
  EXPECT_TRUE(is_sufficient(registered(1, 14, 16), none));
  EXPECT_TRUE(is_sufficient(registered(1, 14, 29), none));
  EXPECT_TRUE(is_sufficient(registered(1, 14, 44), none));
  // A minor with three digits: an integer comparison, not a string one.
  EXPECT_TRUE(is_sufficient(registered(1, 14, 100), none));
  EXPECT_TRUE(is_sufficient(registered(1, 15, 0), none));
}

// Every 14.x redistributable since Visual Studio 2015 registers under the same
// key; the agent is built with v141 and needs 14.16.
TEST(vcredist, an_older_redistributable_is_not_sufficient) {
  EXPECT_FALSE(is_sufficient(registered(1, 14, 0), none));
  EXPECT_FALSE(is_sufficient(registered(1, 14, 10), none));
  EXPECT_FALSE(is_sufficient(registered(1, 14, 15), none));
  EXPECT_FALSE(is_sufficient(registered(1, 12, 40), none));
}

// The key outlives an uninstall, with Installed = 0.
TEST(vcredist, an_uninstalled_redistributable_is_not_sufficient) {
  EXPECT_FALSE(is_sufficient(registered(0, 14, 44), none));
  EXPECT_FALSE(is_sufficient(registered(2, 14, 44), none));
}

TEST(vcredist, a_registration_without_its_values_is_not_sufficient) {
  registration no_installed = registered(1, 14, 44);
  no_installed.has_installed = false;
  EXPECT_FALSE(is_sufficient(no_installed, none));

  registration no_version_major = registered(1, 14, 44);
  no_version_major.has_version_major = false;
  EXPECT_FALSE(is_sufficient(no_version_major, none));

  registration no_version_minor = registered(1, 14, 44);
  no_version_minor.has_version_minor = false;
  EXPECT_FALSE(is_sufficient(no_version_minor, none));
}

// The redistributable installed the runtime that is on disk: the usual case.
TEST(vcredist, a_redistributable_as_new_as_the_runtime_on_disk_is_sufficient) {
  EXPECT_TRUE(is_sufficient(registered(1, 14, 29, 30157), runtime_version(14, 29, 30157)));
  EXPECT_TRUE(is_sufficient(registered(1, 14, 44, 35211), runtime_version(14, 29, 30157)));
  EXPECT_TRUE(is_sufficient(registered(1, 14, 44, 35211), runtime_version(14, 44, 35208)));
  EXPECT_TRUE(is_sufficient(registered(1, 15, 0, 1), runtime_version(14, 44, 35211)));
}

// An earlier NSClient++ raised the shared runtime above the redistributable.
// The redistributable only keeps the files it shipped, so dropping NSClient++'s
// claim would leave a newer runtime with files missing.
TEST(vcredist, a_redistributable_older_than_the_runtime_on_disk_is_not_sufficient) {
  EXPECT_FALSE(is_sufficient(registered(1, 14, 16, 27052), runtime_version(14, 44, 35211)));
  EXPECT_FALSE(is_sufficient(registered(1, 14, 29, 30157), runtime_version(14, 44, 35211)));
  EXPECT_FALSE(is_sufficient(registered(1, 14, 44, 35208), runtime_version(14, 44, 35211)));
  EXPECT_FALSE(is_sufficient(registered(1, 14, 44, 35211), runtime_version(15, 0, 0)));
}

TEST(vcredist, a_registration_without_a_build_only_covers_an_older_minor) {
  registration no_build = registered(1, 14, 44);
  no_build.has_build = false;
  EXPECT_TRUE(is_sufficient(no_build, none));
  EXPECT_TRUE(is_sufficient(no_build, runtime_version(14, 29, 30157)));
  EXPECT_FALSE(is_sufficient(no_build, runtime_version(14, 44, 35211)));
}

TEST(vcredist, describe_says_what_was_found_and_whether_it_is_enough) {
  EXPECT_EQ("Installed=1, version 14.29.30157 (sufficient)", describe(registered(1, 14, 29, 30157), none));
  EXPECT_EQ("Installed=1, version 14.0.24215 (needs Installed=1 and at least 14.16)", describe(registered(1, 14, 0, 24215), none));
  EXPECT_EQ("Installed=0, version 14.44.35211 (needs Installed=1 and at least 14.16)", describe(registered(0, 14, 44, 35211), none));
  EXPECT_EQ("Installed=1, version 14.16.27052 (older than the 14.44.35211 runtime on this computer)",
            describe(registered(1, 14, 16, 27052), runtime_version(14, 44, 35211)));

  registration no_version = registered(1, 14, 44);
  no_version.has_version_minor = false;
  EXPECT_EQ("Installed=1, no version (needs Installed=1 and at least 14.16)", describe(no_version, none));
}
