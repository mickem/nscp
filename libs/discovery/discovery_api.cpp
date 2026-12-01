// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <boost/json.hpp>
#include <chrono>
#include <discovery/discovery_api.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <nscapi/protobuf/facts.hpp>
#include <nscapi/protobuf/registry.hpp>
#include <thread>

namespace json = boost::json;

namespace discovery_api {

const char *const system_module = "CheckSystem";

std::string list_to_json(const std::string &envelope, const std::string &base) {
  json::array root;
  PB::Discovery::DiscoveryResponseMessage message;
  // A core without the call answers nothing: no probes is the honest answer.
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) return json::serialize(root);
  for (const PB::Discovery::Probe &probe : message.payload(0).probes()) {
    json::object node;
    node["name"] = probe.name();
    node["kind"] = probe.kind();
    node["description"] = probe.description();
    node["module"] = probe.module();
    node["instance"] = probe.instance();
    if (!base.empty()) node["url"] = base + "/" + probe.name();
    root.push_back(node);
  }
  return json::serialize(root);
}

run_result run_to_json(const std::string &envelope, const std::string &probe) {
  PB::Discovery::DiscoveryResponseMessage message;
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) {
    return {500, "Discovery is not available in this agent"};
  }
  const PB::Discovery::DiscoveryResponseMessage::Response &payload = message.payload(0);
  if (!payload.found()) {
    return {404, payload.result().message().empty() ? "No loaded module answers the probe " + probe : payload.result().message()};
  }
  if (payload.ambiguous()) {
    // Several modules answer and the caller named none: say which, as JSON,
    // so a client can offer the choice rather than parse a sentence.
    json::object out;
    out["error"] = payload.result().message();
    out["probe"] = probe;
    json::array candidates;
    for (const PB::Discovery::Probe &p : payload.probes()) {
      json::object c;
      c["module"] = p.module();
      c["instance"] = p.instance();
      candidates.push_back(c);
    }
    out["candidates"] = candidates;
    return {409, json::serialize(out)};
  }
  if (payload.busy()) return {429, payload.result().message()};
  if (payload.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
    return {500, payload.result().message().empty() ? "The probe " + probe + " failed" : payload.result().message()};
  }

  json::object out;
  out["probe"] = payload.probe();
  out["module"] = payload.module();
  out["instance"] = payload.instance();
  // A probe that answered but dropped something (a bad key, a record without
  // an id) says so beside the records it did produce.
  if (!payload.result().message().empty()) out["warning"] = payload.result().message();
  PB::Facts::Value records;
  *records.mutable_list_value() = payload.records();
  boost::system::error_code ec;
  json::value parsed = json::parse(nscapi::facts::tree::to_json(records), ec);
  out["records"] = ec ? json::value(json::array()) : parsed;
  return {200, json::serialize(out)};
}

void observe(const std::string &probe, const std::string &envelope, discovery_recommender::observed &host, std::vector<std::string> &notes) {
  PB::Discovery::DiscoveryResponseMessage message;
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) {
    notes.push_back(probe + ": discovery is not available in this agent");
    return;
  }
  const PB::Discovery::DiscoveryResponseMessage::Response &payload = message.payload(0);
  if (payload.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
    // A reason quoted from a tool's stderr ends in its newlines; a note is one
    // entry of a list.
    std::string reason = payload.result().message();
    while (!reason.empty() && (reason.back() == '\n' || reason.back() == '\r' || reason.back() == ' ')) reason.pop_back();
    notes.push_back(probe + ": " + (reason.empty() ? "the probe failed" : reason));
    return;
  }
  for (const PB::Facts::Value &record : payload.records().values()) {
    if (!record.has_object_value()) continue;
    std::string id, state;
    for (const PB::Facts::Field &f : record.object_value().fields()) {
      // kind_case, not has_string_value(): older protobuf (Rocky 9) does not
      // generate has_ for a scalar inside a oneof.
      if (f.value().kind_case() != PB::Facts::Value::kStringValue) continue;
      if (f.key() == "id") id = f.value().string_value();
      if (f.key() == "state") state = f.value().string_value();
    }
    if (id.empty()) continue;
    if (probe == "host.services") {
      host.services[id] = state;
    } else {
      host.software.insert(id);
    }
  }
}

modules list_modules(const agent &agent) {
  // The module list the Modules page shows, unloaded modules included.
  modules out;
  PB::Registry::RegistryRequestMessage request;
  PB::Registry::RegistryRequestMessage::Request *payload = request.add_payload();
  payload->mutable_inventory()->set_fetch_all(true);
  payload->mutable_inventory()->add_type(PB::Registry::ItemType::MODULE);
  PB::Registry::RegistryResponseMessage response;
  if (!agent.registry || !response.ParseFromString(agent.registry(request.SerializeAsString()))) return out;
  for (const PB::Registry::RegistryResponseMessage::Response &r : response.payload()) {
    for (const PB::Registry::RegistryResponseMessage::Response::Inventory &i : r.inventory()) {
      out.available.insert(i.name());
      for (const PB::Common::KeyValue &kvp : i.info().metadata()) {
        if (kvp.value() != "true") continue;
        if (kvp.key() == "loaded") out.loaded.insert(i.name());
        if (kvp.key() == "enabled") out.enabled.insert(i.name());
      }
    }
  }
  return out;
}

suggestions suggest(const agent &agent) {
  suggestions out;
  // What is on the host: the two presence probes, asked through the core like
  // any caller's run. Either may be running for someone else (the Discovery
  // page, an overlapping request); wait for it rather than answer with only
  // a note, which a client would then keep. Both are quick reads.
  discovery_recommender::observed host;
  for (const std::string probe : {"host.services", "host.software"}) {
    std::string envelope;
    for (int attempt = 0; attempt < 50; ++attempt) {
      envelope = agent.run ? agent.run(probe, "") : std::string();
      PB::Discovery::DiscoveryResponseMessage message;
      if (!message.ParseFromString(envelope) || message.payload_size() == 0 || !message.payload(0).busy()) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    observe(probe, envelope, host, out.notes);
  }

  const modules known = list_modules(agent);
  out.found = discovery_recommender::recommend(
      host, [&](const std::string &m) { return known.available.count(m) > 0; }, [&](const std::string &m) { return known.loaded.count(m) > 0; });
  for (discovery_recommender::recommendation &r : out.found) r.enabled = known.enabled.count(r.module) > 0;
  return out;
}

std::string to_json(const suggestions &all) {
  json::object out;
  json::array list;
  for (const discovery_recommender::recommendation &r : all.found) {
    json::object node;
    node["module"] = r.module;
    node["loaded"] = r.loaded;
    node["enabled"] = r.enabled;
    json::array commands;
    for (const std::string &c : r.commands) commands.push_back(json::string(c));
    node["commands"] = commands;
    node["evidence"] = r.evidence;
    node["baseline"] = r.baseline;
    list.push_back(node);
  }
  json::array note_list;
  for (const std::string &n : all.notes) note_list.push_back(json::string(n));
  out["recommendations"] = list;
  out["notes"] = note_list;
  return json::serialize(out);
}

namespace {
void section(const std::string &title, const std::string &empty, const std::vector<discovery_recommender::recommendation> &all, const bool baseline,
             std::string &out) {
  std::string body;
  for (const discovery_recommender::recommendation &r : all) {
    if (r.baseline != baseline) continue;
    // What matters at a terminal is whether it survives a restart, so the
    // configuration comes first and "loaded" is only said when it differs.
    const std::string state = r.enabled ? "enabled" : (r.loaded ? "loaded, not enabled" : "not enabled");
    body += "\n  " + r.module + " (" + state + ")\n    " + r.evidence;
    if (!r.commands.empty()) {
      body += "\n    Checks: ";
      for (std::size_t i = 0; i < r.commands.size(); ++i) body += (i == 0 ? "" : ", ") + r.commands[i];
    }
  }
  if (body.empty() && empty.empty()) return;
  if (!out.empty()) out += "\n";
  out += title + ":" + (body.empty() ? "\n  " + empty : body);
}
}  // namespace

std::string to_text(const suggestions &all) {
  std::string out;
  section("Found on this host", "Nothing on this host that a module is suggested for.", all.found, false, out);
  section("For every host", "", all.found, true, out);
  if (!all.notes.empty()) {
    out += "\nSome of the host could not be looked at, so a suggestion may be missing:";
    for (const std::string &n : all.notes) out += "\n  " + n;
  }
  return out;
}

}  // namespace discovery_api
