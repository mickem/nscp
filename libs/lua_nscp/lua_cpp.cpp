// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <cmath>
#include <limits>
#include <lua/lua_cpp.hpp>

extern "C" {
#include "lauxlib.h"
#include "lualib.h"
}

#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_plugin_wrapper.hpp>
#include <str/xtos.hpp>

#ifndef TRUE
#define TRUE 1
#endif

lua::Lua_State::Lua_State() : L(luaL_newstate()) {}
lua::Lua_State::~Lua_State() { lua_close(L); }

int lua::lua_wrapper::append_path(const std::string &path) {
  lua_getglobal(L, "package");
  lua_getfield(L, -1, "path");
  std::string cur_path = lua_tostring(L, -1);
  cur_path.append(";");
  cur_path.append(path);
  lua_pop(L, 1);
  lua_pushstring(L, cur_path.c_str());
  lua_setfield(L, -2, "path");
  lua_pop(L, 1);
  return 0;
}

std::string lua::lua_wrapper::get_string(int pos) {
  std::string ret;
  if (get_string(ret, pos)) return ret;
  return "<NOT_A_STRING:" + str::xtos(type(pos)) + ">";
}
std::string lua::lua_wrapper::get_raw_string(int pos) {
  std::string ret;
  if (get_raw_string(ret, pos)) return ret;
  return "<NOT_A_STRING:" + str::xtos(type(pos)) + ">";
}
bool lua::lua_wrapper::get_string(std::string &str, int pos) {
  if (pos == -1) pos = lua_gettop(L);
  if (pos == 0) return false;
  if (is_string(pos))
    str = lua_tostring(L, pos);
  else if (is_number(pos))
    str = str::xtos(lua_tonumber(L, pos));
  else if (is_nil(pos))
    str = "NIL";
  else {
    NSC_DEBUG_MSG("Cannot convert " + str::xtos(type(pos)) + " to string");
    return false;
  }
  return true;
}
bool lua::lua_wrapper::get_raw_string(std::string &str, int pos) {
  if (pos == -1) pos = lua_gettop(L);
  if (pos == 0) return false;
  if (is_string(pos)) {
    std::size_t len;
    const char *cstr = lua_tolstring(L, pos, &len);
    str = std::string(cstr, len);
  } else if (is_number(pos))
    str = str::xtos(lua_tonumber(L, pos));
  else
    return false;
  return true;
}
int lua::lua_wrapper::get_int(int pos) {
  if (pos == -1) pos = lua_gettop(L);
  if (pos == 0) return 0;
  // Every caller of this is inside a lua_CFunction, and Lua is compiled as C:
  // an exception thrown here unwinds through lua_pcall's setjmp frames, which
  // is undefined and in practice terminates the agent. A string that is not a
  // number reads as 0, the same as any other type this cannot convert.
  if (is_string(pos)) return str::stox<int>(lua_tostring(L, pos), 0);
  if (is_number(pos)) {
    // Casting a double that does not fit in an int is undefined: a script
    // passing 1e300, math.huge or 0/0 saturates instead.
    const lua_Number n = lua_tonumber(L, pos);
    if (std::isnan(n)) return 0;
    if (n >= static_cast<lua_Number>((std::numeric_limits<int>::max)())) return (std::numeric_limits<int>::max)();
    if (n <= static_cast<lua_Number>((std::numeric_limits<int>::min)())) return (std::numeric_limits<int>::min)();
    return static_cast<int>(n);
  }
  return 0;
}
bool lua::lua_wrapper::get_boolean(int pos) {
  if (pos == -1) pos = lua_gettop(L);
  if (pos == 0) return false;
  if (is_boolean(pos)) return lua_toboolean(L, pos);
  if (is_number(pos)) return lua_tonumber(L, pos) == 1.0;
  return false;
}

NSCAPI::nagiosReturn lua::lua_wrapper::get_code(int pos) {
  std::string str;
  if (pos == -1) pos = lua_gettop(L);
  if (pos == 0) return NSCAPI::query_return_codes::returnUNKNOWN;
  switch (lua_type(L, pos)) {
    case LUA_TNUMBER: {
      // Only the four Nagios codes are a status; anything else passed through
      // as a result code nothing downstream knows how to report. Checked as a
      // lua_Number before the cast: converting NaN, math.huge or 1e20 to int
      // is undefined. A NaN fails every comparison and lands below.
      const lua_Number n = lua_tonumber(L, pos);
      if (n >= NSCAPI::query_return_codes::returnOK && n <= NSCAPI::query_return_codes::returnUNKNOWN && n == std::floor(n)) return static_cast<int>(n);
      NSC_LOG_ERROR_STD("Invalid code: " + str::xtos(n));
      return NSCAPI::query_return_codes::returnUNKNOWN;
    }
    case LUA_TSTRING:
      return string_to_code(lua_tostring(L, pos));
    case LUA_TBOOLEAN:
      return lua_toboolean(L, pos) ? NSCAPI::query_return_codes::returnOK : NSCAPI::query_return_codes::returnUNKNOWN;
  }
  NSC_LOG_ERROR_STD("Incorrect type: should be error, ok, warning or unknown: " + str::xtos(lua_type(L, pos)));
  return NSCAPI::query_return_codes::returnUNKNOWN;
}

std::list<std::string> lua::lua_wrapper::get_array(const int pos) {
  std::list<std::string> ret;
  const int len = static_cast<int>(lua_rawlen(L, pos));
  for (int i = 1; i <= len; ++i) {
    lua_pushinteger(L, i);
    lua_gettable(L, -2);
    ret.push_back(get_string(-1));
    pop();
  }
  return ret;
}

bool lua::lua_wrapper::pop_boolean() {
  int pos = lua_gettop(L);
  if (pos == 0) return false;
  NSCAPI::nagiosReturn ret = get_boolean(pos);
  lua_pop(L, 1);
  return ret;
}
std::string lua::lua_wrapper::pop_string() {
  std::string ret;
  int top = lua_gettop(L);
  if (top == 0) return "<EMPTY>";
  ret = get_string(top);
  pop();
  return ret;
}
std::string lua::lua_wrapper::pop_raw_string() {
  std::string ret;
  int top = lua_gettop(L);
  if (top == 0) return "<EMPTY>";
  ret = get_raw_string(top);
  pop();
  return ret;
}
bool lua::lua_wrapper::pop_string(std::string &str) {
  int top = lua_gettop(L);
  if (top == 0) return false;
  if (!get_string(str, top)) return false;
  pop();
  return true;
}
bool lua::lua_wrapper::pop_raw_string(std::string &str) {
  int top = lua_gettop(L);
  if (top == 0) return false;
  if (!get_raw_string(str, top)) return false;
  pop();
  return true;
}
bool lua::lua_wrapper::pop_function_ref(int &funref) {
  int top = lua_gettop(L);
  if (top == 0) return false;
  if (!is_function(top)) return false;
  funref = luaL_ref(L, LUA_REGISTRYINDEX);
  if (funref == 0) return false;
  return true;
}
bool lua::lua_wrapper::pop_instance_ref(int &funref) {
  int top = lua_gettop(L);
  if (top == 0) return false;
  funref = luaL_ref(L, LUA_REGISTRYINDEX);
  if (funref == 0) return false;
  return true;
}
int lua::lua_wrapper::pop_int() {
  int ret;
  int top = lua_gettop(L);
  if (top == 0) return 0;
  ret = get_int(top);
  pop();
  return ret;
}
NSCAPI::nagiosReturn lua::lua_wrapper::pop_code() {
  int pos = lua_gettop(L);
  if (pos == 0) return NSCAPI::query_return_codes::returnUNKNOWN;
  NSCAPI::nagiosReturn ret = get_code(pos);
  pop();
  return ret;
}
std::list<std::string> lua::lua_wrapper::pop_array() {
  std::list<std::string> ret;
  int pos = lua_gettop(L);
  if (pos == 0) return ret;
  ret = get_array(pos);
  pop();
  return ret;
}

NSCAPI::nagiosReturn lua::lua_wrapper::string_to_code(std::string str) {
  if ((str == "critical") || (str == "crit") || (str == "error")) {
    return NSCAPI::query_return_codes::returnCRIT;
  } else if ((str == "warning") || (str == "warn")) {
    return NSCAPI::query_return_codes::returnWARN;
  } else if (str == "ok") {
    return NSCAPI::query_return_codes::returnOK;
  } else if (str == "unknown") {
    return NSCAPI::query_return_codes::returnUNKNOWN;
  }
  NSC_LOG_ERROR_STD("Invalid code: " + str);
  return NSCAPI::query_return_codes::returnUNKNOWN;
}

std::string lua::lua_wrapper::code_to_string(NSCAPI::nagiosReturn code) {
  if (code == NSCAPI::query_return_codes::returnCRIT) {
    return "critical";
  } else if (code == NSCAPI::query_return_codes::returnWARN) {
    return "warning";
  } else if (code == NSCAPI::query_return_codes::returnOK) {
    return "ok";
  }
  return "unknown";
}

int lua::lua_wrapper::type(int pos) {
  if (pos == -1) pos = lua_gettop(L);
  if (pos == 0) return LUA_TNIL;
  int type = lua_type(L, pos);
  return type;
}
std::string lua::lua_wrapper::get_type_as_string(int pos) {
  if (pos == -1) pos = lua_gettop(L);
  if (pos == 0) return "<EMPTY>";
  switch (lua_type(L, pos)) {
    case LUA_TNUMBER:
      return "<NUMBER>";
    case LUA_TSTRING:
      return "<STRING>";
    case LUA_TBOOLEAN:
      return "<BOOLEAN>";
    case LUA_TLIGHTUSERDATA:
      return "<LIGHTUSERDATA>";
    case LUA_TTABLE:
      return "<TABLE>";
  }
  return "<UNKNOWN>";
}

void lua::lua_wrapper::push_code(NSCAPI::nagiosReturn code) {
  if (code == NSCAPI::query_return_codes::returnOK)
    lua_pushstring(L, "ok");
  else if (code == NSCAPI::query_return_codes::returnWARN)
    lua_pushstring(L, "warning");
  else if (code == NSCAPI::query_return_codes::returnCRIT)
    lua_pushstring(L, "critical");
  else
    lua_pushstring(L, "unknown");
}
void lua::lua_wrapper::push_string(std::string s) { lua_pushstring(L, s.c_str()); }
void lua::lua_wrapper::push_boolean(bool b) { lua_pushboolean(L, b ? 1 : 0); }
void lua::lua_wrapper::push_int(int b) { lua_pushinteger(L, b); }
void lua::lua_wrapper::push_raw_string(std::string s) { lua_pushlstring(L, s.c_str(), s.size()); }
void lua::lua_wrapper::push_array(const std::list<std::string> &arr) {
  lua_createtable(L, 0, static_cast<int>(arr.size()));
  int i = 1;
  for (const std::string &s : arr) {
    lua_pushnumber(L, i++);
    lua_pushstring(L, s.c_str());
    lua_settable(L, -3);
  }
}
void lua::lua_wrapper::push_array(const std::vector<std::string> &arr) {
  lua_createtable(L, 0, static_cast<int>(arr.size()));
  int i = 1;
  for (const std::string &s : arr) {
    lua_pushnumber(L, i++);
    lua_pushstring(L, s.c_str());
    lua_settable(L, -3);
  }
}
int lua::lua_wrapper::size() { return lua_gettop(L); }
bool lua::lua_wrapper::empty() { return size() == 0; }

void lua::lua_wrapper::log_stack() {
  int args = size();
  NSC_DEBUG_MSG_STD("Invalid lua stack state, dumping stack");
  for (int i = 1; i < args + 1; i++) {
    NSC_DEBUG_MSG_STD(get_type_as_string(i) + ": " + get_string(i));
  }
}

int lua::lua_wrapper::error(std::string s) {
  NSC_LOG_ERROR_STD("Lua raised an error: " + s);
  // Thrown, not raised here: lua_error longjmps, which skips the destructor of
  // every C++ object between it and the script - this message, and whatever
  // the binding still held - so each error leaked them. guarded_call(), which
  // every binding is registered behind, raises it once they are gone.
  throw lua_exception(s);
}

lua::lua_wrapper::stack_trace lua::lua_wrapper::get_stack_trace(int level) {
  lua_Debug ar;
  if (lua_getstack(L, level, &ar)) { /* check function at level */
    lua_getinfo(L, "Sl", &ar);       /* get info about it */
    if (ar.currentline > 0) {        /* is there info? */
      return stack_trace(ar.short_src, ar.currentline);
    }
  }
  return stack_trace("unknown", 0);
}

std::string lua::lua_wrapper::dump_stack() {
  std::string ret;
  int len = size();
  while (!empty()) {
    if (!ret.empty()) ret += ", ";
    int t = type(-1);
    if (t == LUA_TSTRING || t == LUA_TNUMBER) {
      ret += pop_string();
    } else if (t == LUA_TTABLE) {
      std::list<std::string> list = pop_array();
      ret += "<" + str::xtos(list.size()) + ">[";
      for (std::string s : list) {
        ret += s + ", ";
      }
      ret += "]";

    } else if (t == LUA_TFUNCTION) {
      ret += "FUNCTION:???";
      pop();
    } else if (t == LUA_TUSERDATA) {
      ret += "USER_DATA:???";
      pop();
    } else {
      ret += "UNKNOWN:" + str::xtos(t);
      pop();
    }
  }
  return "stack(" + str::xtos(len) + "): " + ret;
}

void lua::lua_wrapper::openlibs() { luaL_openlibs(L); }

int lua::lua_wrapper::loadfile(std::string script) { return luaL_loadfile(L, script.c_str()); }

int lua::lua_wrapper::pcall(int nargs, int nresults, int errfunc) { return lua_pcall(L, nargs, nresults, errfunc); }

std::string lua::lua_wrapper::op_string(int pos, std::string def) { return luaL_optstring(L, pos, def.c_str()); }
std::string lua::lua_wrapper::check_string(int pos) { return luaL_checkstring(L, pos); }

std::list<std::string> lua::lua_wrapper::check_array(int pos) {
  luaL_checktype(L, pos, LUA_TTABLE);
  return get_array(pos);
}

bool lua::lua_wrapper::check_bool(int pos) { return lua_toboolean(L, pos) == TRUE; }
int lua::lua_wrapper::op_int(int pos, int def) { return static_cast<int>(luaL_optinteger(L, pos, def)); }
int lua::lua_wrapper::checkint(int pos) { return static_cast<int>(luaL_checkinteger(L, pos)); }
int lua::lua_wrapper::gc(int what, int data) { return lua_gc(L, what, data); }

void lua::lua_wrapper::remove_userdata(std::string id) {
  lua_pushstring(L, id.c_str());
  lua_pushnil(L);
  lua_settable(L, LUA_REGISTRYINDEX);
}
void lua::lua_wrapper::new_userdata(size_t size) { lua_newuserdata(L, size); }

void lua::lua_wrapper::set_raw_userdata(std::string id, void *data) {
  lua_pushstring(L, id.c_str());
  lua_pushlightuserdata(L, data);
  lua_settable(L, LUA_REGISTRYINDEX);
}

void *lua::lua_wrapper::get_raw_userdata(std::string id) {
  lua_pushstring(L, id.c_str());
  lua_gettable(L, LUA_REGISTRYINDEX);
  void *ret = lua_touserdata(L, -1);
  pop();
  return ret;
}

namespace {
// Every C function a script can call runs behind this: the binding is the
// closure's upvalue. A binding reports an error by throwing (see
// lua_wrapper::error()), which unwinds its frames and runs their destructors;
// the error is raised into the script only here, once no C++ object is left
// above the longjmp lua_error does. An exception a binding did not catch
// becomes a script error too, rather than unwinding through the Lua runtime.
//
// What it does not cover: a luaL_check* in a binding still raises from where
// it is, so those stay ahead of any object with a destructor.
int guarded_call(lua_State *L) {
  const lua_CFunction binding = lua_tocfunction(L, lua_upvalueindex(1));
  try {
    return binding(L);
  } catch (const std::exception &e) {
    luaL_where(L, 1);
    lua_pushstring(L, e.what());
  } catch (...) {
    luaL_where(L, 1);
    lua_pushstring(L, "Unknown exception");
  }
  lua_concat(L, 2);
  return lua_error(L);
}

void push_guarded(lua_State *L, lua_CFunction binding) {
  lua_pushcfunction(L, binding);
  lua_pushcclosure(L, &guarded_call, 1);
}

// luaL_setfuncs, with each function behind guarded_call.
void set_guarded_functions(lua_State *L, const luaL_Reg *list) {
  for (const luaL_Reg *p = list; p && p->name != nullptr; ++p) {
    if (p->func == nullptr) {
      lua_pushboolean(L, 0);  // a placeholder, as luaL_setfuncs treats it
    } else {
      push_guarded(L, p->func);
    }
    lua_setfield(L, -2, p->name);
  }
}

// Helper that mirrors luaL_newlib but works with a pointer (the macro form
// uses sizeof which is wrong on a decayed pointer and emits C4309).
void create_lib_from_pointer(lua_State *L, const luaL_Reg *list) {
  int count = 0;
  for (const luaL_Reg *p = list; p && p->name != nullptr; ++p) ++count;
  luaL_checkversion(L);
  lua_createtable(L, 0, count);
  set_guarded_functions(L, list);
}
}  // namespace

void lua::lua_wrapper::setup_class(const std::string name, const luaL_Reg *ctors, const luaL_Reg *functions, lua_CFunction gc_fn) {
  luaL_newmetatable(L, (internal_user_instance_prefix + name).c_str());
  lua_pushvalue(L, -1);
  lua_setfield(L, -2, "__index");
  if (gc_fn != nullptr) {
    // Register `__gc` BEFORE luaL_setfuncs so a caller-supplied "__gc"
    // entry in `functions` (if any) wins — that path isn't used today
    // but the ordering matches Lua's own newlib helpers.
    lua_pushcfunction(L, gc_fn);
    lua_setfield(L, -2, "__gc");
  }
  set_guarded_functions(L, functions);
  create_lib_from_pointer(L, ctors);
  lua_setglobal(L, name.c_str());
  lua_pop(L, 1);
}

void lua::lua_wrapper::setup_global_function(const std::string name, const lua_CFunction function) {
  push_guarded(L, function);
  lua_setglobal(L, name.c_str());
}

void lua::lua_wrapper::setup_functions(const std::string name, const luaL_Reg *functions) {
  create_lib_from_pointer(L, functions);
  lua_pushvalue(L, -1);
  lua_setfield(L, -1, "__index");
  lua_setglobal(L, name.c_str());
}