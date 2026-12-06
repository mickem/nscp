// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

// Which modules to suggest, from what the presence probes say is on the host.
//
// The system modules answer `host.services` (the services and whether they
// run) and `host.software` (the installed packages by name); these rules turn
// the two into modules worth enabling, each with the checks in it that apply
// and a sentence saying why. It is code rather than a declaration in every
// module because the rules keep changing as more software is recognised.
//
// It is a library (libs/discovery) rather than part of one caller: the web
// server answers it at GET /api/v2/discovery/recommendations and `nscp
// discovery` prints it and acts on it, and both have to suggest the same
// modules for the same host. It needs nothing either cannot already ask the
// core for - the two probe answers and the module list
// (discovery/discovery_api.hpp gathers them).
//
// A running service is the strong signal. A service in another or an unknown
// state (paused, starting; macOS reports none) is next, then installed
// software, used where the service may be stopped or runs under another name.
// A service reported stopped is the weakest, and still worth saying: a
// stopped SQL Server is one the operator probably wants watched.
//
// Pure: what the host has, and what the agent can load, come in as
// arguments, so the rules are unit tested without a host.
namespace discovery_recommender {

// One thing the recommender recognises.
struct rule {
  std::string module;
  std::vector<std::string> commands;
  // What it is, without an article, for the evidence sentence: "IIS web
  // server" reads "The IIS web server service is running (service W3SVC).".
  std::string what;
  // Service names, compared without case. A trailing `*` matches a prefix
  // (`MSSQL$*` for every named SQL Server instance).
  std::vector<std::string> services;
  // Package names as the platform spells them, compared without case; a
  // trailing `*` matches a prefix (`mysql-server*` for mysql-server-8.0).
  std::vector<std::string> software;
};

// The first rules. Service and package names are the usual ones; each is to
// be checked on a real host as it is relied on.
const std::vector<rule> &rules();

// A module every host wants, suggested whatever the probes say: the basic
// health checks. Listed apart from what was found so a client can tell
// "found on this host" from "always worth having".
struct baseline_rule {
  std::string module;
  std::vector<std::string> commands;
  // The whole sentence shown as the reason.
  std::string why;
};
const std::vector<baseline_rule> &baseline();

// What the presence probes said.
struct observed {
  // Service name -> state (running, stopped, ...; empty when not known).
  std::map<std::string, std::string> services;
  std::set<std::string> software;
};

struct recommendation {
  std::string module;
  bool loaded = false;
  std::vector<std::string> commands;
  std::string evidence;
  // From baseline() rather than from anything found on the host.
  bool baseline = false;
  // Enabled in the configuration, so it is loaded when the agent starts.
  // Not the same as `loaded`: a module loaded by hand is gone at the next
  // restart, and one enabled a moment ago is not loaded until then.
  // recommend() leaves it false; discovery_api::suggest() fills it in.
  bool enabled = false;
};

// One recommendation per rule that matched, in rule order, then the baseline
// modules, all for modules this installation can load (`available`);
// `loaded` says which are loaded now, so accepting one means loading a
// module or only adding checks.
std::vector<recommendation> recommend(const observed &host, const std::function<bool(const std::string &module)> &available,
                                      const std::function<bool(const std::string &module)> &loaded);

// The matching itself, exposed for the tests: a name against a pattern.
bool matches(const std::string &pattern, const std::string &name);

}  // namespace discovery_recommender
