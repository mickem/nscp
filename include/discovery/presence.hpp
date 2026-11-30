// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <facts/software_facts.hpp>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <set>
#include <string>
#include <vector>

// The two presence probes the system modules answer - what is installed and
// what runs on this host - which is what the recommender reads to suggest
// modules (modules/WEBServer/discovery_recommender.hpp).
//
//   host.software  one record per installed package: id = the package name
//                  check_installed_software calls `name`, with its version
//                  and publisher.
//   host.services  one record per service: id = the name check_service
//                  calls `name` (the SCM name on Windows, the systemd Id
//                  without .service on Linux), with its display name, start
//                  type and - unlike the `services` fact set, which leaves
//                  it out on purpose - its state, since "is it running" is
//                  the strong signal.
//
// The readers are the ones the checks and the fact sets already use; the
// record builders are shared here so every platform answers in one shape.
namespace presence {

struct service {
  std::string name;
  std::string display_name;
  std::string start_type;
  // running, stopped, ... as check_service spells it; empty when the
  // platform reader does not know (launchd).
  std::string state;
};

// The services on this host. Implemented per platform by the module that
// answers host.services; throws when the platform's service manager cannot
// be read.
std::vector<service> services();

inline void describe_services(const std::vector<service> &services, nscapi::discovery::response &out) {
  std::set<std::string> seen;
  for (const service &s : services) {
    if (s.name.empty() || !seen.insert(s.name).second) continue;
    out.record(s.name).value("display_name", s.display_name).value("start_type", s.start_type).value("state", s.state);
  }
}

// One record per package name: a name installed twice (two versions, two
// architectures) is present once, with the first version read.
inline void describe_software(const std::vector<software_facts::package> &packages, nscapi::discovery::response &out) {
  std::set<std::string> seen;
  for (const software_facts::package &p : packages) {
    if (p.name.empty() || !seen.insert(p.name).second) continue;
    out.record(p.name).value("version", p.version).value("publisher", p.publisher).value("source", p.source);
  }
}

}  // namespace presence
