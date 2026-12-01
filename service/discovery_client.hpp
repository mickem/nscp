// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <discovery/discovery_api.hpp>
#include <string>

#include "NSClient++.h"

namespace nsclient_core {

// `nscp discovery`: the discovery API (/api/v2/discovery) from the command
// line - list the probes, run one, show the modules worth enabling on this
// host, and enable them. What is answered is worked out by the code the web
// server uses (libs/discovery), so both say the same about the same host.
//
// It boots an agent of its own for the one command: the modules the
// configuration enables, plus the system module (CheckSystem) when it is not
// among them. The suggestions are worked out from what CheckSystem's two
// presence probes say is installed and running, so without it there would be
// nothing to suggest from - on a fresh install above all, which is where
// `--enable-suggested` is most useful. Loading it this way changes nothing in
// the configuration; whether it ends up enabled is `--enable-suggested`'s
// business, like any other module.
class discovery_client {
  std::shared_ptr<NSClient> core_;
  bool started_;
  // Whether the system module had to be loaded for this run: it is then
  // loaded without being enabled, which no other module can be here.
  bool loaded_system_module_;

  discovery_api::agent agent() const;

 public:
  explicit discovery_client(std::shared_ptr<NSClient> core);
  ~discovery_client();

  bool started() const { return started_; }

  // Each answers the process exit code: 0, or 1 when the command could not
  // be answered - for the two suggestion commands, when neither presence
  // probe could be asked, so nothing about the host was looked at.
  int list(bool json);
  int run(const std::string& probe, const std::string& module, bool json);
  int suggest(bool json);
  // Enable every suggested module that the configuration says nothing about
  // yet, and save. One it disables explicitly is left alone. The running
  // service picks them up when it is restarted.
  int enable_suggested();
};
}  // namespace nsclient_core
