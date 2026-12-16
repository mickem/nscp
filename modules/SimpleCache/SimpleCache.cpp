// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "SimpleCache.h"

#include <boost/thread.hpp>
#include <map>
#include <net/socket/socket_helpers.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/functions_submit.hpp>
#include <nscapi/protobuf/nagios.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <parsers/expression/expression.hpp>
#include <str/format.hpp>
#include <utility>
#include <vector>

namespace sh = nscapi::settings_helper;
namespace po = boost::program_options;

struct simple_string_functor {
  std::string value;
  simple_string_functor(std::string value) : value(value) {}
  simple_string_functor(const simple_string_functor &other) : value(other.value) {}
  const simple_string_functor &operator=(const simple_string_functor &other) {
    value = other.value;
    return *this;
  }
  std::string operator()(const std::string, const PB::Common::Header &, const PB::Commands::QueryResponseMessage::Response &) { return value; }
  std::string operator()(const SimpleCache::cache_query &) { return value; }
};
// The host the header names (see functions::header_host), or this agent's
// `hostname` when it names none: a schedule without `source`, a script's
// simple_submit. A check_cache query without host= looks up the same local
// name, so a local result is found the way it is stored.
struct header_host_functor {
  std::string hostname;
  explicit header_host_functor(std::string hostname) : hostname(std::move(hostname)) {}
  std::string operator()(const std::string, const PB::Common::Header &hdr, const PB::Commands::QueryResponseMessage::Response &) {
    std::string host = nscapi::protobuf::functions::header_host(hdr);
    if (host.empty()) host = hostname;
    return host;
  }
  std::string operator()(const SimpleCache::cache_query &query) {
    if (!query.host.empty()) return query.host;
    return hostname;
  }
};
struct payload_command_functor {
  std::string operator()(const std::string, const PB::Common::Header &, const PB::Commands::QueryResponseMessage::Response &payload) {
    return payload.command();
  }
  std::string operator()(const SimpleCache::cache_query &query) { return query.command; }
};
struct channel_functor {
  std::string operator()(const std::string channel, const PB::Common::Header &, const PB::Commands::QueryResponseMessage::Response &) { return channel; }
  std::string operator()(const SimpleCache::cache_query &query) { return query.channel; }
};
struct payload_alias_functor {
  std::string operator()(const std::string, const PB::Common::Header &, const PB::Commands::QueryResponseMessage::Response &payload) { return payload.alias(); }
  std::string operator()(const SimpleCache::cache_query &query) { return query.alias; }
};
struct payload_alias_or_command_functor {
  std::string operator()(const std::string, const PB::Common::Header &, const PB::Commands::QueryResponseMessage::Response &payload) {
    if (!payload.alias().empty()) return payload.alias();
    return payload.command();
  }
  std::string operator()(const SimpleCache::cache_query &query) {
    if (!query.alias.empty()) return query.alias;
    return query.command;
  }
};

std::string simple_string_fun(std::string key) { return key; }
bool SimpleCache::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode) {
  std::string primary_key;
  std::string channel;
  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));

  settings.set_alias(alias, "cache");

  settings.alias().add_path_to_settings()("CACHE", "Section for simple cache module (SimpleCache.dll).");

  settings.alias()
      .add_key_to_settings()
      .add_string("primary index", sh::string_key(&primary_key, "${alias-or-command}"), "PRIMARY CACHE INDEX",
                  "Set this to the value you want to use as unique key for the cache.\nCan be any arbitrary string as well as include any of the following "
                  "special keywords:"
                  "${command} = The command name, ${host} the host, ${channel} the receiving channel, ${alias} the alias for the command, ${alias-or-command} "
                  "= alias if set otherwise command, ${message} = the message data (no escape), ${result} = The result status (number).")

      .add_string("channel", sh::string_key(&channel, "CACHE"), "CHANNEL", "The channel to listen to.")

      .add_string("hostname", sh::string_key(&hostname_, "auto"), "HOSTNAME",
                  "The host name of the monitored computer: the ${host} of a result that does not name a host of its own "
                  "(a schedule without source, a script's simple_submit), and of a check_cache query without host.\n"
                  "Set this to auto (default) to use the windows name of the computer.\n\n"
                  "auto\tHostname\n"
                  "${host}\tHostname\n"
                  "${host_lc}\tHostname in lowercase\n"
                  "${host_uc}\tHostname in uppercase\n"
                  "${domain}\tDomainname\n"
                  "${domain_lc}\tDomainname in lowercase\n"
                  "${domain_uc}\tDomainname in uppercase\n"
                  "${address_ipv4}\tIPv4 address of the computer\n"
                  "${address_ipv6}\tIPv6 address of the computer (lowercase, compressed)\n"
                  "${address_ipv6_lc}\tIPv6 address in lowercase (compressed)\n"
                  "${address_ipv6_uc}\tIPv6 address in uppercase (compressed)\n"
                  "${address_ipv6_lc_comp}\tIPv6 address in lowercase, compressed (2001:db8::7)\n"
                  "${address_ipv6_lc_uncomp}\tIPv6 address in lowercase, uncompressed (2001:0db8:0000:0000:0000:0000:0000:0007)\n"
                  "${address_ipv6_uc_comp}\tIPv6 address in uppercase, compressed\n"
                  "${address_ipv6_uc_uncomp}\tIPv6 address in uppercase, uncompressed\n");

  settings.register_all();
  settings.notify();
  // Expanded from what notify() just stored, so a reload re-reads the setting
  // rather than expanding the previous result again. It reaches the handlers
  // inside the ${host} functors, which are swapped in under the lock below.
  const std::string hostname = socket_helpers::expand_hostname(hostname_);

  nscapi::core_helper core(get_core(), get_id());
  core.register_channel(channel);

  parsers::simple_expression parser;
  parsers::simple_expression::result_type result;
  if (!parser.parse(primary_key, result)) {
    NSC_LOG_ERROR_STD("Failed to parse primary key: " + primary_key)
  }
  // Rebuilt on every reload: take the writer lock so the submission and
  // check threads never iterate a list being appended to, and start empty.
  boost::unique_lock<boost::shared_mutex> lock(cache_mutex_);
  index_lookup_.clear();
  command_lookup_.clear();
  for (parsers::simple_expression::entry &e : result) {
    if (!e.is_variable) {
      index_lookup_.push_back(simple_string_functor(e.name));
      command_lookup_.push_back(simple_string_functor(e.name));
    } else if (e.name == "command") {
      index_lookup_.push_back(payload_command_functor());
      command_lookup_.push_back(payload_command_functor());
    } else if (e.name == "host") {
      index_lookup_.push_back(header_host_functor(hostname));
      command_lookup_.push_back(header_host_functor(hostname));
    } else if (e.name == "channel") {
      index_lookup_.push_back(channel_functor());
      command_lookup_.push_back(channel_functor());
    } else if (e.name == "alias") {
      index_lookup_.push_back(payload_alias_functor());
      command_lookup_.push_back(payload_alias_functor());
    } else if (e.name == "alias-or-command") {
      index_lookup_.push_back(payload_alias_or_command_functor());
      command_lookup_.push_back(payload_alias_or_command_functor());
    } else {
      NSC_LOG_ERROR_STD("Invalid index: " + e.name);
    }
  }
  return true;
}

void SimpleCache::handleNotification(const std::string &channel, const PB::Commands::QueryResponseMessage::Response &request,
                                     PB::Commands::SubmitResponseMessage::Response *response, const PB::Commands::SubmitRequestMessage &request_message) {
  std::string key;
  {
    boost::shared_lock<boost::shared_mutex> lock(cache_mutex_);
    for (index_lookup_function &f : index_lookup_) {
      key += f(channel, request_message.header(), request);
    }
  }
  std::string data = request.SerializeAsString();
  NSC_DEBUG_MSG("Adding to index: " + key);
  {
    boost::unique_lock<boost::shared_mutex> lock(cache_mutex_);
    if (!lock) {
      nscapi::protobuf::functions::append_simple_submit_response_payload(response, request.command(), false, "Failed to get lock");
      return;
    }
    cache_[key] = data;
  }
  nscapi::protobuf::functions::append_simple_submit_response_payload(response, request.command(), true, "message has been cached");
}

void SimpleCache::list_cache(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  cache_query query;
  std::string not_found_msg, not_found_msg_code;
  std::string key;
  po::options_description desc = nscapi::program_options::create_desc(request);

  boost::program_options::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;

  std::string data;
  {
    boost::shared_lock<boost::shared_mutex> lock(cache_mutex_);
    if (!lock) {
      return nscapi::protobuf::functions::set_response_bad(*response, std::string("Failed to get lock"));
    }
    for (const cache_type::value_type &c : cache_) {
      str::format::append_list(data, c.first);
    }
  }
  response->add_lines()->set_message(data);
  response->set_result(nscapi::protobuf::functions::nagios_status_to_gpb(nscapi::plugin_helper::translateReturn(not_found_msg_code)));
}

void SimpleCache::check_cache(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  cache_query query;
  std::string not_found_msg, not_found_msg_code;
  std::string key;
  po::options_description desc = nscapi::program_options::create_desc(request);
  // clang-format off
	desc.add_options()
		("key", po::value<std::string>(&key), "The key (will not be parsed)")
		("host", po::value<std::string>(&query.host), "The host to look for (translates into the key), the module's hostname when not given")
		("command", po::value<std::string>(&query.command), "The command to look for (translates into the key)")
		("channel", po::value<std::string>(&query.channel), "The channel to look for (translates into the key)")
		("alias", po::value<std::string>(&query.alias), "The alias to look for (translates into the key)")
		("not-found-msg", po::value<std::string>(&not_found_msg)->default_value("Entry not found"), "The message to display when a message is not found")
		("not-found-code", po::value<std::string>(&not_found_msg_code)->default_value("unknown"), "The return status to return when a message is not found")
		;
  // clang-format on

  boost::program_options::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;

  if (key.empty()) {
    boost::shared_lock<boost::shared_mutex> lock(cache_mutex_);
    for (command_lookup_function &f : command_lookup_) {
      key += f(query);
    }
  }
  if (key.empty()) return nscapi::program_options::invalid_syntax(desc, request.command(), "No key specified", *response);
  NSC_DEBUG_MSG("Searching for index: " + key);
  boost::optional<std::string> data;
  {
    boost::shared_lock<boost::shared_mutex> lock(cache_mutex_);
    if (!lock) {
      return nscapi::protobuf::functions::set_response_bad(*response, std::string("Failed to get lock"));
    }
    std::map<std::string, std::string>::const_iterator cit = cache_.find(key);
    if (cit != cache_.end()) data = cit->second;
  }
  if (data) {
    response->ParseFromString(data.value());
  } else {
    response->add_lines()->set_message(not_found_msg);
    response->set_result(nscapi::protobuf::functions::nagios_status_to_gpb(nscapi::plugin_helper::translateReturn(not_found_msg_code)));
  }
}