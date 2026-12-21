// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <algorithm>
#include <boost/filesystem/operations.hpp>
#include <boost/optional.hpp>
#include <boost/thread.hpp>
#include <cmath>
#include <lua/lua_core.hpp>
#include <lua/lua_cpp.hpp>
#include <lua/lua_script.hpp>
#include <map>
#include <notification/metadata.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_plugin_wrapper.hpp>
#include <nscapi/protobuf/functions_copy.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <scripts/script_nscp.hpp>
#include <scripts/storage_scope.hpp>
#include <vector>

const std::string lua::lua_traits::user_data_tag = "nscp.userdata.info";

scripts::script_information<lua::lua_traits> *lua::lua_traits::get_info(lua::lua_wrapper &instance) {
  auto *info = instance.get_userdata<scripts::script_information<lua::lua_traits> *>(lua::lua_traits::user_data_tag);
  if (info == nullptr) {
    throw lua_exception("Failed to find info.");
  }
  return info;
}
// The arguments a method was called with. Every Core, Registry and Settings
// binding is called as obj:method(...), so the object itself is the first
// stack slot. The syntax checks used to compare the raw stack size with the
// argument count, which let a call one argument short through and then popped
// the object as its first argument; count through this instead.
static int method_args(lua::lua_wrapper &instance) { return instance.size() - 1; }

// Reads the script's registry through the shared lua_State, so it must run
// with the GIL held: resolve the core before a lua_gil::release, never inside
// one. Called unlocked, another thread's Lua on the same state raced the lookup
// and the binding failed now and then with "Failed to find info." under load.
std::shared_ptr<lua::core_provider> get_core(lua::lua_wrapper &instance) {
  const auto info = lua::lua_traits::get_info(instance);
  auto core = info->get_core_provider();
  if (core == nullptr) {
    throw lua::lua_exception("Failed to find core.");
  }
  return core;
}

// What the exception being handled says, for the error raised back into the
// script. Call it only from a catch block. Every binding used to report a bare
// "Unknown exception", which left a failure under load with nothing to go on.
static std::string current_exception_text() {
  try {
    throw;
  } catch (const std::exception &e) {
    return e.what();
  } catch (...) {
    return "Unknown exception";
  }
}
//////////////////////////////////////////////////////////////////////////
// Core Wrapper

struct CoreData {
  const static std::string tag;
};
const std::string CoreData::tag = "core";

int lua::core_wrapper::create_pb_query(lua_State *L) {
  lua_wrapper lua_instance(L);
  try {
    lua_instance.get_user_object_instance<CoreData>();
    std::list<std::string> arguments;
    int arg_count = method_args(lua_instance);
    if (arg_count < 2) return lua_instance.error("Incorrect syntax: create_pb_query(command, args)");
    if (lua_instance.is_table()) {
      std::list<std::string> table = lua_instance.pop_array();
      arguments.insert(arguments.begin(), table.begin(), table.end());
    } else {
      arguments.push_front(lua_instance.pop_string());
    }
    std::string command = lua_instance.pop_string();
    std::string buffer;
    nscapi::protobuf::functions::create_simple_query_request(command, arguments, buffer);
    lua_instance.push_raw_string(buffer);
    return 1;
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
}

int lua::core_wrapper::simple_query(lua_State *L) {
  lua_wrapper lua_instance(L);
  try {
    lua_instance.get_user_object_instance<CoreData>();
    std::list<std::string> arguments;
    const int arg_count = method_args(lua_instance);
    if (arg_count < 2) return lua_instance.error("Incorrect syntax: simple_query(command, args)");
    if (lua_instance.is_table()) {
      std::list<std::string> table = lua_instance.pop_array();
      arguments.insert(arguments.begin(), table.begin(), table.end());
    } else {
      arguments.push_front(lua_instance.pop_string());
    }
    const std::string command = lua_instance.pop_string();
    // NSC_LOG_ERROR_STD(lua_instance.dump_stack());
    std::string message;
    std::string perf;
    NSCAPI::nagiosReturn ret;
    const std::shared_ptr<lua::core_provider> core = get_core(lua_instance);
    {
      lua::lua_gil::release unlocked;
      ret = core->simple_query(command, arguments, message, perf);
    }
    lua_instance.push_code(ret);
    lua_instance.push_string(message);
    lua_instance.push_string(perf);
    // NSC_LOG_ERROR_STD(lua_instance.dump_stack());
    return 3;
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
}
int lua::core_wrapper::query_target(lua_State *L) {
  lua_wrapper lua_instance(L);
  try {
    lua_instance.get_user_object_instance<CoreData>();
    if (method_args(lua_instance) < 3) return lua_instance.error("Incorrect syntax: query_target(target, command, args)");
    std::list<std::string> arguments;
    if (lua_instance.is_table()) {
      std::list<std::string> table = lua_instance.pop_array();
      arguments.insert(arguments.begin(), table.begin(), table.end());
    } else {
      arguments.push_front(lua_instance.pop_string());
    }
    const std::string command = lua_instance.pop_string();
    const std::string target = lua_instance.pop_string();
    std::string message;
    std::string perf;
    NSCAPI::nagiosReturn ret;
    const std::shared_ptr<lua::core_provider> core = get_core(lua_instance);
    {
      lua::lua_gil::release unlocked;
      ret = core->simple_query(target, command, arguments, message, perf);
    }
    lua_instance.push_code(ret);
    lua_instance.push_string(message);
    lua_instance.push_string(perf);
    return 3;
  } catch (...) {
    return lua_instance.error("query_target: " + current_exception_text());
  }
}
int lua::core_wrapper::query_forward(lua_State *L) {
  lua_wrapper lua_instance(L);
  try {
    lua_instance.get_user_object_instance<CoreData>();
    if (method_args(lua_instance) < 4) return lua_instance.error("Incorrect syntax: query_forward(forward_command, target, command, args)");
    std::list<std::string> arguments;
    if (lua_instance.is_table()) {
      std::list<std::string> table = lua_instance.pop_array();
      arguments.insert(arguments.begin(), table.begin(), table.end());
    } else {
      arguments.push_front(lua_instance.pop_string());
    }
    const std::string command = lua_instance.pop_string();
    const std::string target = lua_instance.pop_string();
    const std::string forward_command = lua_instance.pop_string();
    std::string message;
    std::string perf;
    NSCAPI::nagiosReturn ret;
    const std::shared_ptr<lua::core_provider> core = get_core(lua_instance);
    {
      lua::lua_gil::release unlocked;
      ret = core->query_forward(forward_command, target, command, arguments, message, perf);
    }
    lua_instance.push_code(ret);
    lua_instance.push_string(message);
    lua_instance.push_string(perf);
    return 3;
  } catch (...) {
    return lua_instance.error("query_forward: " + current_exception_text());
  }
}
int lua::core_wrapper::query(lua_State *L) {
  lua_wrapper lua_instance(L);
  try {
    lua_instance.get_user_object_instance<CoreData>();
    if (method_args(lua_instance) < 1) return lua_instance.error("Incorrect syntax: query(data)");
    std::string data = lua_instance.pop_string();
    std::string response;
    bool ok;
    const std::shared_ptr<lua::core_provider> core = get_core(lua_instance);
    {
      lua::lua_gil::release unlocked;
      ok = core->query(data, response);
    }
    lua_instance.push_boolean(ok);
    lua_instance.push_raw_string(response);
    return 2;
  } catch (...) {
    return lua_instance.error("query: " + current_exception_text());
  }
}
int lua::core_wrapper::simple_exec(lua_State *L) {
  lua_wrapper lua_instance(L);
  try {
    lua_instance.get_user_object_instance<CoreData>();
    if (method_args(lua_instance) < 3) return lua_instance.error("Incorrect syntax: simple_exec(target, command, arguments)");
    const std::list<std::string> arguments = lua_instance.pop_array();
    const std::string command = lua_instance.pop_string();
    const std::string target = lua_instance.pop_string();
    std::list<std::string> result;
    NSCAPI::nagiosReturn ret;
    const std::shared_ptr<lua::core_provider> core = get_core(lua_instance);
    {
      lua::lua_gil::release unlocked;
      ret = core->exec_simple_command(target, command, arguments, result);
    }
    lua_instance.push_code(ret);
    lua_instance.push_array(result);
    return 2;
  } catch (...) {
    return lua_instance.error("simple_exec: " + current_exception_text());
  }
}
int lua::core_wrapper::exec(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<CoreData>();
  return lua_instance.error("Unsupported API called: Core:exec");
}
namespace {

// How many tags, and how many metadata entries, one submission takes.
const std::size_t most_entries = 64;

// The string or number at `index` as text, or why it is neither. A number is
// written the way a script reads it back, so only a whole one: 1.5 would have
// to become something it is not. Not lua_tolstring() on a number: it turns
// the value into a string in place, which the caller's lua_next() cannot have
// happen to a key.
std::string text_at(lua_State *L, const int index, const std::string &name, std::string &out) {
  const int type = lua_type(L, index);
  if (type == LUA_TSTRING) {
    // With its length: a string that holds a NUL is refused as a control
    // character, not silently cut short at it.
    std::size_t length = 0;
    const char *text = lua_tolstring(L, index, &length);
    out.assign(text, length);
    return std::string();
  }
  if (type == LUA_TNUMBER) {
    const lua_Number number = lua_tonumber(L, index);
    // 2^53: up to there every whole number is one a double holds exactly.
    if (!(number >= -9007199254740992.0 && number <= 9007199254740992.0) || std::floor(number) != number) return name + " is a string or a whole number";
    out = std::to_string(static_cast<long long>(number));
    return std::string();
  }
  return name + " is a string or a whole number";
}

// The table at the top of the stack as the list of tags it is.
std::string read_tags(lua_State *L, std::vector<std::string> &tags) {
  if (!lua_istable(L, -1)) return "tags is a list of strings, e.g. {'backup', 'nightly'}";
  std::string problem;
  lua_pushnil(L);
  while (problem.empty() && lua_next(L, -2) != 0) {
    std::string tag;
    if (lua_type(L, -2) != LUA_TNUMBER)
      problem = "tags is a list of strings, e.g. {'backup', 'nightly'}";
    else if (tags.size() >= most_entries)
      problem = "tags holds more than " + std::to_string(most_entries) + " entries";
    else
      problem = text_at(L, -1, "a tag", tag);
    if (problem.empty()) problem = notification::metadata::problem_with_text("a tag", tag);
    if (problem.empty()) tags.push_back(tag);
    // The value; the key stays for lua_next. When stopping early, both.
    lua_pop(L, problem.empty() ? 1 : 2);
  }
  return problem;
}

// The table at the top of the stack as header metadata: any key, since what a
// key means is between whoever sets it and whoever reads it.
std::string read_metadata(lua_State *L, std::vector<std::pair<std::string, std::string> > &metadata) {
  if (!lua_istable(L, -1)) return "metadata is a table of names and values, e.g. {['my.key'] = 'value'}";
  std::string problem;
  lua_pushnil(L);
  while (problem.empty() && lua_next(L, -2) != 0) {
    std::string key, value;
    if (lua_type(L, -2) != LUA_TSTRING)
      problem = "metadata is a table of names and values, e.g. {['my.key'] = 'value'}";
    else if (metadata.size() >= most_entries)
      problem = "metadata holds more than " + std::to_string(most_entries) + " entries";
    else
      problem = text_at(L, -2, "a metadata key", key);
    if (problem.empty()) problem = notification::metadata::problem_with_text("a metadata key", key);
    if (problem.empty()) problem = text_at(L, -1, "metadata " + key, value);
    if (problem.empty()) problem = notification::metadata::problem_with_text("metadata " + key, value);
    if (problem.empty()) metadata.emplace_back(key, value);
    lua_pop(L, problem.empty() ? 1 : 2);
  }
  // In the order of the keys, not of the table's hash: the same table is the
  // same message every time.
  std::sort(metadata.begin(), metadata.end());
  return problem;
}

// How many host entries one submission takes.
const std::size_t most_hosts = 16;

// The table at the top of the stack as the host entry `host.id` names.
std::string read_host(lua_State *L, scripts::submission_info::host_info &host) {
  if (!lua_istable(L, -1)) return "is a table, e.g. {address = 'nsca://10.0.0.5:5667'}";
  std::string problem;
  lua_pushnil(L);
  while (problem.empty() && lua_next(L, -2) != 0) {
    if (lua_type(L, -2) != LUA_TSTRING) {
      problem = "its fields are named, not numbered";
    } else {
      const std::string key = lua_tostring(L, -2);
      std::string value;
      if (key == "tags") {
        problem = read_tags(L, host.tags);
      } else if (key == "metadata") {
        problem = read_metadata(L, host.metadata);
      } else if (key == "host" || key == "address" || key == "protocol" || key == "comment") {
        problem = text_at(L, -1, key, value);
        if (problem.empty()) problem = notification::metadata::problem_with_text(key, value);
        if (problem.empty()) (key == "host" ? host.host : key == "address" ? host.address : key == "protocol" ? host.protocol : host.comment) = value;
      } else {
        problem = key + " is not a field: the fields are host, address, protocol, comment, tags and metadata";
      }
    }
    lua_pop(L, problem.empty() ? 1 : 2);
  }
  return problem;
}

// The table at the top of the stack as the header's hosts: each entry under
// the id it has, which is what ties it to a target or to the sender.
std::string read_hosts(lua_State *L, std::vector<scripts::submission_info::host_info> &hosts) {
  static const char *const shape = "hosts is a table of entries by id, e.g. {['my-target'] = {address = 'nsca://10.0.0.5:5667'}}";
  if (!lua_istable(L, -1)) return shape;
  std::string problem;
  lua_pushnil(L);
  while (problem.empty() && lua_next(L, -2) != 0) {
    scripts::submission_info::host_info host;
    if (lua_type(L, -2) != LUA_TSTRING)
      problem = shape;
    else if (hosts.size() >= most_hosts)
      problem = "hosts holds more than " + std::to_string(most_hosts) + " entries";
    else
      problem = text_at(L, -2, "a host id", host.id);
    if (problem.empty()) problem = notification::metadata::problem_with_text("a host id", host.id);
    if (problem.empty()) {
      problem = read_host(L, host);
      // By the id alone: a value in it may be a password.
      if (!problem.empty()) problem = "host " + host.id + ": " + problem;
    }
    if (problem.empty()) hosts.push_back(host);
    lua_pop(L, problem.empty() ? 1 : 2);
  }
  // In the order of the ids, as for metadata.
  std::sort(hosts.begin(), hosts.end(), [](const scripts::submission_info::host_info &a, const scripts::submission_info::host_info &b) { return a.id < b.id; });
  return problem;
}

// The `fields` table at the top of the stack, as what it says about a
// submission; or why it cannot be that, with the stack as it was either way.
std::string read_submission_info(lua_State *L, scripts::submission_info &info) {
  static const char *const names = "alias, source, target, sender, tags, metadata, hosts, kind, previous, since and incident";
  // kind, previous, since and incident: short for the nscp.notification.*
  // metadata they are, and checked as that. Set after the `metadata` table,
  // whichever the table's order hands over first, so the short name wins.
  std::vector<std::pair<std::string, std::string> > notification_fields;
  std::string problem;
  lua_pushnil(L);
  while (problem.empty() && lua_next(L, -2) != 0) {
    if (lua_type(L, -2) != LUA_TSTRING) {
      problem = "the fields are named, not numbered";
    } else {
      const std::string key = lua_tostring(L, -2);
      std::string value;
      if (key == "tags") {
        problem = read_tags(L, info.tags);
      } else if (key == "metadata") {
        problem = read_metadata(L, info.metadata);
      } else if (key == "hosts") {
        problem = read_hosts(L, info.hosts);
      } else if (key == "alias" || key == "source" || key == "target" || key == "sender") {
        problem = text_at(L, -1, key, value);
        if (problem.empty()) problem = notification::metadata::problem_with_text(key, value);
        if (problem.empty()) (key == "alias" ? info.alias : key == "source" ? info.source : key == "target" ? info.target : info.sender) = value;
      } else if (std::find(notification::metadata::fields().begin(), notification::metadata::fields().end(), key) != notification::metadata::fields().end()) {
        problem = text_at(L, -1, key, value);
        if (problem.empty()) problem = notification::metadata::problem_with(key, value);
        if (problem.empty()) notification_fields.emplace_back(key, value);
      } else {
        problem = key + " is not a field: the fields are " + names;
      }
    }
    lua_pop(L, problem.empty() ? 1 : 2);
  }
  if (!problem.empty()) return problem;
  for (const auto &field : notification_fields) {
    const std::string key = std::string(notification::metadata::prefix) + field.first;
    info.metadata.erase(
        std::remove_if(info.metadata.begin(), info.metadata.end(), [&key](const std::pair<std::string, std::string> &kv) { return kv.first == key; }),
        info.metadata.end());
    info.metadata.emplace_back(key, field.second);
  }
  return std::string();
}

}  // namespace

int lua::core_wrapper::simple_submit(lua_State *L) {
  lua_wrapper lua_instance(L);
  try {
    lua_instance.get_user_object_instance<CoreData>();
    const int args = method_args(lua_instance);
    if (args < 5 || args > 6) return lua_instance.error("Incorrect syntax: simple_submit(channel, command, code, message, perf[, fields])");
    // What the script says about the submission beside its status: checked
    // here, where it enters.
    scripts::submission_info info;
    if (args == 6) {
      if (!lua_istable(L, -1)) return lua_instance.error("simple_submit: fields is a table, e.g. {alias='backup', target='nagios'}");
      const std::string problem = read_submission_info(L, info);
      if (!problem.empty()) return lua_instance.error("simple_submit: " + problem);
      lua_pop(L, 1);
    }
    const std::string perf = lua_instance.pop_string();
    const std::string message = lua_instance.pop_string();
    const NSCAPI::nagiosReturn code = lua_instance.pop_code();
    const std::string command = lua_instance.pop_string();
    const std::string channel = lua_instance.pop_string();
    std::string result;
    NSCAPI::nagiosReturn ret;
    const std::shared_ptr<lua::core_provider> core = get_core(lua_instance);
    {
      lua::lua_gil::release unlocked;
      ret = core->submit_simple_message(channel, command, code, message, perf, info, result);
    }
    lua_instance.push_boolean(ret == NSCAPI::bool_return::istrue);
    lua_instance.push_string(result);
    return 2;
  } catch (...) {
    return lua_instance.error("simple_submit: " + current_exception_text());
  }
}
int lua::core_wrapper::submit(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<CoreData>();
  return lua_instance.error("Unsupported API called: Core:submit");
}
int lua::core_wrapper::reload(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<CoreData>();
  if (method_args(lua_instance) < 1) return lua_instance.error("Incorrect syntax: reload(module)");
  std::string module = "module";
  const std::string target = lua_instance.pop_string();
  const std::shared_ptr<lua::core_provider> core = get_core(lua_instance);
  lua::lua_gil::release unlocked;
  core->reload(target);
  return 0;
}
int lua::core_wrapper::log(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<CoreData>();
  // log([level], message): the level is optional and defaults to info. With
  // one argument the old count let the call through and parsed the Core object
  // as the level, so scripts call it that way; keep that working, on purpose.
  const int args = method_args(lua_instance);
  if (args < 1) return lua_instance.error("Incorrect syntax: log([level], message)");
  const std::string message = lua_instance.pop_string();
  const std::string level = args >= 2 ? lua_instance.pop_string() : "info";
  // Report the location of the log() call in the Lua script rather than this C++ file.
  std::string file = __FILE__;
  int line = __LINE__;
  lua_Debug ar;
  if (lua_getstack(L, 1, &ar) && lua_getinfo(L, "Sl", &ar)) {
    file = ar.short_src;
    line = ar.currentline;
  }
  get_core(lua_instance)->log(nscapi::logging::parse(level), file, line, message);
  return 0;
}

const luaL_Reg core_functions[] = {{"create_pb_query", &lua::core_wrapper::create_pb_query},
                                   {"simple_query", &lua::core_wrapper::simple_query},
                                   {"query_target", &lua::core_wrapper::query_target},
                                   {"query_forward", &lua::core_wrapper::query_forward},
                                   {"query", &lua::core_wrapper::query},
                                   {"simple_exec", &lua::core_wrapper::simple_exec},
                                   {"exec", &lua::core_wrapper::exec},
                                   {"simple_submit", &lua::core_wrapper::simple_submit},
                                   {"submit", &lua::core_wrapper::submit},
                                   {"reload", &lua::core_wrapper::reload},
                                   {"log", &lua::core_wrapper::log},
                                   {NULL, NULL}};

constexpr luaL_Reg core_ctors[] = {{"new", &lua::core_wrapper::create_core}, {nullptr, nullptr}};

int lua::core_wrapper::create_core(lua_State *L) {
  lua_wrapper instance(L);
  instance.push_user_object_instance<CoreData>();
  return 1;
}

//////////////////////////////////////////////////////////////////////////
// Registry wrapper

struct RegistryData {
  const static std::string tag;
};
const std::string RegistryData::tag = "registry";

boost::optional<int> read_registration(std::string name, lua::lua_wrapper &lua_instance, std::string &command, lua::lua_traits::function &fun,
                                       std::string &description) {
  std::string funname;
  const std::string invalid_syntax = "Incorrect syntax: " + name + "(name, function, description): ";
  const int count = method_args(lua_instance);
  if (count < 3) return lua_instance.error(invalid_syntax + "Too few parameters");
  if (!lua_instance.pop_string(description)) return lua_instance.error(invalid_syntax + "Failed to parse description");
  if (!lua_instance.pop_function_ref(fun.function_ref)) return lua_instance.error(invalid_syntax + "Failed to parse function");
  if (!lua_instance.is_string()) {
    if (!lua_instance.pop_instance_ref(fun.object_ref)) return lua_instance.error(invalid_syntax + "Failed to parse instance");
  }
  if (!lua_instance.pop_string(command)) return lua_instance.error(invalid_syntax + "Failed to parse command name");
  return boost::optional<int>();
}
int lua::registry_wrapper::register_function(lua_State *L) {
  // void = (cmd, function, desc)
  std::string command, description;
  lua::lua_traits::function fundata;
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<RegistryData>();
  boost::optional<int> error = read_registration("query", lua_instance, command, fundata, description);
  if (error) return error.value();

  if (description.empty()) description = "Lua script: " + command;
  lua::lua_traits::get_info(lua_instance)->register_command(scripts::nscp::tags::query_tag, command, description, fundata);
  return 0;
}
int lua::registry_wrapper::register_simple_function(lua_State *L) {
  std::string command, description;
  lua::lua_traits::function fundata;
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<RegistryData>();
  boost::optional<int> error = read_registration("simple_function", lua_instance, command, fundata, description);
  if (error) return error.value();

  if (description.empty()) description = "Lua script: " + command;
  lua::lua_traits::get_info(lua_instance)->register_command(scripts::nscp::tags::simple_query_tag, command, description, fundata);
  return 0;
}
int lua::registry_wrapper::register_cmdline(lua_State *L) {
  lua::lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<RegistryData>();
  return lua_instance.error("Unsupported API called: Registry:cmdline");
}
int lua::registry_wrapper::register_simple_cmdline(lua_State *L) {
  std::string command, description;
  lua::lua_traits::function fundata;
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<RegistryData>();
  boost::optional<int> error = read_registration("simple_cmdline", lua_instance, command, fundata, description);
  if (error) return error.value();
  lua::lua_traits::get_info(lua_instance)->register_command(scripts::nscp::tags::simple_exec_tag, command, description, fundata);
  return 0;
}
int lua::registry_wrapper::subscription(lua_State *L) {
  lua::lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<RegistryData>();
  return lua_instance.error("Unsupported API called: Registry:subscription");
}
int lua::registry_wrapper::simple_subscription(lua_State *L) {
  std::string command, description;
  lua::lua_traits::function fundata;
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<RegistryData>();
  boost::optional<int> error = read_registration("simple_subscription", lua_instance, command, fundata, description);
  if (error) return error.value();
  lua::lua_traits::get_info(lua_instance)->register_command(scripts::nscp::tags::simple_submit_tag, command, description, fundata);
  return 0;
}

const luaL_Reg registry_functions[] = {{"query", &lua::registry_wrapper::register_function},
                                       {"simple_query", &lua::registry_wrapper::register_simple_function},
                                       {"simple_function", &lua::registry_wrapper::register_simple_function},
                                       {"cmdline", &lua::registry_wrapper::register_cmdline},
                                       {"simple_cmdline", &lua::registry_wrapper::register_simple_cmdline},
                                       {"subscription", &lua::registry_wrapper::subscription},
                                       {"simple_subscription", &lua::registry_wrapper::simple_subscription},
                                       {NULL, NULL}};
const luaL_Reg registry_ctors[] = {{"new", &lua::registry_wrapper::create_registry}, {NULL, NULL}};

int lua::registry_wrapper::create_registry(lua_State *L) {
  lua::lua_wrapper instance(L);
  instance.push_user_object_instance<RegistryData>();
  return 1;
}

//////////////////////////////////////////////////////////////////////////
// Settings

struct SettingsData {
  const static std::string tag;
};
const std::string SettingsData::tag = "settings";

std::shared_ptr<lua::settings_provider> get_settings(lua::lua_wrapper &instance) {
  auto info = lua::lua_traits::get_info(instance);
  auto settings = info->get_settings_provider();
  if (settings == NULL) {
    throw lua::lua_exception("Failed to find settings.");
  }
  return settings;
}
int lua::settings_wrapper::get_section(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<SettingsData>();
  if (method_args(lua_instance) < 1) return lua_instance.error("Invalid syntax: get_section(section)");

  const std::string v = lua_instance.pop_string();
  try {
    lua_instance.push_array(get_settings(lua_instance)->get_section(v));
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 1;
}
int lua::settings_wrapper::get_string(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<SettingsData>();
  if (method_args(lua_instance) < 3) return lua_instance.error("Invalid syntax: get_string(section, key, default)");
  std::string v = lua_instance.pop_string();
  std::string k = lua_instance.pop_string();
  std::string s = lua_instance.pop_string();
  try {
    lua_instance.push_string(get_settings(lua_instance)->get_string(s, k, v));
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 1;
}
int lua::settings_wrapper::set_string(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<SettingsData>();
  if (method_args(lua_instance) < 3) return lua_instance.error("Invalid syntax: set_string(section, key, value)");
  std::string v = lua_instance.pop_string();
  std::string k = lua_instance.pop_string();
  std::string s = lua_instance.pop_string();
  try {
    get_settings(lua_instance)->set_string(s, k, v);
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 0;
}
int lua::settings_wrapper::remove_key(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<SettingsData>();
  if (method_args(lua_instance) < 2) return lua_instance.error("Invalid syntax: remove_key(section, key)");
  std::string k = lua_instance.pop_string();
  std::string s = lua_instance.pop_string();
  try {
    get_settings(lua_instance)->remove_key(s, k);
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 0;
}
int lua::settings_wrapper::get_bool(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<SettingsData>();
  if (method_args(lua_instance) < 3) return lua_instance.error("Invalid syntax: get_bool(section, key, default)");
  bool v = lua_instance.pop_boolean();
  std::string k = lua_instance.pop_string();
  std::string s = lua_instance.pop_string();
  try {
    lua_instance.push_boolean(get_settings(lua_instance)->get_bool(s, k, v));
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 1;
}
int lua::settings_wrapper::set_bool(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<SettingsData>();
  if (method_args(lua_instance) < 3) return lua_instance.error("Invalid syntax: set_bool(section, key, value)");
  bool v = lua_instance.pop_boolean();
  std::string k = lua_instance.pop_string();
  std::string s = lua_instance.pop_string();
  try {
    get_settings(lua_instance)->set_bool(s, k, v);
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 0;
}
int lua::settings_wrapper::get_int(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<SettingsData>();
  if (method_args(lua_instance) < 3) return lua_instance.error("Invalid syntax: get_int(section, key, default)");
  int v = lua_instance.pop_int();
  std::string k = lua_instance.pop_string();
  std::string s = lua_instance.pop_string();
  try {
    lua_instance.push_int(get_settings(lua_instance)->get_int(s, k, v));
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 1;
}
int lua::settings_wrapper::set_int(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<SettingsData>();
  if (method_args(lua_instance) < 3) return lua_instance.error("Invalid syntax: set_int(section, key, value)");
  int v = lua_instance.pop_int();
  std::string k = lua_instance.pop_string();
  std::string s = lua_instance.pop_string();
  try {
    get_settings(lua_instance)->set_int(s, k, v);
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 0;
}
int lua::settings_wrapper::save(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<SettingsData>();
  try {
    get_settings(lua_instance)->save();
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 0;
}
int lua::settings_wrapper::register_path(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<SettingsData>();
  if (method_args(lua_instance) < 3) return lua_instance.error("Invalid syntax: register_path(path, title, description)");
  std::string description = lua_instance.pop_string();
  std::string title = lua_instance.pop_string();
  std::string path = lua_instance.pop_string();
  try {
    get_settings(lua_instance)->register_path(path, title, description, false);
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 0;
}

int lua::settings_wrapper::register_key(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<SettingsData>();

  if (method_args(lua_instance) < 6) return lua_instance.error("Invalid syntax: register_key(path, key, type, title, description, default)");
  std::string defaultValue = lua_instance.pop_string();
  std::string description = lua_instance.pop_string();
  std::string title = lua_instance.pop_string();
  std::string type = lua_instance.pop_string();
  std::string key = lua_instance.pop_string();
  std::string path = lua_instance.pop_string();
  try {
    get_settings(lua_instance)->register_key(path, key, type, title, description, defaultValue);
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 0;
}

const luaL_Reg settings_functions[] = {{"get_section", &lua::settings_wrapper::get_section},
                                       {"get_string", &lua::settings_wrapper::get_string},
                                       {"set_string", &lua::settings_wrapper::set_string},
                                       {"remove_key", &lua::settings_wrapper::remove_key},
                                       {"get_bool", &lua::settings_wrapper::get_bool},
                                       {"set_bool", &lua::settings_wrapper::set_bool},
                                       {"get_int", &lua::settings_wrapper::get_int},
                                       {"set_int", &lua::settings_wrapper::set_int},
                                       {"save", &lua::settings_wrapper::save},
                                       {"register_path", &lua::settings_wrapper::register_path},
                                       {"register_key", &lua::settings_wrapper::register_key},
                                       {NULL, NULL}};
const luaL_Reg settings_ctors[] = {{"new", &lua::settings_wrapper::create_settings}, {NULL, NULL}};

int lua::settings_wrapper::create_settings(lua_State *L) {
  lua::lua_wrapper instance(L);
  instance.push_user_object_instance<SettingsData>();
  return 1;
}
//////////////////////////////////////////////////////////////////////////
// Storage

struct StorageData {
  const static std::string tag;
};
const std::string StorageData::tag = "storage";

// A string argument, by position, with its length: a stored value may hold a
// NUL, which lua_tostring into a std::string would cut it at. Raises a Lua
// error for anything but a string or a number, so call it before any C++
// object with a destructor is alive.
static const char *storage_arg(lua_State *L, int pos, std::size_t &len) { return luaL_checklstring(L, pos, &len); }

// The context the calling script's entries are stored under. The scripts of a
// module share its store, so the script is part of it: the alias it was loaded
// under, or - for one run with `nscp lua execute`, which has none - its file
// name. Reads the script's registry, so call it with the GIL held.
static std::string storage_context(lua::lua_wrapper &instance, const std::string &context) {
  const auto info = lua::lua_traits::get_info(instance);
  return scripts::storage_context(info->script_alias.empty() ? boost::filesystem::path(info->script).stem().string() : info->script_alias, context);
}

int lua::storage_wrapper::get_string(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<StorageData>();
  if (method_args(lua_instance) < 2) return lua_instance.error("Invalid syntax: get_string(context, key[, default])");
  std::size_t context_len = 0, key_len = 0, def_len = 0;
  const char *context_ptr = storage_arg(L, 2, context_len);
  const char *key_ptr = storage_arg(L, 3, key_len);
  const char *def_ptr = luaL_optlstring(L, 4, "", &def_len);
  try {
    const std::string context = storage_context(lua_instance, std::string(context_ptr, context_len));
    const std::string key(key_ptr, key_len);
    const std::map<std::string, std::string> entries = get_core(lua_instance)->get_storage(context, key);
    const std::map<std::string, std::string>::const_iterator it = entries.find(key);
    lua_instance.push_raw_string(it == entries.end() ? std::string(def_ptr, def_len) : it->second);
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 1;
}
int lua::storage_wrapper::set_string(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<StorageData>();
  if (method_args(lua_instance) < 3) return lua_instance.error("Invalid syntax: set_string(context, key, value[, flush[, transient[, ttl]]])");
  std::size_t context_len = 0, key_len = 0, value_len = 0;
  const char *context_ptr = storage_arg(L, 2, context_len);
  const char *key_ptr = storage_arg(L, 3, key_len);
  const char *value_ptr = storage_arg(L, 4, value_len);
  const bool flush = lua_toboolean(L, 5) != 0;
  // An entry that expires once unused for `ttl` seconds (0 or none: the
  // core's default, 30 days). A ttl on its own asks for that as well.
  const long long ttl = static_cast<long long>(luaL_optinteger(L, 7, 0));
  if (ttl < 0) return lua_instance.error("Invalid ttl: set_string(context, key, value, flush, transient, ttl) takes a ttl of 0 or more seconds");
  const bool transient = lua_toboolean(L, 6) != 0 || ttl > 0;
  try {
    lua_instance.push_boolean(get_core(lua_instance)
                                  ->put_storage(storage_context(lua_instance, std::string(context_ptr, context_len)), std::string(key_ptr, key_len),
                                                std::string(value_ptr, value_len), flush, transient, ttl));
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 1;
}
int lua::storage_wrapper::get_all(lua_State *L) {
  lua_wrapper lua_instance(L);
  lua_instance.get_user_object_instance<StorageData>();
  if (method_args(lua_instance) < 1) return lua_instance.error("Invalid syntax: get_all(context)");
  std::size_t context_len = 0;
  const char *context_ptr = storage_arg(L, 2, context_len);
  try {
    const std::map<std::string, std::string> entries =
        get_core(lua_instance)->get_storage(storage_context(lua_instance, std::string(context_ptr, context_len)));
    lua_createtable(L, 0, static_cast<int>(entries.size()));
    for (const std::map<std::string, std::string>::value_type &e : entries) {
      lua_pushlstring(L, e.first.c_str(), e.first.size());
      lua_pushlstring(L, e.second.c_str(), e.second.size());
      lua_settable(L, -3);
    }
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 1;
}

const luaL_Reg storage_functions[] = {{"get_string", &lua::storage_wrapper::get_string},
                                      {"set_string", &lua::storage_wrapper::set_string},
                                      {"get_all", &lua::storage_wrapper::get_all},
                                      {NULL, NULL}};
const luaL_Reg storage_ctors[] = {{"new", &lua::storage_wrapper::create_storage}, {NULL, NULL}};

int lua::storage_wrapper::create_storage(lua_State *L) {
  lua::lua_wrapper instance(L);
  instance.push_user_object_instance<StorageData>();
  return 1;
}
//////////////////////////////////////////////////////////////////////////
// traits

static int log_any(lua_State *L, int mode) {
  lua::lua_wrapper lua_instance(L);
  lua::lua_wrapper::stack_trace trace = lua_instance.get_stack_trace();
  if (lua_instance.size() < 1) return lua_instance.error("Invalid syntax: log(message)");
  std::string str = lua_instance.pop_string();
  GET_CORE()->log(mode, trace.first, trace.second, str);
  return 0;
}
static int info(lua_State *L) { return log_any(L, NSCAPI::log_level::info); }
static int error(lua_State *L) { return log_any(L, NSCAPI::log_level::error); }
static int lua_sleep(lua_State *L) {
  lua::lua_wrapper lua_instance(L);
  int time = lua_instance.pop_int();
  // Release the GIL while parked so handlers (scheduler ticks, inbox deliveries)
  // can run on their own threads instead of racing us for the lua_State.
  lua::lua_gil::release unlocked;
  boost::this_thread::sleep(boost::posix_time::milliseconds(time));
  return 0;
}

static int lua_get_setting(lua_State *L) {
  lua::lua_wrapper lua_instance(L);
  if (lua_instance.size() < 3) return lua_instance.error("Invalid syntax: getSetting(section, key, value)");
  std::string v = lua_instance.pop_string();
  std::string k = lua_instance.pop_string();
  std::string s = lua_instance.pop_string();
  try {
    lua_instance.push_string(get_settings(lua_instance)->get_string(s, k, v));
  } catch (...) {
    return lua_instance.error(current_exception_text());
  }
  return 1;
}

const luaL_Reg nscp_funcs[] = {{"sleep", lua_sleep}, {"info", info}, {"print", info}, {"error", error}, {"getSetting", lua_get_setting}, {NULL, NULL}};

void lua::lua_script::luaopen(lua_State *L) {
  lua_wrapper lua_instance(L);

  lua_instance.setup_functions("nscp", nscp_funcs);
  lua_instance.setup_global_function("Core", &lua::core_wrapper::create_core);
  lua_instance.setup_global_function("Registry", &lua::registry_wrapper::create_registry);
  lua_instance.setup_global_function("Settings", &lua::settings_wrapper::create_settings);
  lua_instance.setup_global_function("Storage", &lua::storage_wrapper::create_storage);

  // Templated overload registers `__gc` so the heap-allocated
  // CoreData / RegistryData / SettingsData instances created by
  // push_user_object_instance<T> get freed when the Lua state tears
  // down. The non-templated overload skips __gc and leaks the T.
  lua_instance.setup_class<CoreData>(core_ctors, core_functions);
  lua_instance.setup_class<RegistryData>(registry_ctors, registry_functions);
  lua_instance.setup_class<SettingsData>(settings_ctors, settings_functions);
  lua_instance.setup_class<StorageData>(storage_ctors, storage_functions);

#ifdef HAVE_LUA_PB
  lua_protobuf_PB_Commands_open(L);
#else
  GET_CORE()->log(NSCAPI::log_level::debug, __FILE__, __LINE__, "Lua not compiled with protocol buffer support");
#endif
}

boost::optional<boost::filesystem::path> lua::lua_script::find_script(boost::filesystem::path root, std::string file) {
  std::list<boost::filesystem::path> checks;
  checks.emplace_back(file);
  checks.emplace_back(root / "lua" / file);
  checks.emplace_back(root / file);
  for (boost::filesystem::path c : checks) {
    if (boost::filesystem::exists(c)) return c;
    if (boost::filesystem::exists(c.string() + ".lua")) return boost::optional<boost::filesystem::path>(c.string() + ".lua");
  }
  return {};
}