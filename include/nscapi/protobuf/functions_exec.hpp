// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <list>
#include <nscapi/dll_defines.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_status.hpp>
#include <string>
#include <vector>

namespace nscapi {
namespace protobuf {
namespace functions {

// Execute request creation
NSCAPI_EXPORT void create_simple_exec_request(const std::string &module, const std::string &command, const std::list<std::string> &args, std::string &request);
NSCAPI_EXPORT void create_simple_exec_request(const std::string &module, const std::string &command, const std::vector<std::string> &args,
                                              std::string &request);

// Say who is asking. `nscp.caller_plugin_id` and `nscp.principal` are what
// plugin_manager::extract_subject_from_header reads; any copy of either key
// already on the message is dropped first, so a request whose bytes came from
// a script or off the wire cannot carry a subject of its own choosing.
// An empty principal leaves that key unset.
NSCAPI_EXPORT void stamp_exec_caller(PB::Commands::ExecuteRequestMessage &message, unsigned int caller_plugin_id, const std::string &principal);
// The same on a serialized request. Returns false, leaving `request` as it
// was, when it does not parse.
NSCAPI_EXPORT bool stamp_exec_caller(std::string &request, unsigned int caller_plugin_id, const std::string &principal);

// Execute response creation
NSCAPI_EXPORT int create_simple_exec_response(const std::string &command, nagiosReturn ret, const std::string &result, std::string &response);
NSCAPI_EXPORT int create_simple_exec_response_unknown(std::string command, std::string result, std::string &response);

// Execute response parsing
NSCAPI_EXPORT int parse_simple_exec_response(const std::string &response, std::list<std::string> &result);

// Execute payload append functions
NSCAPI_EXPORT void append_simple_exec_response_payload(PB::Commands::ExecuteResponseMessage_Response *payload, std::string command, int ret, std::string msg);
NSCAPI_EXPORT void append_simple_exec_request_payload(PB::Commands::ExecuteRequestMessage_Request *payload, std::string command,
                                                      const std::vector<std::string> &arguments);

}  // namespace functions
}  // namespace protobuf
}  // namespace nscapi
