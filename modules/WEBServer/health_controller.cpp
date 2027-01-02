// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "health_controller.hpp"

#include <boost/algorithm/string/case_conv.hpp>
#include <boost/json.hpp>
#include <nscapi/protobuf/health.hpp>
#include <nscapi/protobuf/health_json.hpp>
#include <string>
#include <utility>

namespace json = boost::json;

health_controller::health_controller(const int version, std::shared_ptr<session_manager_interface> session, const nscapi::core_wrapper *core,
                                     const unsigned int plugin_id)
    : RegexpController(version == 1 ? "/api/v1/health" : "/api/v2/health"), session(std::move(session)), core(core), plugin_id(plugin_id) {
  addRoute("GET", "/?$", this, &health_controller::get_health);
}

void health_controller::get_health(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("health.get", request, response)) return;

  const std::string all = boost::algorithm::to_lower_copy(request.get("all", "false"));
  const bool include_ok = all == "true" || all == "1";
  if (!include_ok && all != "false" && all != "0") {
    response.setCodeBadRequest("Invalid all: " + all + " (expected true or false)");
    return;
  }

  // A core that predates the call answers with nothing, which reads as
  // tracking that is switched off.
  PB::Health::HealthResponseMessage message;
  const std::string envelope = core->get_health(include_ok);
  if (envelope.empty() || !message.ParseFromString(envelope) || message.payload_size() == 0) {
    message.Clear();
    message.add_payload();
  }

  json::object out = health_json::overall(message.payload(0));
  json::array checks;
  for (const PB::Health::CheckState &check : message.payload(0).checks()) checks.push_back(health_json::check(check));
  out["checks"] = checks;
  response.append(json::serialize(out));
}
