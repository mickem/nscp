// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "scripts_controller.hpp"

#include <boost/algorithm/string.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/json.hpp>
#include <boost/regex.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_exec.hpp>
#include <utility>

#include <nscp/name_safety.hpp>
#include "upload_staging.hpp"

#define EXT_SCR "CheckExternalScripts"
#define PY_SCR "PythonScript"
#define LUA_SCR "LUAScript"

namespace json = boost::json;

// Map the URL's first segment to the module that owns that script runtime.
//
// Anything unrecognised used to be passed straight through, and the same
// string became both the permission suffix and the module exec_command() was
// sent to. A role granted `scripts.*` or `scripts.add.*` rather than a
// specific runtime could therefore drive the add/delete/show/list verbs of any
// loaded module that implements them; on PUT and DELETE the segment may even
// be empty, which asked the core to exec against "". Allow-list instead, and
// let the callers answer 400 for anything else.
//
// `lua` is mapped here for the first time: get_runtimes has always advertised
// it, but this function never translated it, so /api/v2/scripts/lua addressed
// a module named "lua", which does not exist. The module names themselves stay
// addressable so the permission suffixes do not change.
//
// Returns an empty string when the runtime is not one of the three.
std::string get_runtime(const std::string &runtime) {
  if (runtime == "ext" || runtime == EXT_SCR) {
    return EXT_SCR;
  }
  if (runtime == "py" || runtime == PY_SCR) {
    return PY_SCR;
  }
  if (runtime == "lua" || runtime == LUA_SCR) {
    return LUA_SCR;
  }
  return "";
}

// Answer 400 for an unknown runtime. Called before the permission check so an
// unknown segment never reaches `can()` as a grant suffix either.
bool validate_runtime(const std::string &runtime, Mongoose::StreamResponse &response) {
  if (!runtime.empty()) return true;
  response.setCodeBadRequest("Unknown script runtime: expected one of ext, py, lua");
  return false;
}

// Say who is asking, as query_controller::stamp_identity does for a query:
// WEBServer, and the user the session answered for.
void stamp_caller(PB::Commands::ExecuteRequestMessage &rm, const unsigned int plugin_id, Mongoose::StreamResponse &response) {
  std::string user, token;
  session_manager_interface::get_user_from_response(response, user, token);
  nscapi::protobuf::functions::stamp_exec_caller(rm, plugin_id, user);
}

bool validate_response(const PB::Commands::ExecuteResponseMessage &resp, Mongoose::StreamResponse &response) {
  if (resp.payload_size() == 0) {
    response.setCodeServerError("No response from module, is the module loaded?");
    return false;
  }
  if (resp.payload_size() != 1) {
    response.setCodeServerError("Invalid response from module");
    return false;
  }
  if (resp.payload(0).result() != PB::Common::ResultCode::OK) {
    response.setCodeServerError("Command returned errors: " + resp.payload(0).message());
    return false;
  }

  return true;
}

scripts_controller::scripts_controller(const int version, std::shared_ptr<session_manager_interface> session, const nscapi::core_wrapper *core,
                                       unsigned int plugin_id)
    : RegexpController(version == 1 ? "/api/v1/scripts" : "/api/v2/scripts"), session(std::move(std::move(session))), core(core), plugin_id(plugin_id) {
  addRoute("GET", "/?$", this, &scripts_controller::get_runtimes);
  addRoute("GET", "/([^/]+)/?$", this, &scripts_controller::get_scripts);
  addRoute("GET", "/([^/]+)/(.+)/?$", this, &scripts_controller::get_script);
  addRoute("PUT", "/([^/]*)/(.+)/?$", this, &scripts_controller::add_script);
  addRoute("DELETE", "/([^/]*)/(.+)/?$", this, &scripts_controller::delete_script);
}

void scripts_controller::get_runtimes(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("scripts.list.runtimes", request, response)) return;

  PB::Registry::RegistryRequestMessage rrm;
  PB::Registry::RegistryRequestMessage::Request *payload = rrm.add_payload();
  payload->mutable_inventory()->set_fetch_all(false);
  payload->mutable_inventory()->add_type(PB::Registry::ItemType::MODULE);
  std::string str_response;
  core->registry_query(rrm.SerializeAsString(), str_response);

  PB::Registry::RegistryResponseMessage pb_response;
  pb_response.ParseFromString(str_response);
  json::array root;

  for (const PB::Registry::RegistryResponseMessage::Response &r : pb_response.payload()) {
    for (const PB::Registry::RegistryResponseMessage::Response::Inventory &i : r.inventory()) {
      if (i.name() == PY_SCR || i.name() == EXT_SCR || i.name() == "LUAScript") {
        json::object node;
        std::string name = i.name();
        if (i.name() == PY_SCR) {
          name = "py";
        } else if (i.name() == EXT_SCR) {
          name = "ext";
        } else if (i.name() == "LUAScript") {
          name = "lua";
        } else {
          name = i.name();
        }
        node["name"] = name;
        node["module"] = i.name();
        node["title"] = i.info().title();
        node["runtime_url"] = get_base(request) + "/" + name;
        root.push_back(node);
      }
    }
  }
  response.append(json::serialize(root));
}

void scripts_controller::get_scripts(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("scripts", request, response)) return;

  if (!validate_arguments(1, what, response)) {
    return;
  }
  std::string runtime = get_runtime(what.str(1));
  if (!validate_runtime(runtime, response)) return;

  std::string fetch_all = request.get("all", "false");

  if (!session->can("scripts.lists." + runtime, response)) return;

  PB::Commands::ExecuteRequestMessage rm;
  PB::Commands::ExecuteRequestMessage::Request *payload = rm.add_payload();

  payload->set_command("list");
  payload->add_arguments("--json");
  if (fetch_all != "true") {
    payload->add_arguments("--query");
  }

  std::string pb_response;
  stamp_caller(rm, plugin_id, response);
  core->exec_command(runtime, rm.SerializeAsString(), pb_response);
  PB::Commands::ExecuteResponseMessage resp;
  resp.ParseFromString(pb_response);
  if (!validate_response(resp, response)) {
    return;
  }

  response.append(resp.payload(0).message());
}

void scripts_controller::get_script(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("scripts", request, response)) return;

  if (!validate_arguments(2, what, response)) {
    return;
  }
  std::string runtime = get_runtime(what.str(1));
  if (!validate_runtime(runtime, response)) return;
  std::string script = what.str(2);
  if (!name_safety::is_safe_script_name(script)) {
    response.setCodeBadRequest("Invalid script name");
    return;
  }

  if (!session->can("scripts.get." + runtime, response)) return;

  PB::Commands::ExecuteRequestMessage rm;
  PB::Commands::ExecuteRequestMessage::Request *payload = rm.add_payload();

  payload->set_command("show");
  payload->add_arguments("--script");
  payload->add_arguments(script);

  std::string pb_response;
  stamp_caller(rm, plugin_id, response);
  core->exec_command(runtime, rm.SerializeAsString(), pb_response);
  PB::Commands::ExecuteResponseMessage resp;
  resp.ParseFromString(pb_response);
  if (!validate_response(resp, response)) {
    return;
  }

  response.append(resp.payload(0).message());
}

void scripts_controller::add_script(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("scripts", request, response)) return;

  if (!validate_arguments(2, what, response)) {
    return;
  }
  std::string runtime = get_runtime(what.str(1));
  if (!validate_runtime(runtime, response)) return;
  std::string script = what.str(2);
  // Reject traversal up front - the URL pattern (.+) accepts slashes and the
  // script name is forwarded as `--script <name>` to CheckExternalScripts /
  // PythonScript, which would happily resolve `../../etc/foo` against its
  // configured script root.
  if (!name_safety::is_safe_script_name(script)) {
    response.setCodeBadRequest("Invalid script name");
    return;
  }

  if (!session->can("scripts.add." + runtime, response)) return;

  // The body goes to disk so the module can `--import` it, and that file has
  // to be one nobody else could have created or can reach: see
  // upload_staging.hpp for what went wrong when it was `${temp}/<name>`. Any
  // failure is the caller's answer; the module must never be pointed at a
  // file whose content is in doubt.
  std::string staging_error;
  const boost::filesystem::path file = upload_staging::stage(core->expand_path("${temp}"), request.getData(), staging_error);
  if (file.empty()) {
    response.setCodeServerError("Failed to stage the uploaded script: " + staging_error);
    return;
  }
  // Consumed by the module's copy below; gone once this request is answered,
  // whichever way it went.
  struct remove_on_exit {
    boost::filesystem::path path;
    ~remove_on_exit() {
      boost::system::error_code ec;
      boost::filesystem::remove(path, ec);
    }
  } const staged_file{file};

  PB::Commands::ExecuteRequestMessage rm;
  PB::Commands::ExecuteRequestMessage::Request *payload = rm.add_payload();

  payload->set_command("add");
  payload->add_arguments("--script");
#ifdef WIN32
  boost::algorithm::replace_all(script, "/", "\\");
#endif
  payload->add_arguments(script);
  payload->add_arguments("--import");
  payload->add_arguments(file.string());
  payload->add_arguments("--replace");

  std::string pb_response;
  stamp_caller(rm, plugin_id, response);
  core->exec_command(runtime, rm.SerializeAsString(), pb_response);
  PB::Commands::ExecuteResponseMessage resp;
  resp.ParseFromString(pb_response);
  if (!validate_response(resp, response)) {
    return;
  }

  response.append(resp.payload(0).message());
}

void scripts_controller::delete_script(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("scripts", request, response)) return;

  if (!validate_arguments(2, what, response)) {
    return;
  }
  std::string runtime = get_runtime(what.str(1));
  if (!validate_runtime(runtime, response)) return;
  std::string script = what.str(2);
  if (!name_safety::is_safe_script_name(script)) {
    response.setCodeBadRequest("Invalid script name");
    return;
  }

  if (!session->can("scripts.delete." + runtime, response)) return;

  PB::Commands::ExecuteRequestMessage rm;
  PB::Commands::ExecuteRequestMessage::Request *payload = rm.add_payload();

  payload->set_command("delete");
  payload->add_arguments("--script");
#ifdef WIN32
  boost::algorithm::replace_all(script, "/", "\\");
#endif
  payload->add_arguments(script);

  std::string pb_response;
  stamp_caller(rm, plugin_id, response);
  core->exec_command(runtime, rm.SerializeAsString(), pb_response);
  PB::Commands::ExecuteResponseMessage resp;
  resp.ParseFromString(pb_response);
  if (!validate_response(resp, response)) {
    return;
  }

  response.append(resp.payload(0).message());
}
