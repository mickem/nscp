// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Disk I/O on macOS: not read yet. The counters are in IOKit
// (IOBlockStorageDriver's Statistics dictionary), and so is the walk from a
// mounted APFS volume to the physical disk under its container; until that
// reader exists this says so, the collector samples free space only, and
// check_disk_health reports space without the I/O of the disk under it.

#include <string>

#include "check_disk_io.hpp"
#include "mount_source.hpp"

namespace disk_io_check {

std::string unavailable_reason() { return "check_disk_io has no disk statistics reader on macOS yet"; }

// Never called while unavailable_reason() is set; a caller that does anyway
// gets "nothing collected", not an empty set of disks that looks like data.
bool disk_io_data::fetch(const threads::stop_signal *) {
  stored_data_ = false;
  return false;
}

}  // namespace disk_io_check

namespace disk_device_check {
// Physical-disk device state is a Windows Storage-namespace concept.
devices_type query() { return {}; }
}  // namespace disk_device_check

// No disk I/O rows to join a volume to yet, so no key to name.
std::string mount_source::backing_disk(const std::string &) { return ""; }
