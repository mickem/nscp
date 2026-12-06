// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <discovery/presence.hpp>
#include <vector>

#include "systemd_units_linux.hpp"

namespace presence {
// The services systemd knows, with whether each runs, read through `run`
// (systemctl without its own name) so it is tested without systemd.
std::vector<service> systemd_services(const systemd_units::command_runner &run);
}  // namespace presence
