// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <map>
#include <memory>
#include <nscapi/nscapi_facts_helper.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <string>
#include <utility>
#include <vector>

// How a module answers discovery probes.
//
// A probe is a named question an administrator asks about this host - "which
// performance counters are there", "which databases can the saved login see" -
// answered at once and kept nowhere (libs/protobuf/discovery.proto says why it
// is not a fact set). A module declares the probes it answers in module.json:
//
//   "discovery": {
//     "pdh.counters": { "kind": "detail", "description": "Performance counters on this host" }
//   }
//
// and implements one method, which the generated glue calls only for a probe
// the module declared:
//
//   void CheckSystem::fetchDiscovery(const nscapi::discovery::request &req, nscapi::discovery::response &out) {
//     if (req.probe() == "pdh.counters") {
//       for (const auto &c : counters) out.record(c.path).value("object", c.object).value("counter", c.name);
//     }
//   }
//
// The glue answers LIST from the declaration itself, catches what the method
// throws and reports it as a failed probe, so the method only has to read.
//
// A probe takes no arguments on purpose: what it reads is decided by the
// module's saved settings, never by the caller, so discovery cannot be turned
// into a way to point the agent's login at a server of the caller's choosing.
//
// The records are built with the facts builder (nscapi_facts_helper.hpp), so a
// probe answer has exactly the shape a list of fact records has: every record
// carries an `id`, keys follow the document rules, an empty string is not a
// value.
namespace nscapi {
namespace discovery {

// What the core asks.
class request {
 public:
  // Parses a serialised PB::Discovery::DiscoveryRequestMessage. An unparseable
  // or empty one reads as LIST, which runs nothing.
  explicit request(const std::string &buffer) {
    PB::Discovery::DiscoveryRequestMessage message;
    if (!message.ParseFromString(buffer) || message.payload_size() == 0) return;
    run_ = message.payload(0).command() == PB::Discovery::DiscoveryRequestMessage::Request::RUN;
    probe_ = message.payload(0).probe();
  }

  bool is_list() const { return !run_; }
  bool is_run() const { return run_; }
  // The probe to run; empty for LIST.
  const std::string &probe() const { return probe_; }

 private:
  bool run_ = false;
  std::string probe_;
};

// What a module answers.
class response {
 public:
  response()
      : problems_(std::make_shared<std::map<std::string, std::string>>()),
        records_(std::make_shared<facts::detail::node>(facts::detail::node::kind::array, "records", problems_)) {}

  // One record of the answer. The id is what the module would call the thing
  // elsewhere - a counter path, a database name - and is required.
  facts::section record(const std::string &id) { return facts::record_list(records_).record(id); }

  // One check this module proposes for this host: the answer of a probe of
  // the kind `suggest`, which the setup wizard reads (discovery/setup.hpp).
  // `id` is the alias or schedule entry the check becomes - lower case
  // letters, digits and underscores, and never the name of a command.
  // `arguments` is what is typed after the command, `why` one sentence of
  // evidence, `tier` recommended, optional or noisy (only the first is
  // preselected) and `interval` a schedule for passive targets, e.g. 5m.
  void propose(const std::string &id, const std::string &command, const std::string &arguments, const std::string &why, const std::string &tier,
               const std::string &interval = "5m") {
    record(id).value("command", command).value("arguments", arguments).value("why", why).value("tier", tier).value("interval", interval);
  }

  // LIST: one probe this module answers. The generated glue calls this from
  // module.json; a module does not.
  void probe(const std::string &name, const std::string &kind, const std::string &description) {
    PB::Discovery::Probe p;
    p.set_name(name);
    p.set_kind(kind);
    p.set_description(description);
    probes_.push_back(p);
  }

  // The probe could not be answered: the module is not configured for it,
  // the data source refused, the method threw.
  void failed(const std::string &message) { failure_ = message; }
  // The probe was asked for but this module does not answer it.
  void not_found() { found_ = false; }

  PB::Discovery::DiscoveryResponseMessage to_message(const std::string &probe_name) const {
    PB::Discovery::DiscoveryResponseMessage message;
    PB::Discovery::DiscoveryResponseMessage::Response *payload = message.add_payload();
    for (const PB::Discovery::Probe &p : probes_) *payload->add_probes() = p;
    payload->set_probe(probe_name);
    payload->set_found(found_);
    if (!failure_.empty()) {
      payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
      payload->mutable_result()->set_message(failure_);
      return message;
    }
    payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
    // A dropped key or a record without an id is a bug in the probe, not a
    // reason to lose the rest of the answer: it is reported beside it.
    const std::map<std::string, std::string>::const_iterator problem = problems_->find("records");
    if (problem != problems_->end()) payload->mutable_result()->set_message(problem->second);
    const PB::Facts::Value built = records_->build();
    if (built.has_list_value()) *payload->mutable_records() = built.list_value();
    return message;
  }

  std::string serialize(const std::string &probe_name) const { return to_message(probe_name).SerializeAsString(); }

 private:
  std::shared_ptr<std::map<std::string, std::string>> problems_;
  facts::detail::node_ptr records_;
  std::vector<PB::Discovery::Probe> probes_;
  std::string failure_;
  bool found_ = true;
};

}  // namespace discovery
}  // namespace nscapi
