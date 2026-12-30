// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// What the REST controller suites share: a core that answers from memory and
// a fixture that drives a controller through handleRequest() as an
// authenticated user whose grants are up to the test.
//
// The core entry points are plain C function pointers with no user data, so
// the fake's state is process-wide; the fixture resets it before every test.

#include <Request.h>
#include <StreamResponse.h>
#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <nscapi/nscapi_core_wrapper.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/failures.hpp>
#include <nscapi/protobuf/health.hpp>
#include <nscapi/protobuf/registry.hpp>
#include <nscapi/protobuf/settings.hpp>
#include <string>
#include <vector>

#include "session_manager_interface.hpp"

namespace rest_test {

namespace json = boost::json;

// Not "strings": Abseil, which newer protobuf headers include, has a global
// namespace of that name.
typedef std::vector<std::string> string_list;

// --- a core that answers from memory ----------------------------------------

struct logged_line {
  int level;
  std::string file;
  int line;
  std::string message;
};

// One command sent to a module's command line.
struct exec_call {
  std::string target;
  PB::Commands::ExecuteRequestMessage request;
};

struct fake_core_state {
  std::vector<logged_line> log;
  std::string tags;
  // What NSAPIFailuresQuery answers, and the request it was asked with.
  std::string failures_response;
  PB::Failures::FailuresRequestMessage::Request failures_request;
  // The same for NSAPIHealthQuery.
  std::string health_response;
  PB::Health::HealthRequestMessage::Request health_request;

  // Every request, in order, and what answers it. Left unset, a handler fails
  // the call with no response, as a core that cannot serve it does.
  std::vector<PB::Settings::SettingsRequestMessage> settings;
  std::function<bool(const PB::Settings::SettingsRequestMessage &, PB::Settings::SettingsResponseMessage &)> on_settings;
  std::vector<PB::Registry::RegistryRequestMessage> registry;
  std::function<bool(const PB::Registry::RegistryRequestMessage &, PB::Registry::RegistryResponseMessage &)> on_registry;
  std::vector<PB::Commands::QueryRequestMessage> queries;
  std::function<bool(const PB::Commands::QueryRequestMessage &, PB::Commands::QueryResponseMessage &)> on_query;
  std::vector<exec_call> execs;
  std::function<bool(const exec_call &, PB::Commands::ExecuteResponseMessage &)> on_exec;

  string_list reloads;
  bool reload_ok = true;
  // What a ${...} token expands to.
  std::map<std::string, std::string> paths;
};
// Defined in rest_controllers_test.cpp. Not an inline variable: the VS2017
// toolset of the Windows builds may destroy one once per file that includes it.
extern fake_core_state g_core;

inline void hand_back(const std::string &data, char **buffer, unsigned int *size) {
  *buffer = new char[data.size() + 1];
  std::memcpy(*buffer, data.c_str(), data.size() + 1);
  *size = static_cast<unsigned int>(data.size());
}

// Record the request, and answer it from `handler`.
template <class Request, class Response>
NSCAPI::errorReturn answer(const Request &message, const std::function<bool(const Request &, Response &)> &handler, char **buffer, unsigned int *size) {
  Response response;
  if (!handler || !handler(message, response)) return NSCAPI::api_return_codes::hasFailed;
  hand_back(response.SerializeAsString(), buffer, size);
  return NSCAPI::api_return_codes::isSuccess;
}

inline void fake_destroy_buffer(char **buffer) {
  delete[] *buffer;
  *buffer = nullptr;
}
inline void fake_simple_message(const char *, int level, const char *file, int line, const char *message) {
  g_core.log.push_back({level, file, line, message});
}
inline NSCAPI::errorReturn fake_get_tags(char **buffer, unsigned int *size) {
  hand_back(g_core.tags, buffer, size);
  return NSCAPI::api_return_codes::isSuccess;
}
inline NSCAPI::errorReturn fake_failures_query(const char *request, const unsigned int request_len, char **buffer, unsigned int *size) {
  PB::Failures::FailuresRequestMessage message;
  if (!message.ParseFromArray(request, static_cast<int>(request_len)) || message.payload_size() != 1) return NSCAPI::api_return_codes::hasFailed;
  g_core.failures_request = message.payload(0);
  hand_back(g_core.failures_response, buffer, size);
  return NSCAPI::api_return_codes::isSuccess;
}
inline NSCAPI::errorReturn fake_health_query(const char *request, const unsigned int request_len, char **buffer, unsigned int *size) {
  PB::Health::HealthRequestMessage message;
  if (!message.ParseFromArray(request, static_cast<int>(request_len)) || message.payload_size() != 1) return NSCAPI::api_return_codes::hasFailed;
  g_core.health_request = message.payload(0);
  hand_back(g_core.health_response, buffer, size);
  return NSCAPI::api_return_codes::isSuccess;
}
inline NSCAPI::errorReturn fake_settings_query(const char *request, const unsigned int request_len, char **buffer, unsigned int *size) {
  PB::Settings::SettingsRequestMessage message;
  if (!message.ParseFromArray(request, static_cast<int>(request_len))) return NSCAPI::api_return_codes::hasFailed;
  g_core.settings.push_back(message);
  return answer(message, g_core.on_settings, buffer, size);
}
inline NSCAPI::errorReturn fake_registry_query(const char *request, const unsigned int request_len, char **buffer, unsigned int *size) {
  PB::Registry::RegistryRequestMessage message;
  if (!message.ParseFromArray(request, static_cast<int>(request_len))) return NSCAPI::api_return_codes::hasFailed;
  g_core.registry.push_back(message);
  return answer(message, g_core.on_registry, buffer, size);
}
inline NSCAPI::nagiosReturn fake_inject(const char *request, const unsigned int request_len, char **buffer, unsigned int *size) {
  PB::Commands::QueryRequestMessage message;
  if (!message.ParseFromArray(request, static_cast<int>(request_len))) return NSCAPI::api_return_codes::hasFailed;
  g_core.queries.push_back(message);
  return answer(message, g_core.on_query, buffer, size);
}
inline NSCAPI::nagiosReturn fake_exec_command(const char *target, const char *request, const unsigned int request_len, char **buffer, unsigned int *size) {
  exec_call call;
  call.target = target;
  if (!call.request.ParseFromArray(request, static_cast<int>(request_len))) return NSCAPI::api_return_codes::hasFailed;
  g_core.execs.push_back(call);
  return answer(call, g_core.on_exec, buffer, size);
}
inline NSCAPI::errorReturn fake_reload(const char *module) {
  g_core.reloads.emplace_back(module);
  return g_core.reload_ok ? NSCAPI::api_return_codes::isSuccess : NSCAPI::api_return_codes::hasFailed;
}
inline NSCAPI::errorReturn fake_expand_path(const char *value, char *buffer, const unsigned int size) {
  std::string path = value;
  for (const auto &p : g_core.paths) {
    const std::string::size_type at = path.find(p.first);
    if (at != std::string::npos) path.replace(at, p.first.size(), p.second);
  }
  if (path.size() >= size) return NSCAPI::api_return_codes::hasFailed;
  std::memcpy(buffer, path.c_str(), path.size() + 1);
  return NSCAPI::api_return_codes::isSuccess;
}

inline nscapi::core_api::FUNPTR fake_loader(const char *name) {
  const std::string n = name;
  if (n == "NSAPIDestroyBuffer") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_destroy_buffer);
  if (n == "NSAPISimpleMessage") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_simple_message);
  if (n == "NSAPIGetTags") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_get_tags);
  if (n == "NSAPIFailuresQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_failures_query);
  if (n == "NSAPIHealthQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_health_query);
  if (n == "NSAPISettingsQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_settings_query);
  if (n == "NSAPIRegistryQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_registry_query);
  if (n == "NSAPIInject") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_inject);
  if (n == "NSAPIExecCommand") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_exec_command);
  if (n == "NSAPIReload") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_reload);
  if (n == "NSAPIExpandPath") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_expand_path);
  return nullptr;
}

// --- fixture ----------------------------------------------------------------

constexpr const char *kPassword = "s3cret";

class RestControllersTest : public ::testing::Test {
 protected:
  std::shared_ptr<session_manager_interface> session = std::make_shared<session_manager_interface>();
  nscapi::core_wrapper core;

  void SetUp() override {
    g_core = fake_core_state();
    core.load_endpoints(&fake_loader);
    session->set_allowed_hosts("127.0.0.1");
    session->boot();
    // The `password` header implies the user "admin"; what that user may do is
    // left to each test, so a route asking for the wrong grant is a 403 here.
    session->add_user("admin", "role", kPassword);
  }

  void grant(const std::string &name) { session->add_grant("role", name); }

  static Mongoose::Request make_request(const std::string &method, const std::string &url, const std::string &query = "", const std::string &body = "") {
    Mongoose::Request::headers_type headers;
    headers["password"] = kPassword;
    headers["Host"] = "agent:8443";
    return Mongoose::Request("127.0.0.1", true, method, url, query, headers, body);
  }

  static std::unique_ptr<Mongoose::Response> send(Mongoose::Controller &controller, Mongoose::Request request) {
    return std::unique_ptr<Mongoose::Response>(controller.handleRequest(request));
  }
  static std::unique_ptr<Mongoose::Response> send(Mongoose::Controller &controller, const std::string &method, const std::string &url,
                                                  const std::string &query = "", const std::string &body = "") {
    return send(controller, make_request(method, url, query, body));
  }

  // The described request must be refused without the grant, and without any
  // credentials at all.
  static void expect_forbidden(Mongoose::Controller &controller, const std::string &method, const std::string &url) {
    EXPECT_EQ(send(controller, method, url)->getCode(), HTTP_FORBIDDEN) << method << " " << url;
    Mongoose::Request anonymous("127.0.0.1", true, method, url, "", Mongoose::Request::headers_type(), "");
    EXPECT_EQ(send(controller, anonymous)->getCode(), HTTP_FORBIDDEN) << method << " " << url << " (anonymous)";
  }
};

inline json::value parse(Mongoose::Response &response) { return json::parse(response.getBody()); }

inline string_list strings_of(const json::value &list, const char *key) {
  string_list out;
  for (const json::value &v : list.as_array()) out.emplace_back(v.at(key).as_string().c_str());
  return out;
}

}  // namespace rest_test
