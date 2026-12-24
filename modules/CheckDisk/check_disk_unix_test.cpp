// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <string>
#include <vector>

// The filter framework logs through the plugin singleton; the unit test links
// those objects without a module wrapper, so define it here.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

// The mount reader itself (mount_source.hpp), against the machine the test
// runs on. These assume little about it, because a package build root is a
// machine too: a chroot may have no /proc, its `/` is often not a mount point,
// and /dev may be all but empty. What does not exist there is skipped rather
// than failed; the platform's reader is what is under test, not the host.
#include <unistd.h>

#include "mount_source.hpp"

TEST(CheckDiskMountSource, EveryListedMountNamesWhereAndWhat) {
  std::vector<mount_source::mount_entry> mounts;
  if (!mount_source::read_mounts(mounts)) GTEST_SKIP() << "no readable mount table on this host";
  for (const mount_source::mount_entry &m : mounts) {
    EXPECT_FALSE(m.mountpoint.empty());
    EXPECT_FALSE(m.fstype.empty()) << m.mountpoint;
  }
}

TEST(CheckDiskMountSource, SpaceOfTheRootAddsUp) {
  mount_source::space space;
  ASSERT_TRUE(mount_source::read_space("/", space));
  EXPECT_GT(space.total, 0u);
  EXPECT_LE(space.free, space.total);
  // What is reserved for root is free but not available.
  EXPECT_LE(space.user_free, space.free);
  EXPECT_LE(space.inodes_free, space.inodes_total);
}

TEST(CheckDiskMountSource, SpaceOfAMissingPathIsNotAnAnswer) {
  mount_source::space space;
  EXPECT_FALSE(mount_source::read_space("/no/such/path/for/the/mount/source/test", space));
}

TEST(CheckDiskMountSource, OnlyADevicePathHasACanonicalName) {
  EXPECT_EQ(mount_source::canonical_device(""), "");
  EXPECT_EQ(mount_source::canonical_device("tmpfs"), "");
  EXPECT_EQ(mount_source::canonical_device("server:/export"), "");
  EXPECT_EQ(mount_source::canonical_device("/dev/no-such-device-for-the-test"), "");
  if (access("/dev/null", F_OK) == 0) EXPECT_EQ(mount_source::canonical_device("/dev/null"), "/dev/null");
}

TEST(CheckDiskMountSource, WhatIsNotABlockDeviceHasNoBackingDisk) {
  EXPECT_EQ(mount_source::backing_disk("tmpfs"), "");
  EXPECT_EQ(mount_source::backing_disk("server:/export"), "");
}
