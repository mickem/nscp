// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/protobuf/functions_exec.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <nscapi/protobuf/functions_status.hpp>
#include <nscapi/protobuf/functions_submit.hpp>
#include <scripts/script_nscp.hpp>
#include <stdexcept>
#include <str/utf8.hpp>

std::list<std::string> scripts::nscp::settings_provider_impl::get_section(std::string section) { return settings_.get_keys(section); }

std::string scripts::nscp::settings_provider_impl::get_string(std::string path, std::string key, std::string value) {
  return settings_.get_string(path, key, value);
}

void scripts::nscp::settings_provider_impl::set_string(std::string path, std::string key, std::string value) { settings_.set_string(path, key, value); }

void scripts::nscp::settings_provider_impl::remove_key(std::string path, std::string key) { settings_.remove_key(path, key); }

bool scripts::nscp::settings_provider_impl::get_bool(std::string path, std::string key, bool value) { return settings_.get_bool(path, key, value); }

void scripts::nscp::settings_provider_impl::set_bool(std::string path, std::string key, bool value) { settings_.set_bool(path, key, value); }

int scripts::nscp::settings_provider_impl::get_int(std::string path, std::string key, int value) { return settings_.get_int(path, key, value); }

void scripts::nscp::settings_provider_impl::set_int(std::string path, std::string key, int value) { settings_.set_int(path, key, value); }

void scripts::nscp::settings_provider_impl::register_path(std::string path, std::string title, std::string description, bool advanced) {
  settings_.register_path(path, title, description, advanced, false);
}

void scripts::nscp::settings_provider_impl::register_key(std::string path, std::string key, std::string type, std::string title, std::string description,
                                                         std::string defaultValue) {
  settings_.register_key(path, key, "string", title, description, defaultValue, false, false, false);
}

void scripts::nscp::settings_provider_impl::save() { settings_.save(); }

void scripts::nscp::nscp_runtime_impl::register_command(const std::string type, const std::string &command, const std::string &description) {
  if (type == tags::query_tag || type == tags::simple_query_tag) {
    nscapi::core_helper proxy(core_, plugin_id);
    proxy.register_command(command, description);
  }
  if (type == tags::submit_tag || type == tags::simple_submit_tag) {
    nscapi::core_helper proxy(core_, plugin_id);
    proxy.register_channel(command);
  }
}

void scripts::nscp::nscp_runtime_impl::unregister_command(const std::string type, const std::string &command) {
  if (type == tags::query_tag || type == tags::simple_query_tag) {
    nscapi::core_helper proxy(core_, plugin_id);
    proxy.unregister_command(command);
  }
  if (type == tags::submit_tag || type == tags::simple_submit_tag) {
    nscapi::core_helper proxy(core_, plugin_id);
    proxy.unregister_channel(command);
  }
}

bool scripts::nscp::core_provider_impl::submit_simple_message(const std::string channel, const std::string command, const NSCAPI::nagiosReturn code,
                                                              const std::string &message, const std::string &perf, std::string &result) {
  return submit_simple_message(channel, command, code, message, perf, submission_info(), result);
}

bool scripts::nscp::core_provider_impl::submit_simple_message(const std::string channel, const std::string command, const NSCAPI::nagiosReturn code,
                                                              const std::string &message, const std::string &perf, const submission_info &info,
                                                              std::string &result) {
  std::string request, response;
  if (info.empty()) {
    nscapi::protobuf::functions::create_simple_submit_request(channel, command, code, message, perf, request);
  } else {
    // What create_simple_submit_request builds, with the rest filled in: the
    // result's own fields on the result, where a handler reads them, and
    // everything about the submission in the header.
    PB::Commands::SubmitRequestMessage built;
    built.set_channel(channel);
    auto *payload = built.add_payload();
    payload->set_command(command);
    payload->set_result(nscapi::protobuf::functions::nagios_status_to_gpb(code));
    auto *line = payload->add_lines();
    line->set_message(message);
    if (!perf.empty()) nscapi::protobuf::functions::parse_performance_data(line, perf);
    if (!info.alias.empty()) payload->set_alias(info.alias);
    if (!info.source.empty()) payload->set_source(info.source);
    PB::Common::Header *header = built.mutable_header();
    if (!info.target.empty()) header->set_recipient_id(info.target);
    if (!info.sender.empty()) header->set_sender_id(info.sender);
    for (const std::string &tag : info.tags) header->add_tags(tag);
    for (const auto &kv : info.metadata) {
      PB::Common::KeyValue *entry = header->add_metadata();
      entry->set_key(kv.first);
      entry->set_value(kv.second);
    }
    for (const submission_info::host_info &from : info.hosts) {
      PB::Common::Host *host = header->add_hosts();
      host->set_id(from.id);
      if (!from.host.empty()) host->set_host(from.host);
      if (!from.address.empty()) host->set_address(from.address);
      if (!from.protocol.empty()) host->set_protocol(from.protocol);
      if (!from.comment.empty()) host->set_comment(from.comment);
      for (const std::string &tag : from.tags) host->add_tags(tag);
      for (const auto &kv : from.metadata) {
        PB::Common::KeyValue *entry = host->add_metadata();
        entry->set_key(kv.first);
        entry->set_value(kv.second);
      }
    }
    built.SerializeToString(&request);
  }
  // A channel nobody listens to leaves no response to parse, and parsing the
  // empty one threw - out of a Lua call as an error instead of the (false, why)
  // the script is told to expect. Answered the way core_helper answers it.
  if (!core_->submit_message(channel, request, response)) {
    result = "Failed to submit message: " + channel;
    return false;
  }
  // Whether every handler accepted it, not merely whether one was found: a
  // handler that rejected the message used to read as a successful submit.
  // The multi parser also takes the answer of a channel with several
  // listeners, or none, where the single one threw.
  return nscapi::protobuf::functions::parse_multi_submit_response(response, result);
}

NSCAPI::nagiosReturn scripts::nscp::core_provider_impl::simple_query(const std::string &command, const std::list<std::string> &argument, std::string &msg,
                                                                     std::string &perf) {
  std::string request, response;
  nscapi::protobuf::functions::create_simple_query_request(command, argument, request);
  if (!core_->query(request, response)) {
    msg = "Command failed.";
    return NSCAPI::query_return_codes::returnUNKNOWN;
  }
  return nscapi::protobuf::functions::parse_simple_query_response(response, msg, perf, nscapi::protobuf::functions::no_truncation);
}

NSCAPI::nagiosReturn scripts::nscp::core_provider_impl::simple_query(const std::string &target, const std::string &command,
                                                                     const std::list<std::string> &argument, std::string &msg, std::string &perf) {
  std::string request, response;
  PB::Commands::QueryRequestMessage message;
  auto *header = message.mutable_header();
  header->set_recipient_id(target);
  header->set_destination_id(target);
  auto *payload = message.add_payload();
  payload->set_command(command);
  for (const std::string &s : argument) {
    payload->add_arguments(s);
  }
  message.SerializeToString(&request);
  if (!core_->query(request, response)) {
    msg = "Command failed.";
    return NSCAPI::query_return_codes::returnUNKNOWN;
  }
  return nscapi::protobuf::functions::parse_simple_query_response(response, msg, perf, nscapi::protobuf::functions::no_truncation);
}

NSCAPI::nagiosReturn scripts::nscp::core_provider_impl::query_forward(const std::string &forward_command, const std::string &target, const std::string &command,
                                                                      const std::list<std::string> &argument, std::string &msg, std::string &perf) {
  std::string request, response;
  PB::Commands::QueryRequestMessage message;
  auto *header = message.mutable_header();
  // The header command selects the relay's "forward as-is" path (e.g. nrpe_forward),
  // which ships the payload below verbatim instead of re-parsing it locally.
  header->set_command(forward_command);
  header->set_recipient_id(target);
  header->set_destination_id(target);
  auto *payload = message.add_payload();
  payload->set_command(command);
  for (const std::string &s : argument) {
    payload->add_arguments(s);
  }
  message.SerializeToString(&request);
  if (!core_->query(request, response)) {
    msg = "Command failed.";
    return NSCAPI::query_return_codes::returnUNKNOWN;
  }
  return nscapi::protobuf::functions::parse_simple_query_response(response, msg, perf, nscapi::protobuf::functions::no_truncation);
}

NSCAPI::nagiosReturn scripts::nscp::core_provider_impl::exec_simple_command(const std::string target, const std::string command,
                                                                            const std::list<std::string> &argument, std::list<std::string> &result) {
  std::string request, response;
  nscapi::protobuf::functions::create_simple_exec_request(target, command, argument, request);
  nscapi::protobuf::functions::stamp_exec_caller(request, static_cast<unsigned int>(plugin_id_), "");
  // Returned as a status: this used to be declared bool, so the UNKNOWN below
  // reached the caller as `true` - 1, WARNING - and a call nothing could run
  // read as a warning. Worded as PythonScript words it.
  if (!core_->exec_command(target, request, response)) {
    result.push_back("Failed to execute " + command + " on " + target);
    return NSCAPI::query_return_codes::returnUNKNOWN;
  }
  return nscapi::protobuf::functions::parse_simple_exec_response(response, result);
}

bool scripts::nscp::core_provider_impl::exec_command(const std::string target, const std::string &request, std::string &response) {
  // The script composed these bytes, header included: restamp it, so the
  // subject is this module whatever the script wrote there.
  std::string stamped = request;
  nscapi::protobuf::functions::stamp_exec_caller(stamped, static_cast<unsigned int>(plugin_id_), "");
  return core_->exec_command(target, stamped, response);
}

bool scripts::nscp::core_provider_impl::query(const std::string &request, std::string &response) { return core_->query(request, response); }

bool scripts::nscp::core_provider_impl::submit(const std::string target, const std::string &request, std::string &response) {
  return core_->submit_message(target, request, response);
}

bool scripts::nscp::core_provider_impl::reload(const std::string module) { return core_->reload(module); }

void scripts::nscp::core_provider_impl::log(NSCAPI::log_level::level level, const std::string file, int line, const std::string message) {
  core_->log(level, file, line, message);
}

bool scripts::nscp::core_provider_impl::put_storage(const std::string &context, const std::string &key, const std::string &value, bool flush, bool transient,
                                                    long long ttl_seconds) {
  // The store is protobuf strings. One that is not UTF-8 serializes but does
  // not parse on the core's side, which put_storage would report as a plain
  // failure: refuse it here, where the script can be told why.
  if (!utf8::is_valid(context) || !utf8::is_valid(key) || !utf8::is_valid(value)) {
    throw std::invalid_argument("Storage holds UTF-8 text: encode binary data (e.g. as hex) before storing it");
  }
  nscapi::core_helper proxy(core_, plugin_id_);
  return proxy.put_storage(context, key, value, false, false, flush,
                           transient ? nscapi::core_helper::storage_lifetime::transient(ttl_seconds) : nscapi::core_helper::storage_lifetime::persistent());
}

std::map<std::string, std::string> scripts::nscp::core_provider_impl::get_storage(const std::string &context, const std::string &key) {
  nscapi::core_helper proxy(core_, plugin_id_);
  std::map<std::string, std::string> entries;
  // own_only: a script names the context, so it must not be able to name one
  // an older agent left entries in and take them over.
  if (!proxy.read_storage(context, entries, true, key)) {
    // Not an empty map: a script would take that for "never stored", and the
    // usual read-add-write would put its starting value over the real one.
    throw std::runtime_error("Storage could not be read (see the agent's log); nothing was returned");
  }
  return entries;
}

const std::string scripts::nscp::tags::simple_query_tag = "simple:query";
const std::string scripts::nscp::tags::simple_exec_tag = "simple:exec";
const std::string scripts::nscp::tags::simple_submit_tag = "simple:submit";
const std::string scripts::nscp::tags::query_tag = "query";
const std::string scripts::nscp::tags::exec_tag = "exec";
const std::string scripts::nscp::tags::submit_tag = "submit";