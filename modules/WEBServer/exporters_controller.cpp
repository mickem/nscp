// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "exporters_controller.hpp"

#include <boost/regex.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_exec.hpp>

#include "helpers.hpp"

#define EXPORTERS_MODULE "PrometheusExporters"

namespace exporters_web {

bool valid_exporter_name(const std::string &name) {
  if (name.empty() || name.size() > 64) return false;
  const auto alnum = [](const char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
  // Not a dash first: the name is handed over as the value of `--name`.
  if (!alnum(name[0])) return false;
  for (const char c : name) {
    if (!alnum(c) && c != '-' && c != '_') return false;
  }
  return true;
}

bool parse_framed(const std::string &text, framed_reply &reply) {
  reply = framed_reply();
  std::string::size_type pos = 0;
  bool seen_status = false;
  for (;;) {
    const std::string::size_type eol = text.find('\n', pos);
    if (eol == std::string::npos) return false;
    const std::string line = text.substr(pos, eol - pos);
    pos = eol + 1;
    if (line.empty()) break;
    const std::string::size_type colon = line.find(": ");
    if (colon == std::string::npos) return false;
    const std::string key = line.substr(0, colon);
    const std::string value = line.substr(colon + 2);
    if (key == "Status") {
      if (value.size() != 3) return false;
      int code = 0;
      for (const char c : value) {
        if (c < '0' || c > '9') return false;
        code = code * 10 + (c - '0');
      }
      if (code < 200 || code > 599) return false;
      reply.status = code;
      seen_status = true;
    } else if (key == "Content-Type") {
      reply.content_type = value;
    }
    // Anything else is a header this side does not know: left out, never
    // copied through to the caller.
  }
  if (!seen_status) return false;
  reply.body = text.substr(pos);
  return true;
}

}  // namespace exporters_web

namespace {

// Ask the module. False, with the response already answered, when it is not
// there to ask or did not answer with exactly one result.
bool exec_exporters(const nscapi::core_wrapper *core, const unsigned int plugin_id, const std::string &module, const std::string &command,
                    const std::vector<std::string> &arguments, Mongoose::StreamResponse &response, std::string &message) {
  PB::Commands::ExecuteRequestMessage rm;
  PB::Commands::ExecuteRequestMessage::Request *payload = rm.add_payload();
  payload->set_command(command);
  for (const std::string &argument : arguments) payload->add_arguments(argument);

  std::string user, token;
  session_manager_interface::get_user_from_response(response, user, token);
  nscapi::protobuf::functions::stamp_exec_caller(rm, plugin_id, user);

  std::string pb_response;
  core->exec_command(module, rm.SerializeAsString(), pb_response);
  PB::Commands::ExecuteResponseMessage resp;
  resp.ParseFromString(pb_response);
  if (resp.payload_size() != 1) {
    response.setCode(HTTP_SERVICE_UNAVAILABLE);
    response.append("The " + module + " module did not answer: is it loaded?");
    return false;
  }
  if (resp.payload(0).result() != PB::Common::ResultCode::OK) {
    response.setCodeServerError("The " + module + " module returned an error: " + resp.payload(0).message());
    return false;
  }
  message = resp.payload(0).message();
  return true;
}

}  // namespace

exporters_controller::exporters_controller(const int version, const std::shared_ptr<session_manager_interface> &session, const nscapi::core_wrapper *core,
                                           unsigned int plugin_id, const std::string &module)
    : RegexpController("/api/v2/exporters"), session(session), core(core), plugin_id(plugin_id), module(module.empty() ? EXPORTERS_MODULE : module) {
  addRoute("GET", "/?$", this, &exporters_controller::get_exporters);
  addRoute("GET", "/([^/]+)/metrics/?$", this, &exporters_controller::get_metrics);
}

void exporters_controller::get_exporters(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("exporters.list", request, response)) return;

  std::string message;
  if (!exec_exporters(core, plugin_id, module, "list", {"--json"}, response, message)) return;
  response.setHeader("Content-Type", "application/json");
  response.append(message);
}

void exporters_controller::get_metrics(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("exporters.get", request, response)) return;

  if (!validate_arguments(1, what, response)) return;
  const std::string name = what.str(1);
  if (!exporters_web::valid_exporter_name(name)) {
    response.setCodeBadRequest("Invalid exporter name");
    return;
  }

  std::vector<std::string> arguments = {"--name", name, "--with-headers"};
  // The scraper's Accept decides which exposition the exporter answers with
  // (OpenMetrics or the Prometheus text format), so it goes along. The
  // module drops anything in it that is not a plain header value, and the
  // protobuf exposition, which cannot be carried back.
  const std::string accept = request.readHeader("Accept");
  // One token: a value handed over on its own could be read as an option if
  // it started with a dash.
  if (!accept.empty()) arguments.push_back("--accept=" + accept);

  std::string message;
  if (!exec_exporters(core, plugin_id, module, "scrape", arguments, response, message)) return;

  exporters_web::framed_reply reply;
  if (!exporters_web::parse_framed(message, reply)) {
    response.setCodeServerError("The " + module + " module returned an answer that could not be read");
    return;
  }
  if (reply.status != 200) response.setCode(reply.status);
  if (!reply.content_type.empty()) response.setHeader("Content-Type", reply.content_type);
  // The body depends on Accept, as /api/v2/openmetrics' does.
  response.setHeader("Vary", "Accept");
  response.append(reply.body);
}
