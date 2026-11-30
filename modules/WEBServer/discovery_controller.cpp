// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "discovery_controller.hpp"

#include <boost/json.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <nscapi/protobuf/facts.hpp>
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

std::string discovery_controller::render_recommendations(const std::string &envelope) {
  json::object out;
  json::array list;
  json::array notes;
  PB::Discovery::DiscoveryResponseMessage message;
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) {
    // A core without the call: nothing to suggest, and say why.
    notes.push_back(json::string("Recommendations are not available in this agent"));
  } else {
    for (const PB::Discovery::Recommendation &r : message.payload(0).recommendations()) {
      json::object node;
      node["module"] = r.module();
      node["loaded"] = r.loaded();
      json::array commands;
      for (const std::string &c : r.commands()) commands.push_back(json::string(c));
      node["commands"] = commands;
      node["evidence"] = r.evidence();
      node["baseline"] = r.baseline();
      list.push_back(node);
    }
    for (const std::string &n : message.payload(0).notes()) notes.push_back(json::string(n));
  }
  out["recommendations"] = list;
  out["notes"] = notes;
  return json::serialize(out);
}

void discovery_controller::recommendations(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("discovery.run", request, response)) return;
  response.get_headers()["Content-Type"] = "application/json";
  response.append(render_recommendations(core->recommend_discovery()));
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
