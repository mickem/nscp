// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The macOS mount reader: the mount table and the room on a volume through
// getfsstat(2) / statfs(2), volume names through getattrlist(2). Nothing here
// needs a framework. backing_disk() is in check_disk_io_darwin.cpp, beside the
// IOKit disk statistics reader whose keys it has to produce.
//
// statfs rather than the statvfs(3) the Linux reader uses: macOS keeps
// statvfs's block counts in 32 bits, which a large volume overflows.

#include "mount_source_darwin.hpp"

#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <unistd.h>

#include <cstring>
#include <set>

#include "mount_source.hpp"

namespace mount_source {

namespace darwin_source {

std::string options_from_flags(const unsigned long long flags) {
  std::string out = (flags & MNT_RDONLY) ? "ro" : "rw";
  static const struct {
    unsigned long long flag;
    const char *name;
  } names[] = {
      {MNT_SYNCHRONOUS, "sync"},
      {MNT_NOEXEC, "noexec"},
      {MNT_NOSUID, "nosuid"},
      {MNT_NODEV, "nodev"},
      {MNT_UNION, "union"},
      {MNT_ASYNC, "async"},
      {MNT_QUARANTINE, "quarantine"},
      {MNT_LOCAL, "local"},
      {MNT_QUOTA, "quota"},
      {MNT_DONTBROWSE, "nobrowse"},
      {MNT_IGNORE_OWNERSHIP, "noowners"},
      {MNT_AUTOMOUNTED, "automounted"},
      {MNT_JOURNALED, "journaled"},
      {MNT_NOUSERXATTR, "nouserxattr"},
      {MNT_NOATIME, "noatime"},
  };
  for (const auto &n : names) {
    if (flags & n.flag) {
      out += ",";
      out += n.name;
    }
  }
  return out;
}

}  // namespace darwin_source

bool read_mounts(std::vector<mount_entry> &mounts) {
  // MNT_NOWAIT: what the kernel already knows about each mount, without
  // asking the filesystem again - so a dead network mount does not stall the
  // listing. The count can change between the two calls; a few spare slots
  // cover a mount that appears in between.
  const int count = getfsstat(nullptr, 0, MNT_NOWAIT);
  if (count < 0) return false;
  std::vector<struct statfs> table(static_cast<std::size_t>(count) + 8);
  const int got = getfsstat(table.data(), static_cast<int>(table.size() * sizeof(struct statfs)), MNT_NOWAIT);
  if (got < 0) return false;
  for (int i = 0; i < got; ++i) {
    const struct statfs &fs = table[static_cast<std::size_t>(i)];
    mount_entry e;
    e.device = fs.f_mntfromname;
    e.mountpoint = fs.f_mntonname;
    e.fstype = fs.f_fstypename;
    e.flags = fs.f_flags;
    e.options = darwin_source::options_from_flags(e.flags);
    mounts.push_back(e);
  }
  return true;
}

// Kernel interfaces by type, and everything the system itself hides from the
// Finder by flag. That flag is what tells the APFS volumes apart, which are
// all `apfs`: the sealed system volume at `/` is listed, while the volumes
// that share its container - Data, Preboot, VM, Update, the simulator and
// translocation images - are MNT_DONTBROWSE. They report the container's
// free space, as `/` does, so listing them would show one disk several times.
bool is_pseudo_fs(const mount_entry &mount) {
  static const std::set<std::string> pseudo = {"devfs", "autofs", "fdesc", "volfs", "nullfs"};
  if (pseudo.count(mount.fstype) > 0) return true;
  return (mount.flags & MNT_DONTBROWSE) != 0;
}

// Local or not is a flag here rather than a list of network filesystem types.
fs_kind classify_fs(const mount_entry &mount) {
  static const std::set<std::string> cdrom = {"cd9660", "udf", "cddafs"};
  if (cdrom.count(mount.fstype)) return kind_cdrom;
  if ((mount.flags & MNT_LOCAL) == 0) return kind_remote;
  return kind_fixed;
}

bool read_space(const std::string &path, space &out) {
  struct statfs fs;
  if (statfs(path.c_str(), &fs) != 0) return false;
  const unsigned long long block = fs.f_bsize;
  out.total = static_cast<unsigned long long>(fs.f_blocks) * block;
  out.free = static_cast<unsigned long long>(fs.f_bfree) * block;
  out.user_free = static_cast<unsigned long long>(fs.f_bavail) * block;
  out.inodes_total = static_cast<unsigned long long>(fs.f_files);
  out.inodes_free = static_cast<unsigned long long>(fs.f_ffree);
  out.read_only = (fs.f_flags & MNT_RDONLY) != 0;
  return true;
}

// A device node has one name here: there is no by-label or mapper link to
// resolve, so the mount table's own spelling is the canonical one - for a
// node that is there, as on Linux.
std::string canonical_device(const std::string &device) {
  static const std::string prefix = "/dev/";
  if (device.compare(0, prefix.size(), prefix) != 0) return "";
  if (access(device.c_str(), F_OK) != 0) return "";
  return device;
}

namespace {

// The volume's name, as the Finder shows it. Empty when the filesystem does
// not keep one or does not answer.
std::string volume_name(const std::string &mountpoint) {
  struct attrlist request;
  std::memset(&request, 0, sizeof(request));
  request.bitmapcount = ATTR_BIT_MAP_COUNT;
  request.volattr = ATTR_VOL_INFO | ATTR_VOL_NAME;
  // What getattrlist returns for this request: the length of the whole
  // answer in four bytes, then a reference to the name, then the name's bytes
  // at attr_dataoffset from the reference itself. Read out of a plain buffer,
  // and refuse an offset or a length that would leave it.
  char answer[sizeof(u_int32_t) + sizeof(attrreference_t) + MAXPATHLEN];
  std::memset(answer, 0, sizeof(answer));
  if (getattrlist(mountpoint.c_str(), &request, answer, sizeof(answer), 0) != 0) return "";
  attrreference_t name;
  std::memcpy(&name, answer + sizeof(u_int32_t), sizeof(name));
  if (name.attr_dataoffset < 0) return "";
  const std::size_t begin = sizeof(u_int32_t) + static_cast<std::size_t>(name.attr_dataoffset);
  if (begin >= sizeof(answer)) return "";
  std::size_t length = name.attr_length;
  if (length > sizeof(answer) - begin) length = sizeof(answer) - begin;
  return std::string(answer + begin, strnlen(answer + begin, length));
}

}  // namespace

// Asked of each local volume. Not of a remote one: this is a call into the
// filesystem, and a dead server would hang it.
std::map<std::string, std::string> read_labels() {
  std::map<std::string, std::string> labels;
  std::vector<mount_entry> mounts;
  if (!read_mounts(mounts)) return labels;
  for (const mount_entry &m : mounts) {
    if ((m.flags & MNT_LOCAL) == 0) continue;
    const std::string device = canonical_device(m.device);
    if (device.empty() || labels.count(device) > 0) continue;
    const std::string name = volume_name(m.mountpoint);
    if (!name.empty()) labels[device] = name;
  }
  return labels;
}

}  // namespace mount_source
