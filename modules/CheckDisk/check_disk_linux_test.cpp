// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The seams only the Linux readers have: what a Linux filesystem type says
// about a drive, the /proc/diskstats key a mounted device maps to, and the
// sysfs walk under the SMART reader. Everything here names Linux filesystems
// and Linux paths, so it is built with the `_linux` sources and nowhere else;
// the tests every Unix shares are in check_disk_unix_test.cpp.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/filesystem.hpp>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "check_disk_io.hpp"
#include "mount_source.hpp"
#include "smart_source_linux.hpp"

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

TEST(CheckDiskLinuxMountSource, TheFilesystemTypeDecidesWhatIsPseudo) {
  mount_source::mount_entry proc;
  proc.fstype = "proc";
  proc.mountpoint = "/proc";
  mount_source::mount_entry disk;
  disk.fstype = "ext4";
  disk.mountpoint = "/";
  EXPECT_TRUE(mount_source::is_pseudo_fs(proc));
  EXPECT_FALSE(mount_source::is_pseudo_fs(disk));
  EXPECT_EQ(mount_source::classify_fs(disk), mount_source::kind_fixed);
}

namespace {
mount_source::mount_entry mount_of(const std::string &mountpoint, const std::string &fstype) {
  mount_source::mount_entry m;
  m.device = fstype;
  m.mountpoint = mountpoint;
  m.fstype = fstype;
  return m;
}

std::vector<std::string> mountpoints(const std::vector<mount_source::mount_entry> &mounts) {
  std::vector<std::string> out;
  for (const auto &m : mounts) out.push_back(m.mountpoint);
  return out;
}

const std::vector<mount_source::mount_entry> kTable = {mount_of("/", "ext4"),
                                                       mount_of("/proc", "proc"),
                                                       mount_of("/sys/fs/cgroup", "cgroup2"),
                                                       mount_of("/home", "autofs"),
                                                       mount_of("/mnt/share", "fuse.sshfs"),
                                                       mount_of("/run/netns/a", "nsfs"),
                                                       mount_of("/", "ext4")};
const auto kDirectories = [](const std::string &path) { return path != "/run/netns/a"; };
}  // namespace

TEST(CheckDiskSelectMounts, EveryDriveLeavesThePseudoFilesystemsOut) {
  EXPECT_EQ(mountpoints(mount_source::select_mounts(kTable, false, {}, kDirectories)), (std::vector<std::string>{"/", "/mnt/share"}));
}

TEST(CheckDiskSelectMounts, AllMountsKeepsThemButOnlyDirectories) {
  EXPECT_EQ(mountpoints(mount_source::select_mounts(kTable, true, {}, kDirectories)),
            (std::vector<std::string>{"/", "/proc", "/sys/fs/cgroup", "/home", "/mnt/share"}));
}

TEST(CheckDiskSelectMounts, AnExcludedTypeIsNeverLookedInto) {
  std::vector<std::string> asked;
  const auto watched = [&asked](const std::string &path) {
    asked.push_back(path);
    return true;
  };
  // fuse covers fuse.sshfs.
  EXPECT_EQ(mountpoints(mount_source::select_mounts(kTable, true, {"autofs", "proc", "fuse"}, watched)),
            (std::vector<std::string>{"/", "/sys/fs/cgroup", "/run/netns/a"}));
  EXPECT_EQ(std::count(asked.begin(), asked.end(), "/home"), 0);
  EXPECT_EQ(std::count(asked.begin(), asked.end(), "/mnt/share"), 0);
}

TEST(CheckDiskSelectMounts, ATypeMatchesByNameOrFamily) {
  EXPECT_TRUE(mount_source::type_in("fuse.sshfs", {"fuse"}));
  EXPECT_TRUE(mount_source::type_in("fuse.sshfs", {"fuse.sshfs"}));
  EXPECT_FALSE(mount_source::type_in("fuse.sshfs", {"fuse.gvfsd"}));
  EXPECT_FALSE(mount_source::type_in("cgroup2", {"cgroup"}));
}

namespace {
namespace fs = boost::filesystem;
struct fake_sysfs {
  fs::path root;
  fake_sysfs() : root(fs::temp_directory_path() / fs::unique_path("smart-sysfs-%%%%-%%%%")) { fs::create_directories(root); }
  ~fake_sysfs() {
    boost::system::error_code ec;
    fs::remove_all(root, ec);
  }
  // A /sys/block/<ns> whose device link points at `target` (created as a directory).
  std::string block(const std::string &ns, const fs::path &target) {
    fs::create_directories(target);
    const fs::path dir = root / "block" / ns;
    fs::create_directories(dir);
    fs::create_directory_symlink(target, dir / "device");
    return dir.string();
  }
};
}  // namespace

TEST(SmartLinux, NvmeControllerWithoutMultipath) {
  fake_sysfs sys;
  const std::string ns = sys.block("nvme0n1", sys.root / "devices" / "pci0000:00" / "nvme" / "nvme0");
  EXPECT_EQ(smart_check::linux_source::nvme_controller_of(ns), "nvme0");
}

TEST(SmartLinux, NvmeControllerBehindNativeMultipath) {
  // nvme1n1 is the head of subsystem 1, served by controllers nvme2 and nvme10:
  // the name's "nvme1" is not a controller at all.
  fake_sysfs sys;
  const fs::path subsys = sys.root / "devices" / "virtual" / "nvme-subsystem" / "nvme-subsys1";
  const std::string ns = sys.block("nvme1n1", subsys);
  fs::create_directories(sys.root / "ctrl" / "nvme10");
  fs::create_directories(sys.root / "ctrl" / "nvme2");
  fs::create_directory_symlink(sys.root / "ctrl" / "nvme10", subsys / "nvme10");
  fs::create_directory_symlink(sys.root / "ctrl" / "nvme2", subsys / "nvme2");
  fs::create_directories(subsys / "nvme1n1");  // namespaces are listed there too
  EXPECT_EQ(smart_check::linux_source::nvme_controller_of(ns), "nvme2");
}

TEST(SmartLinux, NvmeControllerUnknownShape) {
  fake_sysfs sys;
  EXPECT_EQ(smart_check::linux_source::nvme_controller_of((sys.root / "block" / "missing").string()), "");
  const std::string ns = sys.block("nvme0n1", sys.root / "devices" / "something-else");
  EXPECT_EQ(smart_check::linux_source::nvme_controller_of(ns), "");
}

TEST(CheckDiskLinuxDiskIo, TheDefaultLoadThresholdsAreOnBusyTime) {
  // /proc/diskstats counts the time the disk had something outstanding.
  const disk_io_check::load_thresholds load = disk_io_check::default_load_thresholds();
  EXPECT_EQ(load.warning, "percent_disk_time > 80");
  EXPECT_EQ(load.critical, "percent_disk_time > 95");
}

TEST(CheckDiskLinuxDiskIo, TheTotalsAreThereFromTheFirstSample) {
  disk_io_check::disk_io_data data;
  ASSERT_TRUE(data.fetch());
  long long read_bytes = 0;
  for (const disk_io_check::disk_io &d : data.get()) {
    ASSERT_TRUE(!!d.since_boot) << d.name;
    if (d.name == "_Total") {
      EXPECT_EQ(d.since_boot.value().read_bytes, read_bytes);
      EXPECT_FALSE(!!d.get_busy_time_total());
    } else {
      read_bytes += d.since_boot.value().read_bytes;
      EXPECT_TRUE(!!d.get_busy_time_total()) << d.name;
    }
  }
}
