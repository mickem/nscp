// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <RegexController.h>
#include <StreamResponse.h>

#include <nscapi/nscapi_core_wrapper.hpp>
#include <string>
#include <vector>

#include "discovery_recommender.hpp"
#include "session_manager_interface.hpp"

// Discovery: named probes an administrator asks about this host, answered at
// once and kept nowhere (libs/protobuf/discovery.proto).
//
//   GET  /api/v2/discovery           the probes the loaded modules answer
//   POST /api/v2/discovery/<probe>   run one, answer its records
//        ?module=<alias or name>     which module answers, when several do
//   GET  /api/v2/discovery/recommendations
//                                    modules worth enabling, from what the
//                                    presence probes say is on the host
//
// Every route sits behind `discovery.run`, which only the `full` role (`*`) holds:
// what runs on a host and what a stored login can see is more than an
// inventory reader should learn, so `facts.get` does not imply it. A probe
// takes no arguments - the module's saved settings decide what it reads. The
// one thing a caller may say is `module`, which picks *whose* saved settings
// when a module is loaded twice; the body and every other parameter are
// ignored on purpose.
//
// Deliberately apart from /api/v2/facts next door: nothing a probe returns is
// written to the fact document, a state report or a fleet upload.
class discovery_controller : public Mongoose::RegexpController {
  std::shared_ptr<session_manager_interface> session;
  const nscapi::core_wrapper *core;
  const unsigned int plugin_id;

 public:
  discovery_controller(int version, std::shared_ptr<session_manager_interface> session, const nscapi::core_wrapper *core, unsigned int plugin_id);

  void list_probes(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response);
  void run_probe(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response);
  void recommendations(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response);

  // The two answers rendered for the browser, from the serialised
  // PB::Discovery::DiscoveryResponseMessage the core returns. Static and
  // public so the JSON contract is tested without a server.
  static std::string render_list(const std::string &envelope, const std::string &base);
  // The JSON body of a probe answer, or - when the core says the probe could
  // not be answered - the HTTP status and plain-text reason to send instead.
  struct run_result {
    int code;
    std::string body;
  };
  static run_result render_run(const std::string &envelope, const std::string &probe);
  // What one presence probe's answer says about the host, or - when it could
  // not be asked - a note saying why.
  static void observe(const std::string &probe, const std::string &envelope, discovery_recommender::observed &host, std::vector<std::string> &notes);
  // {"recommendations": [{module, loaded, commands, evidence, baseline}],
  //  "notes": [..]}:
  // a presence probe that could not be asked is a note, not an error, so a
  // host without systemd still gets the suggestions its packages support.
  static std::string render_recommendations(const std::vector<discovery_recommender::recommendation> &found, const std::vector<std::string> &notes);
};
