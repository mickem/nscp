// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The free-space half of the collector on Unix: one row per real mount, from
// the platform's mount reader (mount_source.hpp). The disk I/O half is per
// kernel and lives in check_disk_io_<platform>.cpp.

#include <sys/stat.h>

#include <set>
#include <string>
#include <vector>

#include "check_disk_io.hpp"
#include "mount_source.hpp"

namespace disk_free_check {

bool disk_free_data::fetch() {
  std::vector<mount_source::mount_entry> mounts;
  if (!mount_source::read_mounts(mounts)) return false;
  drives_type tmp;
  std::set<std::string> seen;
  for (const mount_source::mount_entry &m : mounts) {
    if (m.mountpoint.empty() || mount_source::is_pseudo_fs(m.fstype)) continue;
    if (!seen.insert(m.mountpoint).second) continue;

    mount_source::space space;
    if (!mount_source::read_space(m.mountpoint, space)) continue;
    disk_free d;
    d.name = m.mountpoint;
    d.source = m.device;
    d.device = mount_source::backing_disk(d.source);
    // A ZFS dataset is `<pool>[/<dataset>...]`.
    if (m.fstype == "zfs") d.pool = d.source.substr(0, d.source.find('/'));
    struct stat st;
    if (stat(m.mountpoint.c_str(), &st) == 0) d.fs_id = static_cast<unsigned long long>(st.st_dev);
    d.total = static_cast<long long>(space.total);
    d.free = static_cast<long long>(space.free);
    d.user_free = static_cast<long long>(space.user_free);
    tmp.push_back(d);
  }
  set(tmp);
  return true;
}

}  // namespace disk_free_check
