// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <boost/tokenizer.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_core_wrapper.hpp>
#include <nscapi/nscapi_plugin_wrapper.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_exec.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <nscapi/protobuf/functions_status.hpp>
#include <nscapi/protobuf/functions_submit.hpp>
#include <nscapi/protobuf/storage.hpp>
#include <str/utf8.hpp>
#include <str/xtos.hpp>

#define CORE_LOG_ERROR(msg) get_core()->log(NSCAPI::log_level::error, __FILE__, __LINE__, msg);
#define CORE_LOG_ERROR_EX(msg) get_core()->log(NSCAPI::log_level::error, __FILE__, __LINE__, "Exception in: " + msg);
#define CORE_LOG_ERROR_EXR(msg, ex) \
  get_core()->log(NSCAPI::log_level::error, __FILE__, __LINE__, std::string("Exception in: ") + msg + utf8::utf8_from_native(ex.what()));

const nscapi::core_wrapper *nscapi::core_helper::get_core() { return core_; }
// `key`: a core older than per-key reads answers with the whole context.
inline void add_entry(const ::PB::Storage::StorageResponseMessage::Response::Get &getter, nscapi::core_helper::storage_map &map, const std::string &key) {
  for (const ::PB::Storage::Storage::Entry &e : getter.entry()) {
    if (!key.empty() && e.key() != key) continue;
    map[e.key()] = e.value();
  }
}

bool nscapi::core_helper::read_storage(const std::string &context, storage_map &entries, bool own_only, const std::string &key) {
  PB::Storage::StorageRequestMessage rrm;
  PB::Storage::StorageRequestMessage::Request *payload = rrm.add_payload();

  // The core keys stored entries by the module that owns them, so a get has
  // to say who is asking just as a put does.
  payload->set_plugin_id(plugin_id_);
  payload->mutable_get()->set_context(context);
  payload->mutable_get()->set_own_only(own_only);
  if (!key.empty()) payload->mutable_get()->set_key(key);
  std::string buffer;
  if (!get_core()->storage_query(rrm.SerializeAsString(), buffer)) {
    CORE_LOG_ERROR("Failed to read stored data " + context + ": the core refused the request");
    return false;
  }

  // A get is always answered, with the entries or with why not. So no answer
  // is a request the core could not read, not an empty context.
  PB::Storage::StorageResponseMessage resp_msg;
  if (!resp_msg.ParseFromString(buffer) || resp_msg.payload_size() == 0) {
    CORE_LOG_ERROR("Failed to read stored data " + context + ": the core did not answer the request");
    return false;
  }
  bool ret = true;
  for (const ::PB::Storage::StorageResponseMessage::Response &response_payload : resp_msg.payload()) {
    if (response_payload.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
      CORE_LOG_ERROR("Failed to read stored data " + context + ": " + response_payload.result().message());
      ret = false;
    } else {
      add_entry(response_payload.get(), entries, key);
    }
  }
  return ret;
}

nscapi::core_helper::storage_map nscapi::core_helper::get_storage_strings(std::string context, bool own_only) {
  storage_map ret;
  read_storage(context, ret, own_only);
  return ret;
}

bool nscapi::core_helper::put_storage(std::string context, std::string key, std::string value, bool private_data, bool binary_data, bool flush,
                                      storage_lifetime lifetime) {
  PB::Storage::StorageRequestMessage rrm;
  PB::Storage::StorageRequestMessage::Request *payload = rrm.add_payload();

  payload->set_plugin_id(plugin_id_);
  payload->mutable_put()->mutable_entry()->set_context(context);
  payload->mutable_put()->mutable_entry()->set_key(key);
  payload->mutable_put()->mutable_entry()->set_value(value);
  payload->mutable_put()->mutable_entry()->set_private_data(private_data);
  payload->mutable_put()->mutable_entry()->set_binary_data(binary_data);
  if (lifetime.is_transient) {
    payload->mutable_put()->mutable_entry()->set_lifetime(PB::Storage::Storage::Entry::TRANSIENT);
    payload->mutable_put()->mutable_entry()->set_ttl_seconds(lifetime.ttl_seconds > 0 ? lifetime.ttl_seconds : 0);
  }
  payload->mutable_put()->set_flush(flush);
  std::string buffer;
  if (!get_core()->storage_query(rrm.SerializeAsString(), buffer)) {
    CORE_LOG_ERROR("Failed to store data " + context + ": the core refused the request");
    return false;
  }

  // Stored means the core said so. It answers every put it was handed, so no
  // answer is a request it could not read (one holding a string that is not
  // UTF-8 serializes here and does not parse there) and nothing was stored.
  PB::Storage::StorageResponseMessage resp_msg;
  if (!resp_msg.ParseFromString(buffer) || resp_msg.payload_size() == 0) {
    CORE_LOG_ERROR("Failed to store data " + context + ": the core did not answer the request");
    return false;
  }
  bool ret = true;
  for (const ::PB::Storage::StorageResponseMessage::Response &response_payload : resp_msg.payload()) {
    if (response_payload.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK) {
      CORE_LOG_ERROR("Failed to store data " + context + ": " + response_payload.result().message());
      ret = false;
    }
  }
  return ret;
}

bool nscapi::core_helper::load_module(std::string name, std::string alias) {
  PB::Registry::RegistryRequestMessage rrm;
  PB::Registry::RegistryRequestMessage::Request *payload = rrm.add_payload();

  payload->mutable_control()->set_type(PB::Registry::ItemType::MODULE);
  payload->mutable_control()->set_command(PB::Registry::Command::LOAD);
  payload->mutable_control()->set_name(name);
  if (!alias.empty()) {
    payload->mutable_control()->set_alias(alias);
  }
  std::string buffer;
  get_core()->registry_query(rrm.SerializeAsString(), buffer);

  PB::Registry::RegistryResponseMessage resp_msg;
  resp_msg.ParseFromString(buffer);
  for (const ::PB::Registry::RegistryResponseMessage_Response &response_payload : resp_msg.payload()) {
    if (response_payload.result().code() == PB::Common::Result_StatusCodeType_STATUS_OK) {
      return true;
    } else {
      CORE_LOG_ERROR("Failed to load " + name + ": " + response_payload.result().message());
    }
  }
  return false;
}

bool nscapi::core_helper::unload_module(std::string name) {
  PB::Registry::RegistryRequestMessage rrm;
  PB::Registry::RegistryRequestMessage::Request *payload = rrm.add_payload();

  payload->mutable_control()->set_type(PB::Registry::ItemType::MODULE);
  payload->mutable_control()->set_command(PB::Registry::Command::UNLOAD);
  payload->mutable_control()->set_name(name);
  std::string buffer;
  get_core()->registry_query(rrm.SerializeAsString(), buffer);

  PB::Registry::RegistryResponseMessage resp_msg;
  resp_msg.ParseFromString(buffer);
  for (const ::PB::Registry::RegistryResponseMessage_Response &response_payload : resp_msg.payload()) {
    if (response_payload.result().code() == PB::Common::Result_StatusCodeType_STATUS_OK) {
      return true;
    }
    CORE_LOG_ERROR("Failed to unload " + name + ": " + response_payload.result().message());
  }
  return false;
}

bool nscapi::core_helper::submit_simple_message(const std::string channel, const std::string source_id, const std::string target_id, const std::string command,
                                                const NSCAPI::nagiosReturn code, const std::string &message, const std::string &perf, std::string &response) {
  std::string request, buffer;

  PB::Commands::SubmitRequestMessage request_message;
  request_message.mutable_header()->set_sender_id(source_id);
  request_message.mutable_header()->set_source_id(source_id);
  request_message.mutable_header()->set_recipient_id(target_id);
  request_message.mutable_header()->set_destination_id(target_id);
  request_message.set_channel(channel);

  PB::Commands::QueryResponseMessage::Response *payload = request_message.add_payload();
  payload->set_command(command);
  payload->set_result(protobuf::functions::nagios_status_to_gpb(code));
  PB::Commands::QueryResponseMessage::Response::Line *line = payload->add_lines();
  line->set_message(utf8::make_valid(message));
  if (!perf.empty()) protobuf::functions::parse_performance_data(line, perf);

  request_message.SerializeToString(&request);

  if (!get_core()->submit_message(channel, request, buffer)) {
    response = "Failed to submit message: " + channel;
    return false;
  }
  // The multi parser, since a channel can have several listeners (or be a
  // comma list) and answer with one payload each - and since it reports an
  // answer with no payload as text. parse_simple_submit_response throws on
  // both, out of a helper whose callers are mostly background threads.
  protobuf::functions::parse_multi_submit_response(buffer, response);
  return true;
}

typedef std::list<std::map<std::string, std::string> > list_type;
typedef std::map<std::string, std::string> hash_type;

inline void add_event_keys(const list_type::value_type &v, PB::Commands::EventMessage::Request *payload) {
  for (const hash_type::value_type &e : v) {
    PB::Common::KeyValue *kv = payload->mutable_data()->Add();
    kv->set_key(e.first);
    kv->set_value(e.second);
  }
}
bool nscapi::core_helper::emit_event(const std::string module, const std::string event, std::list<std::map<std::string, std::string> > data,
                                     std::string &error) {
  std::string request, buffer;

  PB::Commands::EventMessage request_message;

  for (const list_type::value_type &v : data) {
    PB::Commands::EventMessage::Request *payload = request_message.add_payload();

    payload->set_event(module + ":" + event);
    add_event_keys(v, payload);
  }
  request_message.SerializeToString(&request);

  if (!get_core()->emit_event(request)) {
    error = "Failed to emit event: " + event;
    return false;
  }
  return true;
}

bool nscapi::core_helper::emit_event(const std::string module, const std::string event, std::map<std::string, std::string> data, std::string &error) {
  std::string request, buffer;

  PB::Commands::EventMessage request_message;

  typedef std::map<std::string, std::string> hash_type;

  PB::Commands::EventMessage::Request *payload = request_message.add_payload();

  payload->set_event(module + ":" + event);
  for (const hash_type::value_type &e : data) {
    PB::Common::KeyValue *kv = payload->mutable_data()->Add();
    kv->set_key(e.first);
    kv->set_value(e.second);
  }
  request_message.SerializeToString(&request);

  if (!get_core()->emit_event(request)) {
    error = "Failed to emit event: " + event;
    return false;
  }
  return true;
}

/**
 * Inject a request command in the core (this will then be sent to the plug-in stack for processing)
 * @param command Command to inject (password should not be included.
 * @param argLen The length of the argument buffer
 * @param **argument The argument buffer
 * @param message The return message buffer
 * @param perf The return performance data buffer
 * @return The return of the command
 */
NSCAPI::nagiosReturn nscapi::core_helper::simple_query(const std::string command, const std::list<std::string> &argument, std::string &msg, std::string &perf,
                                                       std::size_t max_length) {
  std::string response;
  simple_query(command, argument, response);
  if (!response.empty()) {
    try {
      return protobuf::functions::parse_simple_query_response(response, msg, perf, max_length);
    } catch (std::exception &e) {
      CORE_LOG_ERROR_EXR("Failed to extract return message: ", e);
      return NSCAPI::query_return_codes::returnUNKNOWN;
    }
  }
  return NSCAPI::query_return_codes::returnUNKNOWN;
}

namespace {
// Build a QueryRequestMessage with the caller plugin_id (and optional
// principal) stamped into header.metadata, where the core permission
// system can read them. Keys are namespaced with `nscp.` so they don't
// collide with user-defined metadata that scripts may add.
//
// The plugin_id is stamped as a numeric string and resolved to the
// module name by plugin_manager via plugin_cache (trusted). This means
// the calling module cannot lie about its identity: core_helper
// unconditionally stamps the real plugin_id_, and string-substitution
// is done server-side using the trusted plugin registry.
template <class Args>
void build_simple_query_request_impl(int plugin_id, const std::string &principal, const std::string &command, const Args &arguments, std::string &buffer) {
  PB::Commands::QueryRequestMessage message;
  auto *payload = message.add_payload();
  payload->set_command(command);
  for (const std::string &s : arguments) {
    payload->add_arguments(s);
  }
  // Stamp the caller identity. plugin_manager extracts these via
  // extract_subject_from_header() in service/plugins/plugin_manager.cpp.
  auto *meta_plugin = message.mutable_header()->add_metadata();
  meta_plugin->set_key("nscp.caller_plugin_id");
  meta_plugin->set_value(str::xtos(plugin_id));
  if (!principal.empty()) {
    auto *meta_principal = message.mutable_header()->add_metadata();
    meta_principal->set_key("nscp.principal");
    meta_principal->set_value(principal);
  }
  message.SerializeToString(&buffer);
}
}  // namespace

void nscapi::request_builder::build_simple_query_request(int plugin_id, const std::string &principal, const std::string &command,
                                                         const std::list<std::string> &arguments, std::string &buffer) {
  build_simple_query_request_impl(plugin_id, principal, command, arguments, buffer);
}
void nscapi::request_builder::build_simple_query_request(int plugin_id, const std::string &principal, const std::string &command,
                                                         const std::vector<std::string> &arguments, std::string &buffer) {
  build_simple_query_request_impl(plugin_id, principal, command, arguments, buffer);
}

void nscapi::request_builder::build_query_request_on_behalf_of(const std::string &caller_plugin_id_str, const std::string &principal,
                                                               const std::string &command, const std::list<std::string> &arguments, std::string &buffer) {
  PB::Commands::QueryRequestMessage message;
  auto *payload = message.add_payload();
  payload->set_command(command);
  for (const std::string &s : arguments) payload->add_arguments(s);
  if (!caller_plugin_id_str.empty()) {
    auto *m = message.mutable_header()->add_metadata();
    m->set_key("nscp.caller_plugin_id");
    m->set_value(caller_plugin_id_str);
  }
  if (!principal.empty()) {
    auto *m = message.mutable_header()->add_metadata();
    m->set_key("nscp.principal");
    m->set_value(principal);
  }
  message.SerializeToString(&buffer);
}

bool nscapi::core_helper::simple_query(const std::string command, const std::list<std::string> &arguments, std::string &result) {
  std::string request;
  try {
    // Stamp the caller plugin_id unconditionally - the core permission
    // layer needs it to attribute the call to the calling module
    // (NRPEServer, Scheduler, PythonScript, etc.). Principal is empty
    // here; callers that know a sub-identity use simple_query_as
    // instead.
    request_builder::build_simple_query_request(plugin_id_, "", command, arguments, request);
  } catch (std::exception &e) {
    CORE_LOG_ERROR_EXR("Failed to build query request: ", e);
    return NSCAPI::query_return_codes::returnUNKNOWN;
  }
  return get_core()->query(request, result);
}
bool nscapi::core_helper::simple_query(const std::string command, const std::vector<std::string> &arguments, std::string &result) {
  std::string request;
  try {
    request_builder::build_simple_query_request(plugin_id_, "", command, arguments, request);
  } catch (std::exception &e) {
    CORE_LOG_ERROR_EXR("Failed to build query request: ", e);
    return NSCAPI::query_return_codes::returnUNKNOWN;
  }
  return get_core()->query(request, result);
}

NSCAPI::nagiosReturn nscapi::core_helper::simple_query_as(const std::string &principal, const std::string command, const std::list<std::string> &argument,
                                                          std::string &msg, std::string &perf, std::size_t max_length) {
  std::string request;
  try {
    request_builder::build_simple_query_request(plugin_id_, principal, command, argument, request);
  } catch (std::exception &e) {
    CORE_LOG_ERROR_EXR("Failed to build query request: ", e);
    return NSCAPI::query_return_codes::returnUNKNOWN;
  }
  std::string response;
  get_core()->query(request, response);
  if (!response.empty()) {
    try {
      return protobuf::functions::parse_simple_query_response(response, msg, perf, max_length);
    } catch (std::exception &e) {
      CORE_LOG_ERROR_EXR("Failed to extract return message: ", e);
      return NSCAPI::query_return_codes::returnUNKNOWN;
    }
  }
  return NSCAPI::query_return_codes::returnUNKNOWN;
}

bool nscapi::core_helper::simple_query_as(const std::string &principal, const std::string command, const std::list<std::string> &arguments,
                                          std::string &result) {
  std::string request;
  try {
    request_builder::build_simple_query_request(plugin_id_, principal, command, arguments, request);
  } catch (std::exception &e) {
    CORE_LOG_ERROR_EXR("Failed to build query request: ", e);
    return false;
  }
  return get_core()->query(request, result);
}

NSCAPI::nagiosReturn nscapi::core_helper::simple_query_on_behalf_of(const std::string &caller_plugin_id_str, const std::string &principal,
                                                                    const std::string command, const std::list<std::string> &argument, std::string &msg,
                                                                    std::string &perf, std::size_t max_length) {
  std::string request;
  try {
    // Empty caller_plugin_id_str -> fall back to our own. Lets proxy
    // modules pass through whatever metadata they extracted from the
    // inbound request without having to special-case "no upstream
    // identity available" in every call site.
    if (caller_plugin_id_str.empty())
      request_builder::build_simple_query_request(plugin_id_, principal, command, argument, request);
    else
      request_builder::build_query_request_on_behalf_of(caller_plugin_id_str, principal, command, argument, request);
  } catch (std::exception &e) {
    CORE_LOG_ERROR_EXR("Failed to build query request: ", e);
    return NSCAPI::query_return_codes::returnUNKNOWN;
  }
  std::string response;
  get_core()->query(request, response);
  if (!response.empty()) {
    try {
      return protobuf::functions::parse_simple_query_response(response, msg, perf, max_length);
    } catch (std::exception &e) {
      CORE_LOG_ERROR_EXR("Failed to extract return message: ", e);
      return NSCAPI::query_return_codes::returnUNKNOWN;
    }
  }
  return NSCAPI::query_return_codes::returnUNKNOWN;
}

bool nscapi::core_helper::simple_query_on_behalf_of(const std::string &caller_plugin_id_str, const std::string &principal, const std::string command,
                                                    const std::list<std::string> &arguments, std::string &result) {
  return simple_query_on_behalf_of(caller_plugin_id_str, principal, command, arguments, std::map<std::string, std::string>(), result);
}

bool nscapi::core_helper::simple_query_on_behalf_of(const std::string &caller_plugin_id_str, const std::string &principal, const std::string command,
                                                    const std::list<std::string> &arguments, const std::map<std::string, std::string> &metadata,
                                                    std::string &result) {
  std::string request;
  try {
    if (caller_plugin_id_str.empty())
      request_builder::build_simple_query_request(plugin_id_, principal, command, arguments, request);
    else
      request_builder::build_query_request_on_behalf_of(caller_plugin_id_str, principal, command, arguments, request);
    if (!metadata.empty()) {
      // Appended rather than parsed back and rebuilt: two serialised messages
      // after each other read as one, with the header's metadata of both.
      PB::Commands::QueryRequestMessage extra;
      for (const auto &entry : metadata) {
        PB::Common::KeyValue *kv = extra.mutable_header()->add_metadata();
        kv->set_key(entry.first);
        kv->set_value(entry.second);
      }
      request += extra.SerializeAsString();
    }
  } catch (std::exception &e) {
    CORE_LOG_ERROR_EXR("Failed to build query request: ", e);
    return false;
  }
  return get_core()->query(request, result);
}

NSCAPI::nagiosReturn nscapi::core_helper::simple_query_from_nrpe(const std::string command, const std::string &buffer, std::string &message, std::string &perf,
                                                                 std::size_t max_length) {
  boost::tokenizer<boost::char_separator<char>, std::string::const_iterator, std::string> tok(buffer, boost::char_separator<char>("!"));
  std::list<std::string> arglist;
  for (std::string s : tok) arglist.push_back(s);

  std::string response;
  simple_query(command, arglist, response);
  if (!response.empty()) {
    try {
      return protobuf::functions::parse_simple_query_response(response, message, perf, max_length);
    } catch (std::exception &e) {
      CORE_LOG_ERROR_EXR("Failed to extract return message: ", e);
      return NSCAPI::query_return_codes::returnUNKNOWN;
    }
  }
  return NSCAPI::query_return_codes::returnUNKNOWN;
}

NSCAPI::nagiosReturn nscapi::core_helper::simple_query_from_nrpe_as(const std::string &principal, const std::string command, const std::string &buffer,
                                                                    std::string &message, std::string &perf, std::size_t max_length) {
  // Tokenisation matches simple_query_from_nrpe so the on-wire NRPE
  // payload format (`cmd!arg1!arg2`) is parsed identically. The only
  // difference is the identity stamped on the resulting QueryRequest.
  boost::tokenizer<boost::char_separator<char>, std::string::const_iterator, std::string> tok(buffer, boost::char_separator<char>("!"));
  std::list<std::string> arglist;
  for (const std::string &s : tok) arglist.push_back(s);
  return simple_query_as(principal, command, arglist, message, perf, max_length);
}

NSCAPI::nagiosReturn nscapi::core_helper::exec_simple_command(const std::string target, const std::string command, const std::list<std::string> &argument,
                                                              std::list<std::string> &result) {
  std::string request, response;
  protobuf::functions::create_simple_exec_request(target, command, argument, request);
  // Who is asking, as simple_query_as says it for a query: the core resolves
  // the id against its own plugin list, so a module cannot name another.
  protobuf::functions::stamp_exec_caller(request, static_cast<unsigned int>(plugin_id_), "");
  get_core()->exec_command(target, request, response);
  return protobuf::functions::parse_simple_exec_response(response, result);
}

void nscapi::core_helper::register_command(std::string command, std::string description, std::list<std::string> aliases) {
  PB::Registry::RegistryRequestMessage request;

  PB::Registry::RegistryRequestMessage::Request *payload = request.add_payload();
  PB::Registry::RegistryRequestMessage::Request::Registration *regitem = payload->mutable_registration();
  regitem->set_plugin_id(plugin_id_);
  regitem->set_type(PB::Registry::ItemType::QUERY);
  regitem->set_name(command);
  regitem->mutable_info()->set_title(command);
  regitem->mutable_info()->set_description(description);
  for (const std::string &alias : aliases) {
    regitem->add_alias(alias);
  }
  std::string response_string;
  get_core()->registry_query(request.SerializeAsString(), response_string);
  PB::Registry::RegistryResponseMessage response;
  response.ParseFromString(response_string);
  for (int i = 0; i < response.payload_size(); i++) {
    if (response.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK)
      get_core()->log(NSCAPI::log_level::error, __FILE__, __LINE__, "Failed to register " + command + ": " + response.payload(i).result().message());
  }
}

void nscapi::core_helper::register_exec_command(const std::string &verb, const std::string &description) {
  PB::Registry::RegistryRequestMessage request;
  PB::Registry::RegistryRequestMessage::Request::Registration *regitem = request.add_payload()->mutable_registration();
  regitem->set_plugin_id(plugin_id_);
  regitem->set_type(PB::Registry::ItemType::EXEC);
  regitem->set_name(verb);
  regitem->mutable_info()->set_title(verb);
  regitem->mutable_info()->set_description(description);
  std::string response_string;
  get_core()->registry_query(request.SerializeAsString(), response_string);
  PB::Registry::RegistryResponseMessage response;
  response.ParseFromString(response_string);
  for (int i = 0; i < response.payload_size(); i++) {
    if (response.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK)
      get_core()->log(NSCAPI::log_level::error, __FILE__, __LINE__, "Failed to register " + verb + ": " + response.payload(i).result().message());
  }
}

void nscapi::core_helper::unregister_command(std::string command) {
  PB::Registry::RegistryRequestMessage request;

  PB::Registry::RegistryRequestMessage::Request *payload = request.add_payload();
  PB::Registry::RegistryRequestMessage::Request::Registration *regitem = payload->mutable_registration();
  regitem->set_plugin_id(plugin_id_);
  regitem->set_type(PB::Registry::ItemType::QUERY);
  regitem->set_name(command);
  regitem->set_unregister(true);
  regitem->mutable_info()->set_title(command);
  std::string response_string;
  get_core()->registry_query(request.SerializeAsString(), response_string);
  PB::Registry::RegistryResponseMessage response;
  response.ParseFromString(response_string);
  for (int i = 0; i < response.payload_size(); i++) {
    if (response.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK)
      get_core()->log(NSCAPI::log_level::error, __FILE__, __LINE__, "Failed to unregister " + command + ": " + response.payload(i).result().message());
  }
}

void nscapi::core_helper::register_alias(std::string command, std::string description, std::list<std::string> aliases) {
  PB::Registry::RegistryRequestMessage request;

  PB::Registry::RegistryRequestMessage::Request *payload = request.add_payload();
  PB::Registry::RegistryRequestMessage::Request::Registration *regitem = payload->mutable_registration();
  regitem->set_plugin_id(plugin_id_);
  regitem->set_type(PB::Registry::ItemType::QUERY_ALIAS);
  regitem->set_name(command);
  regitem->mutable_info()->set_title(command);
  regitem->mutable_info()->set_description(description);
  for (const std::string &alias : aliases) {
    regitem->add_alias(alias);
  }
  std::string response_string;
  get_core()->registry_query(request.SerializeAsString(), response_string);
  PB::Registry::RegistryResponseMessage response;
  response.ParseFromString(response_string);
  for (int i = 0; i < response.payload_size(); i++) {
    if (response.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK)
      get_core()->log(NSCAPI::log_level::error, __FILE__, __LINE__, "Failed to register " + command + ": " + response.payload(i).result().message());
  }
}

void nscapi::core_helper::unregister_alias(std::string alias) {
  PB::Registry::RegistryRequestMessage request;

  PB::Registry::RegistryRequestMessage::Request *payload = request.add_payload();
  PB::Registry::RegistryRequestMessage::Request::Registration *regitem = payload->mutable_registration();
  regitem->set_plugin_id(plugin_id_);
  regitem->set_type(PB::Registry::ItemType::QUERY_ALIAS);
  regitem->set_name(alias);
  regitem->set_unregister(true);
  regitem->mutable_info()->set_title(alias);
  std::string response_string;
  get_core()->registry_query(request.SerializeAsString(), response_string);
  PB::Registry::RegistryResponseMessage response;
  response.ParseFromString(response_string);
  for (int i = 0; i < response.payload_size(); i++) {
    if (response.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK)
      get_core()->log(NSCAPI::log_level::error, __FILE__, __LINE__, "Failed to unregister " + alias + ": " + response.payload(i).result().message());
  }
}

void nscapi::core_helper::register_channel(const std::string channel) {
  PB::Registry::RegistryRequestMessage request;

  PB::Registry::RegistryRequestMessage::Request *payload = request.add_payload();
  PB::Registry::RegistryRequestMessage::Request::Registration *regitem = payload->mutable_registration();
  regitem->set_plugin_id(plugin_id_);
  regitem->set_type(PB::Registry::ItemType::HANDLER);
  regitem->set_name(channel);
  regitem->mutable_info()->set_title(channel);
  regitem->mutable_info()->set_description("Handler for: " + channel);
  std::string response_string;
  get_core()->registry_query(request.SerializeAsString(), response_string);
  PB::Registry::RegistryResponseMessage response;
  response.ParseFromString(response_string);
  for (int i = 0; i < response.payload_size(); i++) {
    if (response.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK)
      get_core()->log(NSCAPI::log_level::error, __FILE__, __LINE__, "Failed to register " + channel + ": " + response.payload(i).result().message());
  }
}

void nscapi::core_helper::unregister_channel(const std::string channel) {
  PB::Registry::RegistryRequestMessage request;

  PB::Registry::RegistryRequestMessage::Request *payload = request.add_payload();
  PB::Registry::RegistryRequestMessage::Request::Registration *regitem = payload->mutable_registration();
  regitem->set_plugin_id(plugin_id_);
  regitem->set_type(PB::Registry::ItemType::HANDLER);
  regitem->set_name(channel);
  regitem->set_unregister(true);
  regitem->mutable_info()->set_title(channel);
  std::string response_string;
  get_core()->registry_query(request.SerializeAsString(), response_string);
  PB::Registry::RegistryResponseMessage response;
  response.ParseFromString(response_string);
  for (int i = 0; i < response.payload_size(); i++) {
    if (response.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK)
      get_core()->log(NSCAPI::log_level::error, __FILE__, __LINE__, "Failed to unregister " + channel + ": " + response.payload(i).result().message());
  }
}

void nscapi::core_helper::register_event(const std::string event) {
  PB::Registry::RegistryRequestMessage request;

  PB::Registry::RegistryRequestMessage::Request *payload = request.add_payload();
  PB::Registry::RegistryRequestMessage::Request::Registration *regitem = payload->mutable_registration();
  regitem->set_plugin_id(plugin_id_);
  regitem->set_type(PB::Registry::ItemType::EVENT);
  regitem->set_name(event);
  regitem->mutable_info()->set_title(event);
  regitem->mutable_info()->set_description("Handler for: " + event);
  std::string response_string;
  get_core()->registry_query(request.SerializeAsString(), response_string);
  PB::Registry::RegistryResponseMessage response;
  response.ParseFromString(response_string);
  for (int i = 0; i < response.payload_size(); i++) {
    if (response.payload(i).result().code() != PB::Common::Result_StatusCodeType_STATUS_OK)
      get_core()->log(NSCAPI::log_level::error, __FILE__, __LINE__, "Failed to register " + event + ": " + response.payload(i).result().message());
  }
}