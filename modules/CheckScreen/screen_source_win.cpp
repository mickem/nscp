// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <windows.h>

#include <boost/filesystem.hpp>
#include <error/error.hpp>
#include <process/execute_process.hpp>
#include <str/xtos.hpp>
#include <win/sysinfo/win_sysinfo.hpp>

#include "screen_source.hpp"

namespace check_screen {

namespace {

// WTSGetActiveConsoleSessionId's answer while no session is attached to the
// physical console (during a session switch).
const DWORD kNoConsoleSession = 0xFFFFFFFF;

struct token_closer {
  HANDLE h = nullptr;
  ~token_closer() {
    if (h != nullptr) CloseHandle(h);
  }
};

helper_run failure(const helper_run::status_type status, const std::string &message) {
  helper_run r;
  r.status = status;
  r.message = message;
  return r;
}

}  // namespace

helper_run run_helper(const launch_options &options, const std::vector<std::string> &args) {
  boost::system::error_code ec;
  if (!boost::filesystem::exists(boost::filesystem::path(options.helper_path), ec))
    return failure(helper_run::failed, "The capture helper is missing: " + options.helper_path);

  const DWORD console = windows::winapi::WTSGetActiveConsoleSessionId();
  if (console == kNoConsoleSession) return failure(helper_run::no_session, std::string(kNoSession) + ": no session is attached to the console");

  DWORD own = 0;
  if (!ProcessIdToSessionId(GetCurrentProcessId(), &own)) own = kNoConsoleSession;

  std::string session;
  if (own != console) {
    // Probed here rather than left to the launcher, which would only say
    // that it failed: ERROR_NO_TOKEN is the documented "nobody is logged on
    // to this session" answer, and that is the no-session contract, not an
    // error. Anything else (ERROR_PRIVILEGE_NOT_HELD: the agent is not
    // LocalSystem) is a setup problem the operator has to see.
    token_closer token;
    BOOL got = FALSE;
    DWORD error = 0;
    try {
      got = windows::winapi::WTSQueryUserToken(console, &token.h);
      if (!got) error = GetLastError();
    } catch (const std::exception &e) {
      return failure(helper_run::failed, std::string("Cannot reach the console session: ") + e.what());
    }
    if (!got) {
      if (error == ERROR_NO_TOKEN) return failure(helper_run::no_session, std::string(kNoSession) + ": nobody is logged in at the console");
      return failure(helper_run::failed, "Cannot start the capture helper in the console session (session " + str::xtos(console) +
                                             "): " + error::lookup::last_error(error) +
                                             ". The agent has to run as LocalSystem to reach another session.");
    }
    session = "console";
  }

  std::vector<std::string> argv;
  argv.push_back(options.helper_path);
  argv.insert(argv.end(), args.begin(), args.end());
  std::string command = options.helper_path;
  for (const std::string &a : args) command += " " + a;

  process::exec_arguments exec(options.root_path, command, options.timeout, "utf8", session, false, false, false);
  exec.alias = "screen capture helper";
  exec.argv = argv;
  // A process started into another session from a service otherwise gets the
  // service's window station, which does not exist there: it would start
  // without a desktop to capture.
  if (!session.empty()) exec.desktop = "winsta0\\default";

  helper_run r;
  std::string output;
  process::execute_process(exec, output);
  // The exit code says nothing the output does not: the helper always
  // writes a complete answer (a `failure` record when it fails), and when
  // it could not be started or was killed the launcher's message is in
  // `output`, which the parser then reports.
  r.status = helper_run::ok;
  r.output = output;
  return r;
}

}  // namespace check_screen
