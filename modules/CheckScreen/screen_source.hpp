// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>
#include <vector>

#include "screen_checks.hpp"

namespace check_screen {

struct launch_options {
  std::string helper_path;  // nscp-screen-helper.exe
  std::string root_path;    // working directory for the helper
  unsigned int timeout = 30;
};

// Start the capture helper where it can see the console's desktop and return
// what it wrote.
//
// From a service (session 0) that means inside the console session, as the
// user logged in there: WTSQueryUserToken + CreateProcessAsUser, the same
// mechanism CheckExternalScripts uses for its `session` option, which needs
// the agent to run as LocalSystem (the default install). When the agent
// already runs in the console session - `nscp test`, `nscp screen` typed at
// the kiosk - the helper is simply started there.
//
// no_session when nobody is logged in at the console (or the console is
// attached to no session at all, as while it switches users); failed for
// anything else, with the reason.
helper_run run_helper(const launch_options &options, const std::vector<std::string> &args);

}  // namespace check_screen
