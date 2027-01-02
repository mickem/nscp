// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Darwin reader for system.pressure. macOS has no pressure stall information,
// and its fault counters (vm_statistics64 `faults`, `pageins`) are not the
// same figure as Linux's major faults, so nothing is published rather than a
// number that reads like one and is not.

#include "pressure.h"

namespace pressure {

std::vector<resource> read_resources() { return std::vector<resource>(); }

const char *unavailable_reason() { return "check_pressure is not supported on macOS, which has no pressure stall information"; }

sample read_pressure() { return sample(); }

}  // namespace pressure
