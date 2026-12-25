// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The seams only the macOS readers have: what a mount's flags say about it.
// Built with the `_darwin` sources and nowhere else; the tests every Unix
// shares are in check_disk_unix_test.cpp.

#include <gtest/gtest.h>
#include <sys/mount.h>

#include <stdexcept>
#include <string>
#include <vector>

#include "check_disk_io.hpp"
#include "mount_source.hpp"
#include "mount_source_darwin.hpp"
#include "smart_data.hpp"

namespace {

mount_source::mount_entry mount(const std::string &fstype, const std::string &mountpoint, const unsigned long long flags) {
  mount_source::mount_entry m;
  m.fstype = fstype;
  m.mountpoint = mountpoint;
  m.flags = flags;
  return m;
}

}  // namespace

TEST(CheckDiskDarwinMountSource, OptionsStartWithReadOrWrite) {
  using mount_source::darwin_source::options_from_flags;
  EXPECT_EQ(options_from_flags(0), "rw");
  EXPECT_EQ(options_from_flags(MNT_RDONLY), "ro");
  EXPECT_EQ(options_from_flags(MNT_LOCAL | MNT_JOURNALED), "rw,local,journaled");
  EXPECT_EQ(options_from_flags(MNT_RDONLY | MNT_NOSUID | MNT_NODEV | MNT_NOEXEC), "ro,noexec,nosuid,nodev");
  EXPECT_EQ(options_from_flags(MNT_LOCAL | MNT_DONTBROWSE | MNT_NOATIME), "rw,local,nobrowse,noatime");
}

TEST(CheckDiskDarwinMountSource, TheSystemVolumeIsADriveAndItsHiddenSiblingsAreNot) {
  // All of them are apfs; the flag is what tells them apart.
  EXPECT_FALSE(mount_source::is_pseudo_fs(mount("apfs", "/", MNT_LOCAL | MNT_RDONLY | MNT_JOURNALED)));
  EXPECT_TRUE(mount_source::is_pseudo_fs(mount("apfs", "/System/Volumes/Data", MNT_LOCAL | MNT_JOURNALED | MNT_DONTBROWSE)));
  EXPECT_TRUE(mount_source::is_pseudo_fs(mount("apfs", "/System/Volumes/VM", MNT_LOCAL | MNT_JOURNALED | MNT_DONTBROWSE)));
  EXPECT_FALSE(mount_source::is_pseudo_fs(mount("apfs", "/Volumes/Backup", MNT_LOCAL | MNT_JOURNALED)));
}

TEST(CheckDiskDarwinMountSource, KernelInterfacesAreNotDrives) {
  EXPECT_TRUE(mount_source::is_pseudo_fs(mount("devfs", "/dev", MNT_LOCAL | MNT_DONTBROWSE)));
  EXPECT_TRUE(mount_source::is_pseudo_fs(mount("autofs", "/System/Volumes/Data/home", MNT_AUTOMOUNTED | MNT_DONTBROWSE)));
  EXPECT_TRUE(mount_source::is_pseudo_fs(mount("autofs", "/net", 0)));
}

TEST(CheckDiskDarwinMountSource, LocalOrRemoteIsAFlag) {
  EXPECT_EQ(mount_source::classify_fs(mount("apfs", "/", MNT_LOCAL)), mount_source::kind_fixed);
  EXPECT_EQ(mount_source::classify_fs(mount("hfs", "/Volumes/Old", MNT_LOCAL)), mount_source::kind_fixed);
  EXPECT_EQ(mount_source::classify_fs(mount("smbfs", "/Volumes/share", 0)), mount_source::kind_remote);
  EXPECT_EQ(mount_source::classify_fs(mount("nfs", "/Volumes/export", 0)), mount_source::kind_remote);
  EXPECT_EQ(mount_source::classify_fs(mount("cd9660", "/Volumes/Disc", MNT_LOCAL | MNT_RDONLY)), mount_source::kind_cdrom);
}

TEST(CheckDiskDarwinMountSource, ADeviceNodeIsItsOwnCanonicalName) {
  EXPECT_EQ(mount_source::canonical_device("/dev/null"), "/dev/null");
  EXPECT_EQ(mount_source::canonical_device("/dev/disk-that-is-not-there"), "");
  EXPECT_EQ(mount_source::canonical_device("//server/share"), "");
  EXPECT_EQ(mount_source::canonical_device("map auto_home"), "");
}

TEST(CheckDiskDarwinMountSource, TheRootIsListedLocalAndLabelled) {
  std::vector<mount_source::mount_entry> mounts;
  ASSERT_TRUE(mount_source::read_mounts(mounts));
  const mount_source::mount_entry *root = nullptr;
  for (const mount_source::mount_entry &m : mounts) {
    if (m.mountpoint == "/") root = &m;
  }
  ASSERT_NE(root, nullptr);
  EXPECT_NE(root->flags & MNT_LOCAL, 0u);
  EXPECT_FALSE(mount_source::is_pseudo_fs(*root));
  EXPECT_EQ(mount_source::classify_fs(*root), mount_source::kind_fixed);
  EXPECT_EQ(root->options.compare(0, 1, "r"), 0) << root->options;
  // The system volume always has a name ("Macintosh HD" unless renamed).
  const std::map<std::string, std::string> labels = mount_source::read_labels();
  const std::map<std::string, std::string>::const_iterator label = labels.find(mount_source::canonical_device(root->device));
  ASSERT_NE(label, labels.end()) << root->device;
  EXPECT_FALSE(label->second.empty());
}

TEST(CheckDiskDarwin, TheReadersThatDoNotExistYetSaySo) {
  EXPECT_NE(disk_io_check::unavailable_reason().find("macOS"), std::string::npos);
  EXPECT_THROW(smart_check::read_drives(), std::runtime_error);
  EXPECT_EQ(mount_source::backing_disk("/dev/disk3s1s1"), "");
}
