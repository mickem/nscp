// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The Unix half of the `system` and `user` nodes: uname(3) for the machine's
// identity and the utmp database (the source `who` reads) for logon sessions.

#include <sys/utsname.h>
#include <utmpx.h>

#include <cstring>
#include <ctime>
#include <string>

#include "ncpa_nodes.hpp"

namespace ncpa {
namespace sysinfo {

system_info gather() {
  system_info out;
  struct utsname name = {};
  if (uname(&name) == 0) {
    out.system = name.sysname;
    out.node = name.nodename;
    out.release = name.release;
    out.version = name.version;
    out.machine = name.machine;
  }
  // NCPA reports Python's platform.processor(), which on Linux is `uname -p`
  // and in practice repeats the architecture.
  out.processor = out.machine;

  // time.tzname: the standard and the daylight-saving name of the local zone.
  tzset();
  if (tzname[0] != nullptr) out.timezone = tzname[0];
  if (tzname[1] != nullptr) out.timezone_dst = tzname[1];
  return out;
}

std::vector<std::string> logged_on_users() {
  std::vector<std::string> out;
  setutxent();
  for (struct utmpx *entry = getutxent(); entry != nullptr; entry = getutxent()) {
    // Only real interactive logins, the same filter `who` applies - otherwise
    // boot records and runlevel changes would be counted as users.
    if (entry->ut_type != USER_PROCESS) continue;
    if (entry->ut_user[0] == '\0') continue;
    out.emplace_back(entry->ut_user, strnlen(entry->ut_user, sizeof(entry->ut_user)));
  }
  endutxent();
  return out;
}

}  // namespace sysinfo
}  // namespace ncpa
