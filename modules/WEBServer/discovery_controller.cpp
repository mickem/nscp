// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "discovery_controller.hpp"

#include <boost/json.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <boost/thread/thread.hpp>
#include <nscapi/protobuf/facts.hpp>
#include <nscapi/protobuf/registry.hpp>
#include <set>
#include <utility>

namespace json = boost::json;

discovery_controller::discovery_controller(const int version, std::shared_ptr<session_manager_interface> session, const nscapi::core_wrapper *core,
                                           const unsigned int plugin_id)
    : RegexpController(version == 1 ? "/api/v1/discovery" : "/api/v2/discovery"), session(std::move(session)), core(core), plugin_id(plugin_id) {
  addRoute("GET", "/?$", this, &discovery_controller::list_probes);
  addRoute("GET", "/recommendations/?$", this, &discovery_controller::recommendations);
  addRoute("POST", "/([a-z][a-z0-9_]*(?:\\.[a-z][a-z0-9_]*)+)/?$", this, &discovery_controller::run_probe);
}

std::string discovery_controller::render_list(const std::string &envelope, const std::string &base) {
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
    node["url"] = base + "/" + probe.name();
    root.push_back(node);
  }
  return json::serialize(root);
}

discovery_controller::run_result discovery_controller::render_run(const std::string &envelope, const std::string &probe) {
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

void discovery_controller::observe(const std::string &probe, const std::string &envelope, discovery_recommender::observed &host,
                                   std::vector<std::string> &notes) {
  PB::Discovery::DiscoveryResponseMessage message;
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) {
    notes.push_back(probe + ": discovery is not available in this agent");
    return;
  }
  const PB::Discovery::DiscoveryResponseMessage::Response &payload = message.payload(0);
  if (payload.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
    notes.push_back(probe + ": " + (payload.result().message().empty() ? "the probe failed" : payload.result().message()));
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

std::string discovery_controller::render_recommendations(const std::vector<discovery_recommender::recommendation> &found,
                                                         const std::vector<std::string> &notes) {
  json::object out;
  json::array list;
  for (const discovery_recommender::recommendation &r : found) {
    json::object node;
    node["module"] = r.module;
    node["loaded"] = r.loaded;
    json::array commands;
    for (const std::string &c : r.commands) commands.push_back(json::string(c));
    node["commands"] = commands;
    node["evidence"] = r.evidence;
    node["baseline"] = r.baseline;
    list.push_back(node);
  }
  json::array note_list;
  for (const std::string &n : notes) note_list.push_back(json::string(n));
  out["recommendations"] = list;
  out["notes"] = note_list;
  return json::serialize(out);
}

void discovery_controller::recommendations(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("discovery.run", request, response)) return;

  // What is on the host: the two presence probes, asked through the core like
  // any caller's run. Either may be running for someone else (the Discovery
  // page, an overlapping request); wait for it rather than answer with only
  // a note, which the web UI would then keep. Both are quick reads.
  discovery_recommender::observed host;
  std::vector<std::string> notes;
  for (const std::string probe : {"host.services", "host.software"}) {
    std::string envelope;
    for (int attempt = 0; attempt < 50; ++attempt) {
      envelope = core->run_discovery(probe);
      PB::Discovery::DiscoveryResponseMessage message;
      if (!message.ParseFromString(envelope) || message.payload_size() == 0 || !message.payload(0).busy()) break;
      boost::this_thread::sleep(boost::posix_time::milliseconds(200));
    }
    observe(probe, envelope, host, notes);
  }

  // What this installation can load, and what is loaded: the module list the
  // Modules page shows, by module name (an alias is the same module).
  std::set<std::string> available, loaded;
  PB::Registry::RegistryRequestMessage rrm;
  PB::Registry::RegistryRequestMessage::Request *payload = rrm.add_payload();
  payload->mutable_inventory()->set_fetch_all(true);
  payload->mutable_inventory()->add_type(PB::Registry::ItemType::MODULE);
  std::string registry_response;
  core->registry_query(rrm.SerializeAsString(), registry_response);
  PB::Registry::RegistryResponseMessage modules;
  modules.ParseFromString(registry_response);
  for (const PB::Registry::RegistryResponseMessage::Response &r : modules.payload()) {
    for (const PB::Registry::RegistryResponseMessage::Response::Inventory &i : r.inventory()) {
      available.insert(i.name());
      for (const PB::Common::KeyValue &kvp : i.info().metadata()) {
        if (kvp.key() == "loaded" && kvp.value() == "true") loaded.insert(i.name());
      }
    }
  }

  const std::vector<discovery_recommender::recommendation> found = discovery_recommender::recommend(
      host, [&](const std::string &m) { return available.count(m) > 0; }, [&](const std::string &m) { return loaded.count(m) > 0; });
  response.get_headers()["Content-Type"] = "application/json";
  response.append(render_recommendations(found, notes));
}

void discovery_controller::list_probes(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("discovery.run", request, response)) return;
  response.get_headers()["Content-Type"] = "application/json";
  response.append(render_list(core->list_discovery(), get_base(request)));
}

void discovery_controller::run_probe(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("discovery.run", request, response)) return;
  const std::string probe = what.str(1);
  // Which module answers, when several do: by the alias it was loaded under
  // or by module name. It picks whose saved settings are read, and is the
  // only thing a caller may say about a probe.
  const std::string module = request.get("module", "");
  const run_result result = render_run(core->run_discovery(probe, module), probe);
  if (result.code == 404) {
    response.setCodeNotFound(result.body);
  } else if (result.code == 409) {
    response.setCode(409, "Conflict");
    response.get_headers()["Content-Type"] = "application/json";
    response.append(result.body);
  } else if (result.code == 429) {
    response.setCode(429, "Too Many Requests");
    response.append(result.body);
  } else if (result.code != 200) {
    response.setCodeServerError(result.body);
  } else {
    response.get_headers()["Content-Type"] = "application/json";
    response.append(result.body);
  }
}
