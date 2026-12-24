// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The Linux mount reader: the mount table through mntent(3) over /proc/mounts,
// room through statvfs(3), labels from the links udev keeps under
// /dev/disk/by-label. backing_disk() is in check_disk_io_linux.cpp, beside the
// /proc/diskstats reader whose keys it has to produce.

#include <dirent.h>
#include <limits.h>
#include <mntent.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/statvfs.h>

#include <set>

#include "mount_source.hpp"
#include "storage_facts.hpp"

namespace mount_source {

bool read_mounts(std::vector<mount_entry> &mounts) {
  FILE *fp = setmntent("/proc/mounts", "r");
  if (!fp) fp = setmntent("/etc/mtab", "r");
  if (!fp) return false;
  struct mntent ent;
  char buf[4096];
  while (getmntent_r(fp, &ent, buf, sizeof(buf)) != nullptr) {
    mount_entry e;
    e.device = ent.mnt_fsname ? ent.mnt_fsname : "";
    e.mountpoint = ent.mnt_dir ? ent.mnt_dir : "";
    e.fstype = ent.mnt_type ? ent.mnt_type : "";
    e.options = ent.mnt_opts ? ent.mnt_opts : "";
    mounts.push_back(e);
  }
  endmntent(fp);
  return true;
}

// On Linux the filesystem type alone decides both of these.
bool is_pseudo_fs(const mount_entry &mount) {
  static const std::set<std::string> pseudo = {"proc", "sysfs", "cgroup", "cgroup2", "devtmpfs", "devpts", "mqueue", "hugetlbfs", "debugfs", "tracefs",
                                               "securityfs", "pstore", "bpf", "configfs", "fusectl", "autofs", "binfmt_misc", "rpc_pipefs", "nsfs", "efivarfs",
                                               "ramfs", "selinuxfs", "fuse.gvfsd-fuse", "fuse.portal", "overlay", "tmpfs", "sysvfs",
                                               // Read-only image mounts (snap packages): always 100% full by design.
                                               "squashfs", "fuse.snapfuse"};
  return pseudo.count(mount.fstype) > 0;
}

fs_kind classify_fs(const mount_entry &mount) {
  const std::string &fstype = mount.fstype;
  static const std::set<std::string> remote = {"nfs", "nfs4", "cifs", "smbfs", "smb3", "ncpfs", "afs", "9p", "fuse.sshfs", "glusterfs", "ceph", "beegfs"};
  static const std::set<std::string> ramdisk = {"tmpfs", "ramfs", "devtmpfs"};
  static const std::set<std::string> cdrom = {"iso9660", "udf"};
  if (remote.count(fstype)) return kind_remote;
  if (ramdisk.count(fstype)) return kind_ramdisk;
  if (cdrom.count(fstype)) return kind_cdrom;
  return kind_fixed;
}

bool read_space(const std::string &path, space &out) {
  struct statvfs vfs;
  if (statvfs(path.c_str(), &vfs) != 0) return false;
  const unsigned long long block = vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize;
  out.total = static_cast<unsigned long long>(vfs.f_blocks) * block;
  out.free = static_cast<unsigned long long>(vfs.f_bfree) * block;
  out.user_free = static_cast<unsigned long long>(vfs.f_bavail) * block;
  out.inodes_total = static_cast<unsigned long long>(vfs.f_files);
  out.inodes_free = static_cast<unsigned long long>(vfs.f_ffree);
  out.read_only = (vfs.f_flag & ST_RDONLY) != 0;
  return true;
}

// realpath(), so `/dev/mapper/vg-root` in /proc/mounts and the `../../dm-0` a
// by-label link points at compare equal.
std::string canonical_device(const std::string &device) {
  if (device.empty() || device[0] != '/') return "";
  char resolved[PATH_MAX];
  if (realpath(device.c_str(), resolved) == nullptr) return "";
  return resolved;
}

// udev keeps the labels as symlinks under /dev/disk/by-label, which is what
// `lsblk` reads too - without forking blkid, and without needing the
// privileges it would.
std::map<std::string, std::string> read_labels() {
  std::map<std::string, std::string> labels;
  const std::string folder = "/dev/disk/by-label/";
  DIR *dir = opendir(folder.c_str());
  if (dir == nullptr) return labels;
  while (const struct dirent *entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (name == "." || name == "..") continue;
    const std::string device = canonical_device(folder + name);
    if (!device.empty()) labels[device] = storage_facts::decode_udev_label(name);
  }
  closedir(dir);
  return labels;
}

}  // namespace mount_source
