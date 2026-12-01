// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <discovery/recommender.hpp>
#include <functional>
#include <set>
#include <string>
#include <vector>

// Discovery as a caller sees it: the probes, one probe's answer, and the
// modules worth enabling - each as the JSON the REST API answers and, for the
// suggestions, as text for a terminal (libs/discovery).
//
// Shared by the two things that offer it: WEBServer
// (modules/WEBServer/discovery_controller.cpp) and the command line (`nscp
// discovery`, service/discovery_client.cpp). They reach the core differently -
// a module through the plugin API, the command line by holding the core - so
// what they need from it comes in as an `agent`, and everything after that is
// the same code: the same suggestions, the same JSON.
namespace discovery_api {

// What discovery needs from the agent. Each call answers the serialised
// protobuf envelope the core produces, or nothing when it cannot be asked.
struct agent {
  // The probes the loaded modules answer: a PB::Discovery::DiscoveryResponseMessage.
  std::function<std::string()> list;
  // Run one probe; `module` names who answers when several do, and is empty
  // otherwise. A PB::Discovery::DiscoveryResponseMessage.
  std::function<std::string(const std::string &probe, const std::string &module)> run;
  // A serialised PB::Registry::RegistryRequestMessage in, the serialised
  // PB::Registry::RegistryResponseMessage out.
  std::function<std::string(const std::string &request)> registry;
};

// --- The probes -----------------------------------------------------------

// [{name, kind, description, module, instance, url}]; `base` is what a
// probe's name is appended to for its url, and no url is given without one.
std::string list_to_json(const std::string &envelope, const std::string &base);

// The JSON body of a probe answer, or - when the core says the probe could
// not be answered - the HTTP status and plain-text reason to send instead:
// 404 not found, 409 several modules answer (a JSON body naming them), 429
// already running, 500 failed.
struct run_result {
  int code;
  std::string body;
};
run_result run_to_json(const std::string &envelope, const std::string &probe);

// --- The suggestions ------------------------------------------------------

// The module every suggestion depends on: it answers the two presence
// probes. The same name on every platform (modules/CheckSystemUnix builds as
// CheckSystem).
extern const char *const system_module;

// The modules of this installation, by module name (an alias is the same
// module): the ones that can be loaded, the ones loaded now and the ones
// enabled in the configuration.
struct modules {
  std::set<std::string> available, loaded, enabled;
};
modules list_modules(const agent &agent);

struct suggestions {
  std::vector<discovery_recommender::recommendation> found;
  // A presence probe that could not be asked is a note, not an error, so a
  // host without systemd still gets the suggestions its packages support.
  std::vector<std::string> notes;
};

// What one presence probe's answer says about the host, or - when it could
// not be asked - a note saying why.
void observe(const std::string &probe, const std::string &envelope, discovery_recommender::observed &host, std::vector<std::string> &notes);

// Ask the two presence probes and the module list, and work out what to
// suggest. A probe that is running for someone else is waited for (up to ten
// seconds) rather than turned into a note. Without the system module loaded
// there is nothing to go on: the notes say so and only the baseline modules
// are suggested - a caller that can load it (the command line) does so first.
suggestions suggest(const agent &agent);

// {"recommendations": [{module, loaded, enabled, commands, evidence,
// baseline}], "notes": [..]}
std::string to_json(const suggestions &all);

// For a terminal: what was found on the host, then what every host wants,
// each with its state, the reason and its checks; then the notes.
std::string to_text(const suggestions &all);

}  // namespace discovery_api
