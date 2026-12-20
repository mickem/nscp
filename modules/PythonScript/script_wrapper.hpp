// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <memory>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/settings/proxy.hpp>
#include <string>
#include <utility>
#include <vector>

#include "boost_python_wrapper.hpp"
#ifdef WIN32
#undef snprintf
#undef vsnprintf
#endif
#include <boost/thread.hpp>

namespace script_wrapper {

namespace py = boost::python;

namespace thread_support {
static bool enabled = true;
static boost::shared_mutex mutex;

struct log_lock {
  boost::unique_lock<boost::shared_mutex> lock;
  log_lock() : lock(thread_support::mutex, boost::get_system_time() + boost::posix_time::seconds(2)) {
    if (!lock.owns_lock()) {
      // NSC_LOG_ERROR("Failed to get mutex: thread_locker");
    }
  }
};
}  // namespace thread_support

struct thread_locker {
  PyGILState_STATE state;
  thread_locker() {
    if (thread_support::enabled) state = PyGILState_Ensure();
  }

  ~thread_locker() {
    if (thread_support::enabled) PyGILState_Release(state);
  }
};

struct thread_unlocker {
  PyThreadState *state;
  thread_unlocker() {
    if (thread_support::enabled) state = PyEval_SaveThread();
  }
  ~thread_unlocker() {
    if (thread_support::enabled) PyEval_RestoreThread(state);
  }
};

enum status {
  OK = NSCAPI::query_return_codes::returnOK,
  WARN = NSCAPI::query_return_codes::returnWARN,
  CRIT = NSCAPI::query_return_codes::returnCRIT,
  UNKNOWN = NSCAPI::query_return_codes::returnUNKNOWN
};

status nagios_return_to_py(int code);
int py_to_nagios_return(status code);

void log_exception(const std::string &file, int line, std::string context = "");
void log_msg(py::object x);
void log_debug(py::object x);
void log_error(py::object x);
void sleep(unsigned int seconds);
// std::string get_alias();

std::list<std::string> convert(boost::python::list lst);
boost::python::list convert(const std::list<std::string> &lst);
boost::python::list convert(const std::list<std::wstring> &lst);
boost::python::list convert(const std::vector<std::wstring> &lst);

struct functions {
  typedef std::map<std::string, boost::python::handle<> > function_map_type;
  typedef std::list<boost::python::handle<> > function_list_type;
  function_map_type simple_functions;
  function_map_type normal_functions;

  function_map_type simple_cmdline;
  function_map_type normal_cmdline;

  function_map_type simple_handler;
  function_map_type normal_handler;
  // Event handlers, apart from the channel handlers above: an event and a
  // channel may share a name, and a channel handler must never be handed an
  // event (nor an event handler a submission) because of it.
  function_map_type simple_event_handler;
  function_map_type pb_event_handler;

  function_list_type submit_metrics;
  function_list_type fetch_metrics;

  static std::shared_ptr<functions> instance;
  static std::shared_ptr<functions> get() {
    if (!instance) instance = std::make_shared<functions>();
    return instance;
  }
  static void destroy() { instance.reset(); }
  std::list<std::string> get_commands() const {
    std::list<std::string> ret;
    for (const function_map_type::value_type &v : simple_functions) {
      ret.push_back(v.first);
    }
    for (const function_map_type::value_type &v : normal_functions) {
      ret.push_back(v.first);
    }
    return ret;
  }
};

struct function_wrapper {
 private:
  nscapi::core_wrapper *core;
  unsigned int plugin_id;

 public:
  function_wrapper(const function_wrapper &other) : core(other.core), plugin_id(other.plugin_id) {}
  function_wrapper &operator=(const function_wrapper &other) {
    core = other.core;
    plugin_id = other.plugin_id;
    return *this;
  }
  function_wrapper(nscapi::core_wrapper *core, unsigned int plugin_id) : core(core), plugin_id(plugin_id) {}
  typedef std::map<std::string, PyObject *> function_map_type;
  // typedef boost::python::tuple simple_return;

  static std::shared_ptr<function_wrapper> create(unsigned int plugin_id);

  void register_simple_cmdline(std::string name, PyObject *callable);
  void register_cmdline(std::string name, PyObject *callable);
  void register_simple_function(std::string name, PyObject *callable, std::string desc);
  void register_function(std::string name, PyObject *callable, std::string desc);
  void subscribe_function(std::string channel, PyObject *callable);
  void subscribe_simple_function(std::string channel, PyObject *callable);
  int handle_simple_query(const std::string wcmd, std::list<std::string> arguments, std::string &msg, std::string &perf) const;
  int handle_query(const std::string wcmd, const std::string &request, std::string &response) const;
  bool has_function(const std::string command);
  bool has_simple(const std::string command);

  int handle_simple_exec(const std::string cmd, std::list<std::string> arguments, std::string &result) const;
  int handle_exec(const std::string wcmd, const std::string &request, std::string &response) const;
  bool has_cmdline(const std::string command);
  bool has_simple_cmdline(const std::string command);

  int handle_simple_message(const std::string channel, const std::string wsrc, const std::string wcmd, const int code, const std::string &msg,
                            const std::string &perf) const;
  int handle_message(const std::string channel, const std::string &request, std::string &response) const;
  bool has_message_handler(const std::string command);
  bool has_simple_message_handler(const std::string command);

  // `data` is plain C++ on purpose: the dict the handler receives is built
  // inside, under the GIL. Building it in the caller - which holds no GIL, as
  // it runs on whichever thread emitted the event - crashed the agent in
  // PyDict_New on the first event a script subscribed to.
  void on_simple_event(const std::string event, const std::vector<std::pair<std::string, std::string>> &data) const;
  void on_event(const std::string event, const std::string &request) const;
  bool has_event_handler(const std::string event);
  bool has_simple_event_handler(const std::string event);

  void register_submit_metrics(PyObject *callable);
  void register_fetch_metrics(PyObject *callable);
  py::tuple register_event(std::string event, PyObject *callable);
  py::tuple register_event_pb(std::string event, PyObject *callable);
  void submit_metrics(const std::string &request) const;
  void fetch_metrics(std::string &request) const;

  bool has_submit_metrics();
  bool has_metrics_fetcher();

  std::string get_commands();
  py::tuple query(py::object request);
};
struct command_wrapper {
 private:
  nscapi::core_wrapper *core;
  unsigned int plugin_id;

 public:
  command_wrapper(const command_wrapper &other) : core(other.core) {}
  command_wrapper &operator=(const command_wrapper &other) {
    core = other.core;
    return *this;
  }
  command_wrapper(nscapi::core_wrapper *core, unsigned int plugin_id) : core(core), plugin_id(plugin_id) {}

 public:
  static std::shared_ptr<command_wrapper> create(unsigned int plugin_id);

  py::tuple simple_query(std::string command, boost::python::list args);
  py::tuple query(std::string command, py::object request);
  py::tuple simple_exec(std::string target, std::string command, boost::python::list args);
  py::tuple exec(std::string target, std::string request);
  py::tuple simple_submit(std::string channel, std::string command, status code, std::string message, std::string perf);
  py::tuple submit(std::string channel, py::object request);
  bool reload(std::string module);
  bool load_module(std::string name, std::string alias = "");
  bool unload_module(std::string name);
  // Names (module and alias) under which the given plugin instance is loaded,
  // so a script cannot unload the module whose interpreter it runs in.
  static void register_self(unsigned int plugin_id, const std::string &module, const std::string &alias);
  std::string expand_path(std::string module);
};

struct settings_wrapper {
 private:
  nscapi::core_wrapper *core;
  unsigned int plugin_id;
  nscapi::settings_proxy settings;

 public:
  settings_wrapper(const settings_wrapper &other) : core(other.core), plugin_id(other.plugin_id), settings(other.plugin_id, other.core) {}
  settings_wrapper &operator=(const settings_wrapper &other) {
    core = other.core;
    plugin_id = other.plugin_id;
    settings = other.settings;
    return *this;
  }
  settings_wrapper(nscapi::core_wrapper *core, unsigned int plugin_id) : core(core), plugin_id(plugin_id), settings(plugin_id, core) {}

 public:
  static std::shared_ptr<settings_wrapper> create(unsigned int plugin_id);

  std::string get_string(std::string path, std::string key, std::string def = "");
  void set_string(std::string path, std::string key, std::string value);
  void remove_key(std::string path, std::string key);
  bool get_bool(std::string path, std::string key, bool def);
  void set_bool(std::string path, std::string key, bool value);
  int get_int(std::string path, std::string key, int def);
  void set_int(std::string path, std::string key, int value);
  boost::python::list get_section(std::string path);
  void save();
  // NSCAPI::settings_type get_type(std::string stype);
  void settings_register_key(std::string path, std::string key, std::string stype, std::string title, std::string description, std::string defaultValue);
  void settings_register_path(std::string path, std::string title, std::string description);
  py::tuple query(py::object request);
};

// The agent's persistent store (nsclient.db), as one script sees it. The core
// keeps entries per module, so a script reaches what PythonScript scripts
// stored and nothing else; within that, every context is stored under the
// script's name (scripts::storage_context), so two scripts using the same
// context do not share it.
//
// Which module and which script is not something the script says: both come
// from the loader, which registers the globals each script runs in, and
// create() looks the caller up by the globals of the frame that called it.
// Taken from arguments, a script could name another module's plugin id and
// be handed that module's entries.
struct storage_wrapper {
 private:
  nscapi::core_wrapper *core;
  unsigned int plugin_id;
  std::string script_name;

 public:
  storage_wrapper(nscapi::core_wrapper *core, unsigned int plugin_id, std::string script_name)
      : core(core), plugin_id(plugin_id), script_name(std::move(script_name)) {}

  // The store of the script calling it. Throws (a RuntimeError in Python)
  // when the caller is not a script this module loaded - a module a script
  // imports, for one: the script gets the store and hands it on.
  static std::shared_ptr<storage_wrapper> create();

  // Called by the loader, with the GIL held: `globals` is the dict a script
  // runs in, `script_name` what its entries are stored under.
  static void register_script(PyObject *globals, unsigned int plugin_id, const std::string &script_name);
  static void unregister_script(PyObject *globals);

  std::string get_string(std::string context, std::string key, std::string def = "");
  // Held in memory and written at shutdown; with `flush` the core rewrites
  // the file before returning. True only when the core said it was stored.
  // With `transient` (or a `ttl` above 0) the entry is deleted once it has
  // gone unused for `ttl` seconds, 0 being the core's default of 30 days.
  bool set_string(std::string context, std::string key, std::string value, bool flush = false, bool transient = false, long long ttl = 0);
  py::dict get_all(std::string context);

 private:
  nscapi::core_helper::storage_map read(const std::string &context, const std::string &key = std::string());
};
}  // namespace script_wrapper
