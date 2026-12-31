// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include "disk_io_rates.hpp"

// The IOKit half of check_disk_io_darwin.cpp, named so its unit test can ask
// the registry directly.
namespace disk_io_check {
namespace darwin_source {

// The statistics of every block storage driver that has a disk on it, by the
// disk's BSD name (`disk0`). False when the registry could not be asked.
bool read_counters(rates::sample &out);

}  // namespace darwin_source
}  // namespace disk_io_check
