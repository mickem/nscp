// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>
#include <nscapi/nscapi_helper_singleton.hpp>

#include <functional>
#include <map>
#include <string>
#include <vector>

// The filter framework logs through the plugin singleton; the unit test links
// those objects without a module wrapper, so define it here.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

// Test seam exported by check_drive_unix.cpp: maps a filesystem type string to
// the drive-type keyword used by the `type` filter field (no syscalls, so it is
// directly unit-testable).
extern std::string checkdisk_unix_classify_fs(const std::string &fstype);

TEST(CheckDiskUnixClassify, NetworkFilesystemsAreRemote) {
  EXPECT_EQ(checkdisk_unix_classify_fs("nfs"), "remote");
  EXPECT_EQ(checkdisk_unix_classify_fs("nfs4"), "remote");
  EXPECT_EQ(checkdisk_unix_classify_fs("cifs"), "remote");
  EXPECT_EQ(checkdisk_unix_classify_fs("9p"), "remote");
}

TEST(CheckDiskUnixClassify, MemoryFilesystemsAreRamdisk) {
  EXPECT_EQ(checkdisk_unix_classify_fs("tmpfs"), "ramdisk");
  EXPECT_EQ(checkdisk_unix_classify_fs("ramfs"), "ramdisk");
  EXPECT_EQ(checkdisk_unix_classify_fs("devtmpfs"), "ramdisk");
}

TEST(CheckDiskUnixClassify, OpticalFilesystemsAreCdrom) {
  EXPECT_EQ(checkdisk_unix_classify_fs("iso9660"), "cdrom");
  EXPECT_EQ(checkdisk_unix_classify_fs("udf"), "cdrom");
}

TEST(CheckDiskUnixClassify, RealDisksAreFixed) {
  EXPECT_EQ(checkdisk_unix_classify_fs("ext4"), "fixed");
  EXPECT_EQ(checkdisk_unix_classify_fs("xfs"), "fixed");
  EXPECT_EQ(checkdisk_unix_classify_fs("btrfs"), "fixed");
  EXPECT_EQ(checkdisk_unix_classify_fs("vfat"), "fixed");
}

// Test seam exported by check_disk_io_linux.cpp: resolves a /proc/mounts device
// path to the whole physical disk it lives on, with the symlink (realpath) and
// sysfs slaves lookups injected so no real /dev or /sys is needed.
extern std::string checkdisk_unix_mount_source_to_disk(const std::string &fsname, const std::function<std::string(const std::string &)> &canonicalize,
                                                       const std::function<std::vector<std::string>(const std::string &)> &slaves);

namespace {

// Fake realpath: resolves the given symlinks, leaves other paths unchanged.
std::function<std::string(const std::string &)> fake_links(const std::map<std::string, std::string> &links = {}) {
  return [links](const std::string &path) {
    const auto it = links.find(path);
    return it == links.end() ? path : it->second;
  };
}

// Fake /sys/class/block/<name>/slaves.
std::function<std::vector<std::string>(const std::string &)> fake_slaves(const std::map<std::string, std::vector<std::string>> &slaves = {}) {
  return [slaves](const std::string &name) {
    const auto it = slaves.find(name);
    return it == slaves.end() ? std::vector<std::string>() : it->second;
  };
}

}  // namespace

TEST(CheckDiskUnixMountSource, PlainPartitionsStripToWholeDisk) {
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/sda1", fake_links(), fake_slaves()), "sda");
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/sda", fake_links(), fake_slaves()), "sda");
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/nvme0n1p2", fake_links(), fake_slaves()), "nvme0n1");
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/mmcblk0p1", fake_links(), fake_slaves()), "mmcblk0");
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/xvda1", fake_links(), fake_slaves()), "xvda");
}

TEST(CheckDiskUnixMountSource, ByUuidSymlinkIsCanonicalized) {
  const auto links = fake_links({{"/dev/disk/by-uuid/1234-ABCD", "/dev/sda2"}});
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/disk/by-uuid/1234-ABCD", links, fake_slaves()), "sda");
}

TEST(CheckDiskUnixMountSource, LvmMapperResolvesThroughDmSlaves) {
  // Stock LVM install: / on /dev/mapper/vg-root (dm-0) backed by sda2.
  const auto links = fake_links({{"/dev/mapper/vg-root", "/dev/dm-0"}});
  const auto slaves = fake_slaves({{"dm-0", {"sda2"}}});
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/mapper/vg-root", links, slaves), "sda");
}

TEST(CheckDiskUnixMountSource, StackedDmLayersAreWalkedRecursively) {
  // LVM on LUKS: dm-1 (LV) on dm-0 (crypt) on nvme0n1p3.
  const auto links = fake_links({{"/dev/mapper/vg-root", "/dev/dm-1"}});
  const auto slaves = fake_slaves({{"dm-1", {"dm-0"}}, {"dm-0", {"nvme0n1p3"}}});
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/mapper/vg-root", links, slaves), "nvme0n1");
}

TEST(CheckDiskUnixMountSource, MdPartitionResolvesToFirstArrayMember) {
  // Partitioned RAID (md0p2): strip to md0, then walk to its first member.
  const auto slaves = fake_slaves({{"md0", {"sdb1", "sda1"}}});
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/md0p2", fake_links(), slaves), "sda");
}

TEST(CheckDiskUnixMountSource, UnresolvableSourcesReturnEmpty) {
  // Not /dev at all (network mounts, tmpfs, zfs datasets).
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("tmpfs", fake_links(), fake_slaves()), "");
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("server:/export", fake_links(), fake_slaves()), "");
  // Mapper node whose dm device has no slaves does not fake a physical disk.
  const auto links = fake_links({{"/dev/mapper/foo", "/dev/dm-3"}});
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/mapper/foo", links, fake_slaves()), "");
  // Unresolvable /dev subdirectory entry (realpath failed).
  const auto broken = [](const std::string &) { return std::string(); };
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/mapper/vg-root", broken, fake_slaves()), "");
}

TEST(CheckDiskUnixMountSource, RealpathFailureFallsBackToLiteralPath) {
  const auto broken = [](const std::string &) { return std::string(); };
  EXPECT_EQ(checkdisk_unix_mount_source_to_disk("/dev/sda1", broken, fake_slaves()), "sda");
}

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

TEST(CheckDiskMountSource, ThePseudoFilterTakesTheWholeMount) {
  mount_source::mount_entry proc;
  proc.fstype = "proc";
  proc.mountpoint = "/proc";
  mount_source::mount_entry disk;
  disk.fstype = "ext4";
  disk.mountpoint = "/";
#ifdef __linux__
  EXPECT_TRUE(mount_source::is_pseudo_fs(proc));
#endif
  EXPECT_FALSE(mount_source::is_pseudo_fs(disk));
  EXPECT_EQ(mount_source::classify_fs(disk), mount_source::kind_fixed);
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
