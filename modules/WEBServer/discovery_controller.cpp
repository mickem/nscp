// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "discovery_controller.hpp"

#include <discovery/check_suggestions.hpp>
#include <discovery/discovery_api.hpp>
#include <utility>

discovery_controller::discovery_controller(const int version, std::shared_ptr<session_manager_interface> session, const nscapi::core_wrapper *core,
                                           const unsigned int plugin_id)
    : RegexpController(version == 1 ? "/api/v1/discovery" : "/api/v2/discovery"), session(std::move(session)), core(core), plugin_id(plugin_id) {
  addRoute("GET", "/?$", this, &discovery_controller::list_probes);
  addRoute("GET", "/recommendations/?$", this, &discovery_controller::recommendations);
  addRoute("GET", "/checks/?$", this, &discovery_controller::suggested_checks);
  addRoute("POST", "/([a-z][a-z0-9_]*(?:\\.[a-z][a-z0-9_]*)+)/?$", this, &discovery_controller::run_probe);
}

namespace {
// The core, as the shared discovery code asks for it (discovery/discovery_api.hpp).
discovery_api::agent agent_of(const nscapi::core_wrapper *core) {
  discovery_api::agent agent;
  agent.list = [core] { return core->list_discovery(); };
  agent.run = [core](const std::string &probe, const std::string &module) { return core->run_discovery(probe, module); };
  agent.registry = [core](const std::string &request) {
    std::string response;
    core->registry_query(request, response);
    return response;
  };
  return agent;
}
}  // namespace

void discovery_controller::recommendations(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("discovery.run", request, response)) return;
  // What to suggest is worked out in libs/discovery, which `nscp discovery`
  // shares: the two presence probes, the module list and the rules.
  response.get_headers()["Content-Type"] = "application/json";
  response.append(discovery_api::to_json(discovery_api::suggest(agent_of(core))));
}

void discovery_controller::suggested_checks(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("discovery.run", request, response)) return;
  // The same answer as `nscp discovery --suggest-checks --json`, except that
  // the command loads the modules that report volumes and tasks for its run
  // and this only asks the ones that are loaded: a GET changes nothing.
  response.get_headers()["Content-Type"] = "application/json";
  response.append(discovery_api::to_json(discovery_api::suggest_checks(agent_of(core))));
}

void discovery_controller::list_probes(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("discovery.run", request, response)) return;
  response.get_headers()["Content-Type"] = "application/json";
  response.append(discovery_api::list_to_json(core->list_discovery(), get_base(request)));
}

void discovery_controller::run_probe(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("discovery.run", request, response)) return;
  const std::string probe = what.str(1);
  // Which module answers, when several do: by the alias it was loaded under
  // or by module name. It picks whose saved settings are read, and is the
  // only thing a caller may say about a probe.
  const std::string module = request.get("module", "");
  const discovery_api::run_result result = discovery_api::run_to_json(core->run_discovery(probe, module), probe);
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
