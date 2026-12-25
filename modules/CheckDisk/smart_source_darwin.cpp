// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// check_smart on macOS: no reader yet. SMART is reached through IOKit plug-ins
// here (ATASMARTLib, and an NVMe one that is not in the public SDK), so the
// check reports itself unavailable rather than an empty - and therefore
// healthy looking - set of drives. The reader is only asked once the options
// have parsed, so `help`, `show-query` and a mistyped option still answer as
// they do everywhere else.

#include <stdexcept>

#include "smart_data.hpp"

namespace smart_check {

std::vector<smart_drive> read_drives() { throw std::runtime_error("check_smart has no SMART reader on macOS yet"); }

}  // namespace smart_check
