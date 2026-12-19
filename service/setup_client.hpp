// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <discovery/setup.hpp>
#include <string>
#include <vector>

#include "discovery_client.hpp"

namespace nsclient_core {

struct setup_options {
  // The monitoring system (discovery_setup::targets()); asked for when
  // prompting, required otherwise.
  std::string target;
  // suggested, none, or module names separated by commas.
  std::string modules = "suggested";
  // recommended, all, none, or proposal ids separated by commas.
  std::string checks = "recommended";
  // key=value answers to the target's questions.
  std::vector<std::string> set;
  bool dry_run = false;
  bool yes = false;
  bool json = false;
  // Ask for what was not given. On by default at a terminal.
  bool interactive = false;
};

// `nscp setup`: the setup wizard from the command line - pick the monitoring
// system, pick the modules, accept suggested checks - and the one command
// that writes what it works out. The plan is made by libs/discovery
// (discovery/setup.hpp), so the web UI can give the same plan for the same
// host and the same answers.
//
// It runs on the agent `nscp discovery` boots (discovery_client): the modules
// the configuration enables, the system module, and the suggested modules
// loaded for the run so each can report the facts the checks are worked out from.
//
// Nothing is written before the whole change has been shown: without --yes
// (or a "y" at the prompt) the plan is printed and the configuration is left
// as it was.
class setup_client {
  discovery_client& discovery_;

  discovery_setup::host host() const;

 public:
  explicit setup_client(discovery_client& discovery) : discovery_(discovery) {}

  // Each answers the process exit code.
  int run(setup_options options);
  static int list_targets(bool json);
  // The definitions the monitoring server needs for what the configuration
  // delivers to `target`, as text to paste.
  int export_definitions(const std::string& target);
};
}  // namespace nsclient_core
