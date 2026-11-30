// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>
#include <vector>

namespace nscapi {
namespace discovery {
class response;
}
}  // namespace nscapi

// The SQL Server instances installed on this machine, for the `mssql.instances`
// discovery probe: what fills the server field on the CheckMSSQL page.
//
// Read from where SQL Server Setup registers them - the `Instance Names\SQL`
// key under HKLM\SOFTWARE\Microsoft\Microsoft SQL Server, in both the 64- and
// the 32-bit registry views - with each instance's version and edition from
// its own `<instance id>\Setup` key. No connection is made and no login is
// used: this is what is installed, not what a login can reach, so it answers
// before CheckMSSQL is configured at all.
namespace mssql_instances {

struct instance {
  std::string name;  // MSSQLSERVER for the default instance, SQLEXPRESS, …
  std::string id;    // the instance id Setup assigns: MSSQL16.SQLEXPRESS
  std::string version;
  std::string edition;
};

// What the `hostname` setting takes to reach an instance on this machine:
// `localhost` for the default instance, `localhost\NAME` for a named one.
inline std::string server_for(const std::string &name) {
  if (name.empty() || name == "MSSQLSERVER") return "localhost";
  return "localhost\\" + name;
}

// The instances registered on this machine. Windows only; throws on a
// registry failure other than "no SQL Server installed", which is an empty
// list.
std::vector<instance> installed();

// One record per instance: the server to connect to as the id, then the
// instance name, its Setup id, version and edition.
void describe(const std::vector<instance> &instances, nscapi::discovery::response &out);

}  // namespace mssql_instances
