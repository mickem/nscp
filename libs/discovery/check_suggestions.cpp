// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <discovery/check_suggestions.hpp>

#include <boost/json.hpp>
#include <chrono>
#include <nscapi/protobuf/discovery.hpp>
#include <nscapi/protobuf/facts.hpp>
#include <thread>

namespace json = boost::json;

namespace discovery_api {

const std::vector<std::string> &fact_modules() {
  static const std::vector<std::string> all = {"CheckDisk", "CheckTaskSched"};
  return all;
}

std::vector<std::map<std::string, std::string>> read_records(const agent &agent, const std::string &probe, std::vector<std::string> &notes,
                                                             const bool required) {
  std::vector<std::map<std::string, std::string>> out;
  std::string envelope;
  // Busy is somebody else asking the same thing: wait, as suggest() does.
  for (int attempt = 0; attempt < 50; ++attempt) {
    envelope = agent.run ? agent.run(probe, "") : std::string();
    PB::Discovery::DiscoveryResponseMessage message;
    if (!message.ParseFromString(envelope) || message.payload_size() == 0 || !message.payload(0).busy()) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  PB::Discovery::DiscoveryResponseMessage message;
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) {
    notes.push_back(probe + ": discovery is not available in this agent");
    return out;
  }
  const PB::Discovery::DiscoveryResponseMessage::Response &payload = message.payload(0);
  // No module answers it. For a probe of a module this platform may not
  // have, that is simply no facts; for one the system module answers on
  // every platform it means the module did not load, and nothing about the
  // host was looked at.
  if (!payload.found()) {
    if (required) {
      std::string reason = payload.result().message();
      while (!reason.empty() && (reason.back() == '\n' || reason.back() == '\r' || reason.back() == ' ')) reason.pop_back();
      notes.push_back(probe + ": " + (reason.empty() ? "no loaded module answers the probe" : reason));
    }
    return out;
  }
  if (payload.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
    std::string reason = payload.result().message();
    while (!reason.empty() && (reason.back() == '\n' || reason.back() == '\r' || reason.back() == ' ')) reason.pop_back();
    notes.push_back(probe + ": " + (reason.empty() ? "the probe failed" : reason));
    return out;
  }
  for (const PB::Facts::Value &record : payload.records().values()) {
    if (!record.has_object_value()) continue;
    std::map<std::string, std::string> fields;
    for (const PB::Facts::Field &f : record.object_value().fields()) {
      // kind_case, not has_: older protobuf does not generate has_ for a
      // scalar inside a oneof.
      switch (f.value().kind_case()) {
        case PB::Facts::Value::kStringValue:
          fields[f.key()] = f.value().string_value();
          break;
        case PB::Facts::Value::kIntValue:
          fields[f.key()] = std::to_string(f.value().int_value());
          break;
        case PB::Facts::Value::kUintValue:
          fields[f.key()] = std::to_string(f.value().uint_value());
          break;
        case PB::Facts::Value::kBoolValue:
          fields[f.key()] = f.value().bool_value() ? "true" : "false";
          break;
        default:
          break;
      }
    }
    if (!fields["id"].empty()) out.push_back(fields);
  }
  return out;
}

check_suggestions suggest_checks(const agent &agent) {
  check_suggestions out;
  discovery_checks::host host;
  for (const std::map<std::string, std::string> &r : read_records(agent, "host.services", out.notes, true)) {
    discovery_checks::service s;
    s.name = r.at("id");
    for (const std::pair<const std::string, std::string> &f : r) {
      if (f.first == "display_name") s.display_name = f.second;
      if (f.first == "start_type") s.start_type = f.second;
      if (f.first == "state") s.state = f.second;
    }
    host.services.push_back(s);
  }
  for (const std::map<std::string, std::string> &r : read_records(agent, "host.software", out.notes, true)) host.software.insert(r.at("id"));
  for (const std::map<std::string, std::string> &r : read_records(agent, "host.volumes", out.notes)) {
    discovery_checks::volume v;
    v.id = r.at("id");
    for (const std::pair<const std::string, std::string> &f : r) {
      if (f.first == "filesystem") v.filesystem = f.second;
      if (f.first == "type") v.type = f.second;
      if (f.first == "size_bytes") {
        try {
          v.size_bytes = std::stoull(f.second);
        } catch (const std::exception &) {
          v.size_bytes = 0;
        }
      }
    }
    host.volumes.push_back(v);
  }
  for (const std::map<std::string, std::string> &r : read_records(agent, "host.tasks", out.notes)) {
    discovery_checks::task t;
    t.id = r.at("id");
    for (const std::pair<const std::string, std::string> &f : r) {
      if (f.first == "name") t.name = f.second;
      if (f.first == "enabled") t.enabled = f.second == "true";
      if (f.first == "hidden") t.hidden = f.second == "true";
    }
    host.tasks.push_back(t);
  }
  const modules known = list_modules(agent);
  out.found = discovery_checks::recommend(host, [&](const std::string &m) { return known.available.count(m) > 0; }, &out.notes);
  return out;
}

namespace {
json::object check_to_json(const discovery_checks::check &p) {
  json::object node;
  node["id"] = p.id;
  node["module"] = p.module;
  node["command"] = p.command;
  node["arguments"] = p.arguments;
  node["why"] = p.why;
  node["tier"] = p.tier;
  node["interval"] = p.interval;
  node["baseline"] = p.baseline;
  return node;
}
}  // namespace

std::string to_json(const check_suggestions &all) {
  json::object out;
  json::array checks;
  for (const discovery_checks::check &p : all.found) checks.push_back(check_to_json(p));
  out["checks"] = checks;
  json::array note_list;
  for (const std::string &n : all.notes) note_list.push_back(json::string(n));
  out["notes"] = note_list;
  return json::serialize(out);
}

std::string to_text(const check_suggestions &all) {
  std::string out;
  for (const bool baseline : {false, true}) {
    std::string body;
    for (const discovery_checks::check &p : all.found) {
      if (p.baseline != baseline) continue;
      body += "\n  " + p.id + (baseline ? "" : " (" + p.tier + ")") + ": " + p.command_line();
      if (!p.why.empty()) body += "\n    " + p.why;
    }
    if (baseline && body.empty()) continue;
    out += std::string(out.empty() ? "" : "\n") + (baseline ? "For every host:" : "Found on this host:") +
           (body.empty() ? "\n  Nothing on this host that a check is proposed for." : body);
  }
  if (!all.notes.empty()) {
    out += "\nSome of the host could not be looked at, so a check may be missing:";
    for (const std::string &n : all.notes) out += "\n  " + n;
  }
  return out;
}

}  // namespace discovery_api
