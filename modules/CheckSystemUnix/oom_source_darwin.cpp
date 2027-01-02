// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// macOS has no OOM killer that counts its victims.

#include "check_oom.h"

namespace oom_check {

reading read_oom(bool) {
  reading out;
  out.unavailable = "check_oom is not supported on macOS, which keeps no count of processes killed for lack of memory";
  return out;
}

}  // namespace oom_check
