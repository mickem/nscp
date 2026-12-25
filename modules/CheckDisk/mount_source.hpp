// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

// The mounted filesystems of a Unix host: which there are, what kind each is
// and how much room it has. Everything in CheckDisk that walks the mount
// table - check_drivesize, check_mount, the disk_free collector and the
// volume facts - reads it through here, so a platform is ported by writing
// one reader: mount_source_linux.cpp is mntent(3) over /proc/mounts and
// statvfs(3), and a Darwin one is getfsstat(2).
namespace mount_source {

struct mount_entry {
  std::string device;      // what is mounted: /dev/sda1, server:/export, tmpfs
  std::string mountpoint;  // where
  std::string fstype;
  std::string options;  // comma separated, as the mount table spells them
  // The kernel's own flags for the mount, where the platform keeps what the
  // strings above do not say: on macOS, whether a volume is local and whether
  // it is one the system hides (MNT_LOCAL, MNT_DONTBROWSE). They belong to the
  // reader that filled them in and mean nothing outside it; 0 on Linux, where
  // the filesystem type says it all.
  unsigned long long flags = 0;
};

// The mount table, in the order the kernel lists it. False when it could not
// be read at all, which is not the same thing as a host with nothing mounted.
bool read_mounts(std::vector<mount_entry> &mounts);

// A mount that is not storage anyone monitors: kernel interfaces (proc,
// sysfs), memory-backed ones, and read-only images that are full by design.
// These are left out when every drive is asked for. Both this and
// classify_fs() take the whole entry, because what decides it is not the same
// field everywhere: the type on Linux, the flags and the mount point on macOS,
// where the hidden system volumes are all `apfs`.
bool is_pseudo_fs(const mount_entry &mount);

// Whether a filesystem type is one of `types`: by its whole name, or by the
// part before its first dot, so `fuse` covers `fuse.sshfs`.
inline bool type_in(const std::string &fstype, const std::vector<std::string> &types) {
  const std::string family = fstype.substr(0, fstype.find('.'));
  for (const std::string &t : types) {
    if (t == fstype || t == family) return true;
  }
  return false;
}

// The mounts check_drivesize lists for drive=* (every_mount false) or
// drive=all-mounts (true), in the order of the table, once per mount point,
// and none of a type in exclude_types. drive=* leaves the pseudo filesystems
// out. drive=all-mounts keeps them, but only where the mount point is a
// directory: a namespace file bind-mounted under /run/netns holds no files.
// is_directory is asked only about a mount whose type is not excluded, so an
// excluded mount (an automounter's) is never looked into.
inline std::vector<mount_entry> select_mounts(const std::vector<mount_entry> &mounts, const bool every_mount, const std::vector<std::string> &exclude_types,
                                              const std::function<bool(const std::string &)> &is_directory) {
  std::vector<mount_entry> out;
  std::set<std::string> seen;
  for (const mount_entry &m : mounts) {
    if (type_in(m.fstype, exclude_types)) continue;
    if (every_mount ? !is_directory(m.mountpoint) : is_pseudo_fs(m)) continue;
    if (!seen.insert(m.mountpoint).second) continue;
    out.push_back(m);
  }
  return out;
}

// What a mount says about the drive under it, as the `type` keyword of
// check_drivesize spells it on every platform.
enum fs_kind { kind_fixed, kind_remote, kind_ramdisk, kind_cdrom };
fs_kind classify_fs(const mount_entry &mount);

// The room on the filesystem holding `path`, in bytes and inodes.
struct space {
  unsigned long long total = 0;
  unsigned long long free = 0;       // unused, including what is reserved for root
  unsigned long long user_free = 0;  // available to an unprivileged user
  unsigned long long inodes_total = 0;
  unsigned long long inodes_free = 0;
  bool read_only = false;
};

// False when the filesystem does not answer (a path that is not there, a
// mount the agent may not look into). This is a call into the filesystem, so
// it hangs for as long as a dead network mount does.
bool read_space(const std::string &path, space &out);

// The canonical name of a device node, so two spellings of one device compare
// equal (/dev/mapper/vg-root and the dm-0 it links to). Empty for something
// that is not a device path, or one that does not resolve.
std::string canonical_device(const std::string &device);

// Filesystem labels, keyed by canonical_device().
std::map<std::string, std::string> read_labels();

// The whole physical disk under a mounted device, spelled as the disk I/O
// reader keys its rows (`sda` for /dev/sda1 or for an LVM volume on it,
// `disk0` for an APFS volume of a container on it), so
// free space can be joined to the I/O of the disk it lives on. Empty when
// there is none to name: a remote mount, a pool spanning several disks.
// Defined beside the disk statistics reader (check_disk_io_<platform>.cpp)
// rather than the mount reader, because its key space is what it has to match.
std::string backing_disk(const std::string &device);

}  // namespace mount_source
