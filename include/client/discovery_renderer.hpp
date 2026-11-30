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
    // The instance is what `discover <probe> <module>` takes; the module name
    // is added when they differ (a module loaded under an alias).
    const std::string who = probe.instance().empty() || probe.instance() == probe.module() ? probe.module()
                                                                                           : probe.instance() + " = " + probe.module();
    out += "\n  " + probe.name() + " (" + probe.kind() + ", " + who + ")";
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
  if (!payload.found()) {
    return (payload.result().message().empty() ? "No loaded module answers the probe " + probe : payload.result().message()) + " (see: discover)";
  }
  if (payload.ambiguous()) {
    std::string out = "Several modules answer " + probe + ":";
    for (const PB::Discovery::Probe &p : payload.probes()) {
      out += "\n  " + p.instance() + (p.instance() == p.module() ? "" : " (" + p.module() + ")");
    }
    return out + "\nName one: discover " + probe + " <module>";
  }
  if (payload.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
    return "Probe " + probe + " failed: " + payload.result().message();
  }
  const std::string who = payload.instance().empty() || payload.instance() == payload.module() ? payload.module()
                                                                                               : payload.instance() + " = " + payload.module();
  std::string out = "Probe: " + payload.probe() + " (" + who + ")";
  if (!payload.result().message().empty()) out += "\nWarning: " + payload.result().message();
  out += "\nRecords: " + std::to_string(payload.records().values_size());
  PB::Facts::Value records;
  *records.mutable_list_value() = payload.records();
  if (payload.records().values_size() > 0) facts_detail::render_value(records, "  ", out);
  return out;
}

// `discover recommendations`: the modules suggested by what was found on the
// host, then the ones every host wants, each with its checks and why, then a
// note per presence probe that could not be asked.
inline std::string render_discovery_recommendations(const std::string &envelope) {
  PB::Discovery::DiscoveryResponseMessage message;
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) {
    return "Recommendations are not available in this agent.";
  }
  const PB::Discovery::DiscoveryResponseMessage::Response &payload = message.payload(0);
  std::string out;
  for (const bool baseline : {false, true}) {
    std::string section;
    for (const PB::Discovery::Recommendation &r : payload.recommendations()) {
      if (r.baseline() != baseline) continue;
      section += "\n  " + r.module() + (r.loaded() ? " (loaded)" : "") + ": " + r.evidence();
      std::string commands;
      for (const std::string &c : r.commands()) commands += (commands.empty() ? "" : ", ") + c;
      if (!commands.empty()) section += "\n    checks: " + commands;
    }
    if (!baseline && section.empty()) section = " nothing a module is suggested for.";
    if (section.empty()) continue;
    out += std::string(out.empty() ? "" : "\n") + (baseline ? "For every host:" : "Found on this host:") + section;
  }
  for (const std::string &n : payload.notes()) out += "\nNote: " + n;
  return out;
}

}  // namespace client
