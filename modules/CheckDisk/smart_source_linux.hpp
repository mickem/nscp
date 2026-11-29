// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>

// Seams of the Linux SMART reader (smart_source_linux.cpp) that the unit
// tests drive against a fake sysfs tree.
namespace smart_check {
namespace linux_source {

// The NVMe controller (nvme0, nvme3, ...) to send the health-log command to for
// the namespace whose /sys/block directory is `namespace_dir`. Without native
// multipath the namespace's `device` link is the controller itself; with it,
// the namespace is a subsystem head (nvmeXnY, where X numbers the subsystem,
// not the controller) and `device` leads to nvme-subsysN, which lists its
// controllers - any of them reaches the same drive, so the first one is used.
// Empty when neither shape is found.
std::string nvme_controller_of(const std::string &namespace_dir);

}  // namespace linux_source
}  // namespace smart_check
