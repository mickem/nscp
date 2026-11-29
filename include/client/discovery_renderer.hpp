// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <client/facts_renderer.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <string>

// Rendering discovery for the `nscp test` prompt: `discover` lists the probes
// the loaded modules answer, `discover <probe>` runs one. The records are the
// shape fact records have, so they are rendered by the facts tree renderer
// and read the same way - a record's id first, its fields under it.
namespace client {

inline std::string render_discovery_list(const std::string &envelope) {
  PB::Discovery::DiscoveryResponseMessage message;
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) {
    return "Discovery is not available in this agent.";
  }
  const PB::Discovery::DiscoveryResponseMessage::Response &payload = message.payload(0);
  if (payload.probes_size() == 0) return "No loaded module answers any discovery probe.";
  std::string out = "Probes:";
  for (const PB::Discovery::Probe &probe : payload.probes()) {
    out += "\n  " + probe.name() + " (" + probe.kind() + ", " + probe.module() + ")";
    if (!probe.description().empty()) out += ": " + probe.description();
  }
  return out;
}

inline std::string render_discovery_run(const std::string &envelope, const std::string &probe) {
  PB::Discovery::DiscoveryResponseMessage message;
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) {
    return "Discovery is not available in this agent.";
  }
  const PB::Discovery::DiscoveryResponseMessage::Response &payload = message.payload(0);
  if (!payload.found()) return "No loaded module answers the probe " + probe + " (see: discover)";
  if (payload.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
    return "Probe " + probe + " failed: " + payload.result().message();
  }
  std::string out = "Probe: " + payload.probe() + " (" + payload.module() + ")";
  if (!payload.result().message().empty()) out += "\nWarning: " + payload.result().message();
  out += "\nRecords: " + std::to_string(payload.records().values_size());
  PB::Facts::Value records;
  *records.mutable_list_value() = payload.records();
  if (payload.records().values_size() > 0) facts_detail::render_value(records, "  ", out);
  return out;
}

}  // namespace client
