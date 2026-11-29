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
  if (!payload.found()) return {404, "No loaded module answers the probe " + probe};
  if (payload.busy()) return {429, payload.result().message()};
  if (payload.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
    return {500, payload.result().message().empty() ? "The probe " + probe + " failed" : payload.result().message()};
  }

  json::object out;
  out["probe"] = payload.probe();
  out["module"] = payload.module();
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

void discovery_controller::list_probes(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("discovery.run", request, response)) return;
  response.get_headers()["Content-Type"] = "application/json";
  response.append(render_list(core->list_discovery(), get_base(request)));
}

void discovery_controller::run_probe(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("discovery.run", request, response)) return;
  const std::string probe = what.str(1);
  const run_result result = render_run(core->run_discovery(probe), probe);
  if (result.code == 404) {
    response.setCodeNotFound(result.body);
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
