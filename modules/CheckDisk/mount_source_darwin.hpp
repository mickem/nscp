// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>

// Seams of the macOS mount reader (mount_source_darwin.cpp) that the unit
// tests drive without a mount table.
namespace mount_source {
namespace darwin_source {

// A statfs f_flags word as the option list check_mount compares against:
// `rw` or `ro` first, as Linux lists it, then one name per flag that is set,
// spelled the way mount(8) takes it after -o (nosuid, nodev, noexec, noatime,
// nobrowse, union, ...) plus `local` and `journaled`, which mount(8) prints
// but cannot be asked for. A flag with no name here is left out.
std::string options_from_flags(unsigned long long flags);

}  // namespace darwin_source
}  // namespace mount_source
