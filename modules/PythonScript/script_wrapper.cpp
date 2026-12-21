// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "script_wrapper.hpp"

#include <boost/algorithm/string.hpp>
#include <boost/thread.hpp>
#include <boost/thread/mutex.hpp>
#include <cstring>
#include <map>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_convert.hpp>
#include <nscapi/protobuf/functions_copy.hpp>
#include <nscapi/protobuf/functions_exec.hpp>
#include <nscapi/protobuf/functions_submit.hpp>
#include <scripts/storage_scope.hpp>
#include <set>
#include <stdexcept>
#include <str/format.hpp>
#include <str/utf8.hpp>

#include "PythonScript.h"
#include "script_identity.hpp"

namespace py = boost::python;

std::shared_ptr<script_wrapper::functions> script_wrapper::functions::instance;

nscapi::core_wrapper *get_core() { return nscapi::plugin_singleton->get_core(); }

script_wrapper::status script_wrapper::nagios_return_to_py(int code) {
  if (code == NSCAPI::query_return_codes::returnOK) return OK;
  if (code == NSCAPI::query_return_codes::returnWARN) return WARN;
  if (code == NSCAPI::query_return_codes::returnCRIT) return CRIT;
  if (code == NSCAPI::query_return_codes::returnUNKNOWN) return UNKNOWN;
  NSC_LOG_ERROR_STD("Invalid return code: " + ::str::xtos(code));
  return UNKNOWN;
}
int script_wrapper::py_to_nagios_return(status code) {
  NSCAPI::nagiosReturn c = NSCAPI::query_return_codes::returnUNKNOWN;
  if (code == OK) return NSCAPI::query_return_codes::returnOK;
  if (code == WARN) return NSCAPI::query_return_codes::returnWARN;
  if (code == CRIT) return NSCAPI::query_return_codes::returnCRIT;
  if (code == UNKNOWN) return NSCAPI::query_return_codes::returnUNKNOWN;
  NSC_LOG_ERROR_STD("Invalid return code: " + ::str::xtos(c));
  return NSCAPI::query_return_codes::returnUNKNOWN;
}

std::string pystr(py::object o) {
  try {
    if (o.ptr() == Py_None) return "";
    if (PyUnicode_Check(o.ptr())) {
      // A str can hold lone surrogates - that is how Python hands back a file
      // name or an environment value which is not valid UTF-8 - and encoding
      // those raises. "Error" was not a registered error handler either, so
      // the lookup itself raised, and the NULL that came back went straight
      // into PyBytes_AsString, which reads Py_TYPE(NULL). "replace" cannot
      // fail, and the bytes object is owned here rather than leaked.
      py::handle<> encoded(py::allow_null(PyUnicode_AsEncodedString(o.ptr(), "utf-8", "replace")));
      char *buffer = NULL;
      Py_ssize_t size = 0;
      if (!encoded || PyBytes_AsStringAndSize(encoded.get(), &buffer, &size) == -1 || buffer == NULL) {
        PyErr_Clear();
        return "Unable to encode python string";
      }
      return std::string(buffer, size);
    }
    return py::extract<std::string>(o);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to convert python string: ", e);
    return "Unable to convert python string";
  } catch (...) {
    try {
      py::object type = o.attr("__class__");
      std::string stype = py::extract<std::string>(type);
      NSC_LOG_ERROR("Failed to convert " + stype + " to string");
    } catch (...) {
      NSC_LOG_ERROR("Failed to convert UNKNOWN to string");
    }
    return "Unable to convert python string ";
  }
}
std::string pystr(py::api::object_item o) {
  try {
    py::object po = o;
    return pystr(po);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to convert python string: ", e);
    return "Unable to convert python string";
  } catch (...) {
    NSC_LOG_ERROR("Failed to convert python string");
    return "Unable to convert python string";
  }
}

py::object pystr(std::string str) { return py::object(py::handle<>(PyUnicode_FromString(str.c_str()))); }

std::list<std::string> script_wrapper::convert(py::list lst) {
  std::list<std::string> ret;
  for (int i = 0; i < len(lst); i++) {
    try {
      py::extract<std::string> es(lst[i]);
      py::extract<long long> ei(lst[i]);
      if (es.check())
        ret.push_back(es());
      else if (ei.check())
        ret.push_back(::str::xtos(ei()));
      else
        NSC_LOG_ERROR_STD("Failed to convert object in list");
    } catch (py::error_already_set &) {
      log_exception(__FILE__, __LINE__);
    } catch (...) {
      NSC_LOG_ERROR_STD("Failed to parse list");
    }
  }
  return ret;
}
py::list script_wrapper::convert(const std::list<std::string> &lst) {
  py::list ret;
  for (const std::string &s : lst) {
    ret.append(s);
  }
  return ret;
}

void script_wrapper::log_msg(py::object x) {
  std::string msg = pystr(x);
  {
    thread_unlocker unlocker;
    NSC_LOG_MESSAGE(msg);
  }
}
void script_wrapper::log_error(py::object x) {
  std::string msg = pystr(x);
  {
    thread_unlocker unlocker;
    NSC_LOG_ERROR_STD(msg);
  }
}
void script_wrapper::log_debug(py::object x) {
  std::string msg = pystr(x);
  {
    thread_unlocker unlocker;
    NSC_DEBUG_MSG(msg);
  }
}
void script_wrapper::sleep(unsigned int ms) {
  {
    thread_unlocker unlocker;
    {
      boost::this_thread::sleep(boost::posix_time::milliseconds(ms));
    }
  }
}

void script_wrapper::log_exception(const std::string &file, const int line, std::string context) {
  const std::string message =
      context.empty() ? "Python script throw unexpected exception" : "Exception in " + context + ": Python script throw unexpected exception";
  if (GET_CORE()->should_log(NSCAPI::log_level::error)) {
    GET_CORE()->log(NSCAPI::log_level::error, file, line, message);
  }
  try {
    PyErr_Print();
    py::object sys = py::import("sys");
    if (sys.is_none()) {
      NSC_LOG_ERROR_EX("Failed to load sys object");
      return;
    }
    py::object err = sys.attr("stderr");
    if (err.is_none()) {
      NSC_LOG_ERROR_EX("Failed to load sys.stderr object");
      return;
    }
    std::string err_text = py::extract<std::string>(err.attr("getvalue")());
    // Empty the buffer once it is logged. It is a StringIO that only a script
    // load ever replaced, so every exception used to be logged together with
    // every traceback before it: a handler that raised on each event grew the
    // log quadratically.
    err.attr("seek")(0);
    err.attr("truncate")(0);
    NSC_LOG_ERROR_STD("Error from python script: " + err_text);
    PyErr_Clear();
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to parse error: ", e);
    PyErr_Clear();
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to parse python error");
    PyErr_Clear();
  }
}

std::shared_ptr<script_wrapper::function_wrapper> script_wrapper::function_wrapper::create(unsigned int plugin_id) {
  return std::make_shared<function_wrapper>(get_core(), plugin_id);
}

void script_wrapper::function_wrapper::subscribe_simple_function(std::string channel, PyObject *callable) {
  try {
    nscapi::core_helper ch(core, plugin_id);
    ch.register_channel(channel);
    py::handle<> h(py::borrowed(callable));
    // return py::object o(h);
    functions::get()->simple_handler[channel] = h;
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to register " + channel + ": ", e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to register " + channel);
  }
}
void script_wrapper::function_wrapper::subscribe_function(std::string channel, PyObject *callable) {
  try {
    nscapi::core_helper ch(core, plugin_id);
    ch.register_channel(channel);
    py::handle<> h(py::borrowed(callable));
    functions::get()->normal_handler[channel] = h;
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to register " + channel + ": ", e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to register " + channel);
  }
}

void script_wrapper::function_wrapper::register_simple_function(std::string name, PyObject *callable, std::string desc) {
  try {
    nscapi::core_helper ch(core, plugin_id);
    ch.register_command(name, desc);
    py::handle<> h(py::borrowed(callable));
    functions::get()->simple_functions[name] = h;
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to register " + name + ": ", e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to register " + name);
  }
}
void script_wrapper::function_wrapper::register_function(std::string name, PyObject *callable, std::string desc) {
  try {
    nscapi::core_helper ch(core, plugin_id);
    ch.register_command(name, desc);
    py::handle<> h(py::borrowed(callable));
    functions::get()->normal_functions[name] = h;
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to register " + name + ": ", e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to register " + name);
  }
}
void script_wrapper::function_wrapper::register_simple_cmdline(std::string name, PyObject *callable) {
  try {
    py::handle<> h(py::borrowed(callable));
    functions::get()->simple_cmdline[name] = h;
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to register " + name + ": ", e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to register " + name);
  }
}
void script_wrapper::function_wrapper::register_cmdline(std::string name, PyObject *callable) {
  try {
    py::handle<> h(py::borrowed(callable));
    functions::get()->normal_cmdline[name] = h;
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to register " + name + ": ", e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to register " + name);
  }
}

std::string pybuf(py::object request, std::string task) {
  if (!PyObject_CheckBuffer(request.ptr())) {
    NSC_LOG_ERROR(task + " failed as input was not a buffer");
    return "";
  }

  Py_buffer buffer;
  if (PyObject_GetBuffer(request.ptr(), &buffer, PyBUF_SIMPLE) == -1) {
    NSC_LOG_ERROR(task + " failed as input was invalid buffer");
    return "";
  }
  std::string req = std::string((const char *)buffer.buf, buffer.len);
  PyBuffer_Release(&buffer);
  return req;
}

py::object pybuf(std::string response) {
  PyObject *pymemview = PyBytes_FromStringAndSize((char *)response.c_str(), response.size());
  return py::object(py::handle<>(pymemview));
}

py::tuple script_wrapper::function_wrapper::query(py::object request) {
  try {
    std::string response;
    std::string req = pybuf(request, "registry query");
    if (req.empty()) {
      return py::make_tuple(false, "Failed to parse request");
    }
    NSCAPI::errorReturn ret = core->registry_query(req, response);
    return py::make_tuple(ret, pybuf(response));
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Query failed: ", e);
    return py::make_tuple(false, utf8::utf8_from_native(e.what()));
  } catch (...) {
    NSC_LOG_ERROR_EX("Query failed");
    return py::make_tuple(false, "");
  }
}
void script_wrapper::function_wrapper::register_submit_metrics(PyObject *callable) {
  try {
    py::handle<> h(py::borrowed(callable));
    functions::get()->submit_metrics.push_back(h);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Query failed: ", e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Query failed");
  }
}
void script_wrapper::function_wrapper::register_fetch_metrics(PyObject *callable) {
  try {
    py::handle<> h(py::borrowed(callable));
    functions::get()->fetch_metrics.push_back(h);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Query failed: ", e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Query failed");
  }
}
py::tuple script_wrapper::function_wrapper::register_event_pb(std::string event, PyObject *callable) {
  try {
    nscapi::core_helper ch(core, plugin_id);
    ch.register_event(event);
    py::handle<> h(py::borrowed(callable));
    functions::get()->pb_event_handler[event] = h;
    return py::make_tuple(true, "");
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Query failed: ", e);
    return py::make_tuple(false, utf8::utf8_from_native(e.what()));
  } catch (...) {
    NSC_LOG_ERROR_EX("Query failed");
    return py::make_tuple(false, std::string());
  }
}

py::tuple script_wrapper::function_wrapper::register_event(std::string event, PyObject *callable) {
  try {
    nscapi::core_helper ch(core, plugin_id);
    ch.register_event(event);
    py::handle<> h(py::borrowed(callable));
    functions::get()->simple_event_handler[event] = h;
    return py::make_tuple(true, "");
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Query failed: ", e);
    return py::make_tuple(false, utf8::utf8_from_native(e.what()));
  } catch (...) {
    NSC_LOG_ERROR_EX("Query failed");
    return py::make_tuple(false, std::string());
  }
}

int script_wrapper::function_wrapper::handle_query(const std::string cmd, const std::string &request, std::string &response) const {
  try {
    // The GIL is what serialises these maps: registration runs from Python and
    // therefore holds it, so take it before the lookup and keep it for the
    // call. The lookup used to run bare, and the iterator was kept across the
    // acquisition that followed - so a script's init() inserting into the same
    // map during a reload could rebalance the tree between the two and leave
    // the iterator pointing at a moved node.
    thread_locker locker;
    functions::function_map_type::iterator it = functions::get()->normal_functions.find(cmd);
    if (it == functions::get()->normal_functions.end()) {
      NSC_LOG_ERROR_STD("Failed to find python function: " + cmd);
      return NSCAPI::cmd_return_codes::returnIgnored;
    }
    {
      try {
        py::tuple ret = py::call<py::tuple>(py::object(it->second).ptr(), cmd, request);
        if (ret.ptr() == Py_None) {
          return NSCAPI::query_return_codes::returnUNKNOWN;
        }
        int ret_code = NSCAPI::query_return_codes::returnUNKNOWN;
        if (py::len(ret) > 0) ret_code = py::extract<int>(ret[0]);
        if (py::len(ret) > 1) response = py::extract<std::string>(ret[1]);
        return ret_code;
      } catch (py::error_already_set &) {
        log_exception(__FILE__, __LINE__);
        return NSCAPI::query_return_codes::returnUNKNOWN;
      }
    }
  } catch (...) {
    NSC_LOG_ERROR_EX(cmd);
    return NSCAPI::query_return_codes::returnUNKNOWN;
  }
}

int script_wrapper::function_wrapper::handle_simple_query(const std::string cmd, std::list<std::string> arguments, std::string &msg, std::string &perf) const {
  try {
    // The GIL is what serialises these maps: registration runs from Python and
    // therefore holds it, so take it before the lookup and keep it for the
    // call. The lookup used to run bare, and the iterator was kept across the
    // acquisition that followed - so a script's init() inserting into the same
    // map during a reload could rebalance the tree between the two and leave
    // the iterator pointing at a moved node.
    thread_locker locker;
    functions::function_map_type::iterator it = functions::get()->simple_functions.find(cmd);
    if (it == functions::get()->simple_functions.end()) {
      NSC_LOG_ERROR_STD("Failed to find python function: " + cmd);
      return NSCAPI::cmd_return_codes::returnIgnored;
    }
    {

      try {
        py::list l;
        for (std::string a : arguments) {
          l.append(a);
        }
        py::object ret = py::call<py::object>(py::object(it->second).ptr(), l);
        if (ret.ptr() == Py_None) {
          msg = "None";
          return NSCAPI::query_return_codes::returnUNKNOWN;
        }
        int ret_code = NSCAPI::query_return_codes::returnUNKNOWN;
        if (len(ret) > 0) {
          ret_code = py::extract<int>(ret[0]);
        }
        if (len(ret) > 1) msg = pystr(ret[1]);
        if (len(ret) > 2) perf = pystr(ret[2]);
        return ret_code;
      } catch (py::error_already_set &) {
        log_exception(__FILE__, __LINE__, cmd);
        msg = "Exception in: " + cmd;
        return NSCAPI::query_return_codes::returnUNKNOWN;
      }
    }
  } catch (const std::exception &e) {
    msg = "Exception in " + cmd + ": " + e.what();
    return NSCAPI::query_return_codes::returnUNKNOWN;
  } catch (...) {
    msg = "Exception in " + cmd;
    return NSCAPI::query_return_codes::returnUNKNOWN;
  }
}

bool script_wrapper::function_wrapper::has_function(const std::string command) {
  // Same maps as the dispatch paths: read them under the GIL.
  thread_locker locker;
  return functions::get()->normal_functions.find(command) != functions::get()->normal_functions.end();
}
bool script_wrapper::function_wrapper::has_simple(const std::string command) {
  // Same maps as the dispatch paths: read them under the GIL.
  thread_locker locker;
  return functions::get()->simple_functions.find(command) != functions::get()->simple_functions.end();
}

int script_wrapper::function_wrapper::handle_exec(const std::string cmd, const std::string &request, std::string &response) const {
  try {
    // The GIL is what serialises these maps: registration runs from Python and
    // therefore holds it, so take it before the lookup and keep it for the
    // call. The lookup used to run bare, and the iterator was kept across the
    // acquisition that followed - so a script's init() inserting into the same
    // map during a reload could rebalance the tree between the two and leave
    // the iterator pointing at a moved node.
    thread_locker locker;
    functions::function_map_type::iterator it = functions::get()->normal_cmdline.find(cmd);
    if (it == functions::get()->normal_cmdline.end()) {
      NSC_LOG_ERROR_STD("Failed to find python function: " + cmd);
      return NSCAPI::cmd_return_codes::returnIgnored;
    }
    {
      try {
        py::tuple ret = py::call<py::tuple>(py::object(it->second).ptr(), cmd, request);
        if (ret.ptr() == Py_None) {
          return NSCAPI::exec_return_codes::returnERROR;
        }
        int ret_code = NSCAPI::exec_return_codes::returnERROR;
        if (py::len(ret) > 0) ret_code = py::extract<int>(ret[0]);
        if (py::len(ret) > 1) response = pystr(ret[1]);
        return ret_code;
      } catch (py::error_already_set &) {
        log_exception(__FILE__, __LINE__, cmd);
        return NSCAPI::exec_return_codes::returnERROR;
      }
    }
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR(cmd, e);
    return NSCAPI::exec_return_codes::returnERROR;
  } catch (...) {
    NSC_LOG_ERROR_EX(cmd);
    return NSCAPI::exec_return_codes::returnERROR;
  }
}

int script_wrapper::function_wrapper::handle_simple_exec(const std::string cmd, std::list<std::string> arguments, std::string &result) const {
  try {
    // The GIL is what serialises these maps: registration runs from Python and
    // therefore holds it, so take it before the lookup and keep it for the
    // call. The lookup used to run bare, and the iterator was kept across the
    // acquisition that followed - so a script's init() inserting into the same
    // map during a reload could rebalance the tree between the two and leave
    // the iterator pointing at a moved node.
    thread_locker locker;
    functions::function_map_type::iterator it = functions::get()->simple_cmdline.find(cmd);
    if (it == functions::get()->simple_cmdline.end()) {
      result = "Failed to find python function: " + cmd;
      NSC_LOG_ERROR_STD(result);
      return NSCAPI::cmd_return_codes::returnIgnored;
    }
    {
      try {
        py::tuple ret = py::call<py::tuple>(py::object(it->second).ptr(), convert(arguments));
        if (ret.ptr() == Py_None) {
          result = "None";
          return NSCAPI::exec_return_codes::returnERROR;
        }
        int ret_code = NSCAPI::exec_return_codes::returnERROR;
        if (py::len(ret) > 0) ret_code = py::extract<int>(ret[0]);
        if (py::len(ret) > 1) result = py::extract<std::string>(ret[1]);
        return ret_code;
      } catch (py::error_already_set &) {
        log_exception(__FILE__, __LINE__, cmd);
        result = "Exception in: " + cmd;
        return NSCAPI::exec_return_codes::returnERROR;
      }
    }
  } catch (const std::exception &e) {
    result = "Exception in " + cmd + ": " + e.what();
    return NSCAPI::exec_return_codes::returnERROR;
  } catch (...) {
    result = "Exception in " + cmd;
    return NSCAPI::exec_return_codes::returnERROR;
  }
}

bool script_wrapper::function_wrapper::has_message_handler(const std::string channel) {
  // Same maps as the dispatch paths: read them under the GIL.
  thread_locker locker;
  return functions::get()->normal_handler.find(channel) != functions::get()->normal_handler.end();
}
bool script_wrapper::function_wrapper::has_simple_message_handler(const std::string channel) {
  // Same maps as the dispatch paths: read them under the GIL.
  thread_locker locker;
  return functions::get()->simple_handler.find(channel) != functions::get()->simple_handler.end();
}

int script_wrapper::function_wrapper::handle_message(const std::string channel, const std::string &request, std::string &response) const {
  try {
    // The GIL is what serialises these maps: registration runs from Python and
    // therefore holds it, so take it before the lookup and keep it for the
    // call. The lookup used to run bare, and the iterator was kept across the
    // acquisition that followed - so a script's init() inserting into the same
    // map during a reload could rebalance the tree between the two and leave
    // the iterator pointing at a moved node.
    thread_locker locker;
    functions::function_map_type::iterator it = functions::get()->normal_handler.find(channel);
    if (it == functions::get()->normal_handler.end()) {
      NSC_LOG_ERROR_STD("Failed to find python handler: " + channel);
      return NSCAPI::api_return_codes::hasFailed;
    }
    {
      int ret_code = NSCAPI::api_return_codes::hasFailed;
      try {
        // A memoryview, as documented, but over a bytes copy it owns. It used to
        // view the caller's string directly, and a handler that kept the view
        // past its return (stored it, handed it to a thread) read freed memory.
        py::object payload = pybuf(request);
        py::object memoryView(py::handle<>(PyMemoryView_FromObject(payload.ptr())));

        py::object ret = py::call<py::object>(py::object(it->second).ptr(), channel, memoryView);
        if (ret.ptr() == Py_None) {
          return NSCAPI::api_return_codes::hasFailed;
        }
        if (py::len(ret) > 0) ret_code = py::extract<bool>(ret[0]) ? NSCAPI::api_return_codes::isSuccess : NSCAPI::api_return_codes::hasFailed;
        if (py::len(ret) > 1) response = py::extract<std::string>(ret[1]);
      } catch (py::error_already_set &) {
        log_exception(__FILE__, __LINE__, channel);
        return NSCAPI::api_return_codes::hasFailed;
      }
      return ret_code;
    }
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR(channel, e);
    return NSCAPI::api_return_codes::hasFailed;
  } catch (...) {
    NSC_LOG_ERROR_EX(channel);
    return NSCAPI::api_return_codes::hasFailed;
  }
}
int script_wrapper::function_wrapper::handle_simple_message(const std::string channel, const std::string source, const std::string command, const int code,
                                                            const std::string &msg, const std::string &perf) const {
  try {
    // The GIL is what serialises these maps: registration runs from Python and
    // therefore holds it, so take it before the lookup and keep it for the
    // call. The lookup used to run bare, and the iterator was kept across the
    // acquisition that followed - so a script's init() inserting into the same
    // map during a reload could rebalance the tree between the two and leave
    // the iterator pointing at a moved node.
    thread_locker locker;
    functions::function_map_type::iterator it = functions::get()->simple_handler.find(channel);
    if (it == functions::get()->simple_handler.end()) {
      NSC_LOG_ERROR_STD("Failed to find python handler: " + channel);
      return NSCAPI::api_return_codes::hasFailed;
    }
    {
      try {
        py::object ret = py::call<py::object>(py::object(it->second).ptr(), channel, source, command, nagios_return_to_py(code), pystr(msg), perf);
        int ret_code = NSCAPI::api_return_codes::hasFailed;
        if (ret.ptr() == Py_None) {
          ret_code = NSCAPI::api_return_codes::isSuccess;
        } else {
          ret_code = py::extract<bool>(ret) ? NSCAPI::api_return_codes::isSuccess : NSCAPI::api_return_codes::hasFailed;
        }
        return ret_code;
      } catch (py::error_already_set &) {
        log_exception(__FILE__, __LINE__, channel);
        return NSCAPI::api_return_codes::hasFailed;
      }
    }
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR(channel, e);
    return NSCAPI::api_return_codes::hasFailed;
  } catch (...) {
    NSC_LOG_ERROR_EX(channel);
    return NSCAPI::api_return_codes::hasFailed;
  }
}

bool script_wrapper::function_wrapper::has_event_handler(const std::string channel) {
  // Same maps as the dispatch paths: read them under the GIL.
  thread_locker locker;
  return functions::get()->pb_event_handler.find(channel) != functions::get()->pb_event_handler.end();
}
bool script_wrapper::function_wrapper::has_simple_event_handler(const std::string channel) {
  // Same maps as the dispatch paths: read them under the GIL.
  thread_locker locker;
  return functions::get()->simple_event_handler.find(channel) != functions::get()->simple_event_handler.end();
}

void script_wrapper::function_wrapper::on_event(const std::string event, const std::string &request) const {
  try {
    // Hold the table for the whole call: the iterator points into it.
    // Under the GIL for the lookup too: registration inserts into this map
    // from Python, so the GIL is what keeps the two apart.
    thread_locker locker;
    const std::shared_ptr<functions> fns = functions::get();
    functions::function_map_type::iterator it = fns->pb_event_handler.find(event);
    if (it == fns->pb_event_handler.end()) {
      NSC_LOG_ERROR_STD("Failed to find python handler: " + event);
      return;
    }
    {
      try {
        // The payload is a serialised protobuf, so it goes in as bytes: as a
        // std::string boost.python would decode it as UTF-8 and raise on the
        // first byte that is not, before the handler ever ran.
        py::call<py::object>(py::object(it->second).ptr(), event, pybuf(request));
      } catch (py::error_already_set &) {
        log_exception(__FILE__, __LINE__, event);
      }
    }
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR(event, e);
  } catch (...) {
    NSC_LOG_ERROR_EX(event);
  }
}
void script_wrapper::function_wrapper::on_simple_event(const std::string event, const std::vector<std::pair<std::string, std::string>> &data) const {
  try {
    // Under the GIL for the lookup too: registration inserts into this map
    // from Python, so the GIL is what keeps the two apart.
    thread_locker locker;
    const std::shared_ptr<functions> fns = functions::get();
    functions::function_map_type::iterator it = fns->simple_event_handler.find(event);
    if (it == fns->simple_event_handler.end()) {
      NSC_LOG_ERROR_STD("Failed to find python handler: " + event);
      return;
    }
    {
      try {
        py::dict dict;
        for (const std::pair<std::string, std::string> &kv : data) dict[kv.first] = kv.second;
        py::call<void>(py::object(it->second).ptr(), event, dict);
      } catch (py::error_already_set &) {
        log_exception(__FILE__, __LINE__, event);
      }
    }
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR(event, e);
  } catch (...) {
    NSC_LOG_ERROR_EX(event);
  }
}

void build_metrics(py::dict &metrics, const PB::Metrics::MetricsBundle &b, const std::string &path) {
  std::string p = "";
  if (!path.empty()) p += path + ".";
  p += b.key();

  for (const PB::Metrics::MetricsBundle &b2 : b.children()) {
    build_metrics(metrics, b2, p);
  }

  for (const PB::Metrics::Metric &v : b.value()) {
    double value = 0;
    if (v.has_string_value())
      metrics[p + "." + v.key()] = v.string_value().value();
    else if (nscapi::metrics::numeric_value(v, value))
      metrics[p + "." + v.key()] = str::xtos(value);
  }
}

void script_wrapper::function_wrapper::submit_metrics(const std::string &request) const {
  thread_locker locker;
  {
    py::dict metrics;
    PB::Metrics::MetricsMessage msg;
    msg.ParseFromString(request);
    for (const PB::Metrics::MetricsMessage::Response &p : msg.payload()) {
      for (const PB::Metrics::MetricsBundle &b : p.bundles()) {
        build_metrics(metrics, b, "");
      }
    }

    try {
      // The list itself is registered from Python, so walk it under the GIL.
      thread_locker inner_locker;
      for (functions::function_list_type::value_type &v : functions::get()->submit_metrics) {
        try {
          py::call<py::object>(py::object(v).ptr(), metrics, pystr(""));
        } catch (py::error_already_set &) {
          log_exception(__FILE__, __LINE__);
        }
      }
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("Submission failed", e);
    } catch (...) {
      NSC_LOG_ERROR_EX("Submission failed");
    }
  }
}
namespace {
// A string field of the dict form, or "" when it is missing or is not a string.
std::string metric_meta(const py::dict &value, const char *key) {
  if (!value.has_key(key)) return "";
  const py::extract<std::string> extracter(value[key]);
  return extracter.check() ? std::string(extracter) : std::string();
}

// The `labels` field of the dict form, written onto the metric as dimensions.
// Only the OpenMetrics renderer reads them, and it reads them alongside the
// key, so a script gains labels without its metric moving in the flat JSON
// view, in Graphite or in a `submit_metrics` callback.
//
// A label whose name or value is not a string is skipped rather than
// stringified: guessing at what `{"port": 8080}` was meant to mean is how a
// label value ends up spelled differently from one release to the next. An
// empty value is skipped too, since `x=""` and an absent `x` are the same
// series to a scraper, so emitting one would silently collide with a sample
// that has it filled in.
void set_metric_labels(PB::Metrics::Metric *metric, const py::dict &value, const std::string &key) {
  if (!value.has_key("labels")) return;
  const py::extract<py::dict> labelExtr(value["labels"]);
  if (!labelExtr.check()) {
    // A list of tuples or a bare string is the shape somebody reaches for
    // first, and silently publishing the metric unlabelled leaves them
    // reading a scrape that is missing the dimension with nothing to say why.
    // Once per key, like the unknown-type path, rather than every ten seconds.
    static std::set<std::string> reported;
    if (reported.insert(key).second) {
      NSC_LOG_ERROR("Ignoring the labels on '" + key + "': labels must be a dict of strings. Publishing the metric without them.");
    }
    return;
  }
  const py::dict labels = labelExtr;
  const py::list names = labels.keys();
  for (int i = 0; i < len(names); ++i) {
    const py::extract<std::string> name(names[i]);
    const py::extract<std::string> text(labels[names[i]]);
    if (!name.check() || !text.check()) continue;
    if (std::string(name).empty() || std::string(text).empty()) continue;
    PB::Common::KeyValue *dim = metric->add_dims();
    dim->set_key(name);
    dim->set_value(text);
  }
}

// Sets the metric's value from a Python scalar, typed as `type` says. Returns
// false for a value that is neither a string nor a number, which is the one
// case where there is nothing to report at all.
bool set_metric_value(PB::Metrics::Metric *metric, const py::object &value, const std::string &type, const std::string &key) {
  const py::extract<std::string> strExtr(value);
  if (strExtr.check()) {
    metric->mutable_string_value()->set_value(strExtr);
    return true;
  }
  double number = 0;
  const py::extract<int> intExtr(value);
  if (intExtr.check()) {
    number = intExtr;
  } else {
    const py::extract<double> dblExtr(value);
    if (!dblExtr.check()) return false;
    number = dblExtr;
  }
  if (type.empty() || type == "gauge") {
    metric->mutable_gauge_value()->set_value(number);
    return true;
  }
  if (type == "counter") {
    metric->mutable_counter_value()->set_value(number);
    return true;
  }
  if (type == "unknown" || type == "untyped") {
    metric->mutable_untyped_value()->set_value(number);
    return true;
  }
  // A typo here would otherwise be invisible: the metric would quietly be a
  // gauge and the script author would never find out. Said once per key and
  // spelling rather than on every snapshot, which is every ten seconds.
  static std::set<std::string> reported;
  if (reported.insert(key + "\x1f" + type).second) {
    NSC_LOG_ERROR("Unknown metric type '" + type + "' for '" + key + "', expected gauge, counter or unknown. Reporting it as a gauge.");
  }
  metric->mutable_gauge_value()->set_value(number);
  return true;
}
}  // namespace

void script_wrapper::function_wrapper::fetch_metrics(std::string &request) const {
  PB::Metrics::MetricsMessage::Response payload;
  PB::Metrics::MetricsBundle *bundle = payload.add_bundles();
  bundle->set_key("");

  try {
    // The list itself is registered from Python, so walk it under the GIL.
    thread_locker locker;
    for (functions::function_list_type::value_type &v : functions::get()->fetch_metrics) {
      try {
        py::object ret = py::call<py::object>(py::object(v).ptr());
#if BOOST_VERSION > 104200
        if (ret.is_none()) continue;
#endif
        py::extract<py::dict> extracter(ret);
        if (extracter.check()) {
          py::dict dic = extracter;

          py::list keys = dic.keys();

          for (int i = 0; i < len(keys); ++i) {
            py::object curArg = dic[keys[i]];
            if (!curArg) continue;
            const std::string key = py::extract<std::string>(keys[i]);

            // A scalar is a gauge with no description, as it always was. A
            // dict is the same value with the metadata a bare number cannot
            // carry: {"value": 42, "help": "...", "unit": "bytes",
            // "type": "counter", "labels": {"queue": "inbound"}}.
            py::object scalar = curArg;
            std::string help;
            std::string unit;
            std::string type;
            PB::Metrics::Metric metric;
            const py::extract<py::dict> dictExtr(curArg);
            if (dictExtr.check()) {
              const py::dict described = dictExtr;
              if (!described.has_key("value")) continue;
              scalar = described["value"];
              help = metric_meta(described, "help");
              unit = metric_meta(described, "unit");
              type = metric_meta(described, "type");
              set_metric_labels(&metric, described, key);
            }

            metric.set_key(key);
            if (!help.empty()) metric.set_desc(help);
            if (!unit.empty()) metric.set_unit(unit);
            // Only append once there is something to append: a metric with a
            // key and no value is a line every consumer skips anyway.
            if (set_metric_value(&metric, scalar, type, key)) bundle->add_value()->CopyFrom(metric);
          }
        }
      } catch (const py::error_already_set &) {
        log_exception(__FILE__, __LINE__);
      }
    }
    payload.mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
    request = payload.SerializeAsString();
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Submission failed", e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Submission failed");
  }
}

bool script_wrapper::function_wrapper::has_submit_metrics() { return true; }
bool script_wrapper::function_wrapper::has_metrics_fetcher() { return true; }

bool script_wrapper::function_wrapper::has_cmdline(const std::string command) {
  // Same maps as the dispatch paths: read them under the GIL.
  thread_locker locker;
  return functions::get()->normal_cmdline.find(command) != functions::get()->normal_cmdline.end();
}
bool script_wrapper::function_wrapper::has_simple_cmdline(const std::string command) {
  // Same maps as the dispatch paths: read them under the GIL.
  thread_locker locker;
  return functions::get()->simple_cmdline.find(command) != functions::get()->simple_cmdline.end();
}

std::string script_wrapper::function_wrapper::get_commands() {
  // Same maps as the dispatch paths: read them under the GIL.
  thread_locker locker;
  std::string str;
  for (const functions::function_map_type::value_type &i : functions::get()->normal_functions) {
    str::format::append_list(str, i.first, ", ");
  }
  for (const functions::function_map_type::value_type &i : functions::get()->simple_functions) {
    str::format::append_list(str, i.first, ", ");
  }
  return str;
}

//////////////////////////////////////////////////////////////////////////
// Callouts from python into NSClient++
//
std::shared_ptr<script_wrapper::command_wrapper> script_wrapper::command_wrapper::create(unsigned int plugin_id) {
  return std::make_shared<command_wrapper>(get_core(), plugin_id);
}

py::tuple script_wrapper::command_wrapper::simple_submit(std::string channel, std::string command, status code, std::string message, std::string perf) {
  NSCAPI::nagiosReturn c = py_to_nagios_return(code);
  std::string resp;
  nscapi::core_helper ch(core, plugin_id);
  bool ret = false;
  {
    thread_unlocker unlocker;
    ret = ch.submit_simple_message(channel, "", "", command, c, message, perf, resp);
  }
  return py::make_tuple(ret, resp);
}
py::tuple script_wrapper::command_wrapper::submit(std::string channel, py::object request) {
  std::string req = pybuf(request, "parse query");
  std::string response;
  int ret = 0;
  try {
    thread_unlocker unlocker;
    ret = core->submit_message(channel, req, response);
  } catch (const std::exception &e) {
    return py::make_tuple(false, std::string(e.what()));
  } catch (...) {
    return py::make_tuple(false, std::string("Failed to submit message"));
  }
  std::string err;
  nscapi::protobuf::functions::parse_simple_submit_response(response, err);
  return py::make_tuple(ret == NSCAPI::api_return_codes::isSuccess, err);
}

bool script_wrapper::command_wrapper::reload(std::string module) {
  int ret = 0;
  {
    thread_unlocker unlocker;
    ret = core->reload(module);
  }
  return ret == NSCAPI::api_return_codes::isSuccess;
}

bool script_wrapper::command_wrapper::load_module(std::string name, std::string alias) {
  int ret = 0;
  {
    thread_unlocker unlocker;
    nscapi::core_helper ch(core, plugin_id);
    ret = ch.load_module(name, alias);
  }
  return ret == NSCAPI::api_return_codes::isSuccess;
}

namespace {
boost::mutex self_names_mutex;
std::map<unsigned int, std::set<std::string>> self_names;

std::string module_key(std::string name) {
  boost::algorithm::to_lower(name);
  for (const char *ext : {".dll", ".so", ".dylib"}) {
    if (boost::algorithm::ends_with(name, ext)) name.erase(name.size() - std::strlen(ext));
  }
  return name;
}
}  // namespace

void script_wrapper::command_wrapper::register_self(unsigned int plugin_id, const std::string &module, const std::string &alias) {
  boost::lock_guard<boost::mutex> lock(self_names_mutex);
  std::set<std::string> &names = self_names[plugin_id];
  names.insert(module_key(module));
  if (!alias.empty()) names.insert(module_key(alias));
}

bool script_wrapper::command_wrapper::unload_module(std::string name) {
  {
    // Unloading the module a script runs in tears the interpreter down under
    // the live Python frame that asked for it.
    boost::lock_guard<boost::mutex> lock(self_names_mutex);
    const auto it = self_names.find(plugin_id);
    if (it != self_names.end() && it->second.count(module_key(name)) > 0) {
      NSC_LOG_ERROR("Refusing to unload " + name + " from a script running inside it");
      return false;
    }
  }
  int ret = 0;
  {
    thread_unlocker unlocker;
    nscapi::core_helper ch(core, plugin_id);
    ret = ch.unload_module(name);
  }
  return ret == NSCAPI::api_return_codes::isSuccess;
}

std::string script_wrapper::command_wrapper::expand_path(std::string aPath) {
  thread_unlocker unlocker;
  return core->expand_path(aPath);
}

py::tuple script_wrapper::command_wrapper::simple_query(std::string command, py::list args) {
  std::string msg, perf;
  const std::list<std::string> arguments = convert(args);
  nscapi::core_helper ch(core, plugin_id);
  int ret = 0;
  {
    thread_unlocker unlocker;
    ret = ch.simple_query(command, arguments, msg, perf, static_cast<std::size_t>(-1));
  }
  return py::make_tuple(nagios_return_to_py(ret), msg, perf);
}
py::tuple script_wrapper::command_wrapper::query(std::string command, py::object request) {
  // Read the request and build the early-return tuple while the GIL is still
  // held: both touch Python objects, which must never happen inside the
  // thread_unlocker scope (submit() has the same shape).
  std::string req = pybuf(request, "parse query");
  if (req.empty()) {
    return py::make_tuple(false, "Failed to parse request");
  }
  req = restamp_caller_plugin_id(req, plugin_id);
  std::string response;
  int ret = 0;
  {
    thread_unlocker unlocker;
    ret = core->query(req, response);
  }
  return py::make_tuple(ret, pybuf(response));
}

py::tuple script_wrapper::command_wrapper::simple_exec(std::string target, std::string command, py::list args) {
  // Always (code, [lines]), the shape the docs give, failures included: a
  // failed call used to come back as (0, []) - OK with nothing to say - when no
  // module took the target, and as (False, text) when the call threw.
  const auto failed = [](const std::string &why) {
    py::list lines;
    lines.append(why);
    return py::make_tuple(static_cast<int>(NSCAPI::query_return_codes::returnUNKNOWN), lines);
  };
  try {
    std::list<std::string> result;
    const std::list<std::string> arguments = convert(args);
    std::string request, response;
    nscapi::protobuf::functions::create_simple_exec_request(target, command, arguments, request);
    nscapi::protobuf::functions::stamp_exec_caller(request, plugin_id, "");
    bool ok = false;
    {
      thread_unlocker unlocker;
      ok = core->exec_command(target, request, response);
    }
    if (!ok) return failed("Failed to execute " + command + " on " + target);
    const int ret = nscapi::protobuf::functions::parse_simple_exec_response(response, result);
    return py::make_tuple(ret, convert(result));
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to execute " + command, e);
    return failed("Failed to execute " + command + ": " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to execute " + command);
    return failed("Failed to execute " + command);
  }
}
py::tuple script_wrapper::command_wrapper::exec(std::string target, std::string request) {
  try {
    // The script composed these bytes, header included: restamp it, as
    // query() does, so the subject is this module whatever the script wrote.
    nscapi::protobuf::functions::stamp_exec_caller(request, plugin_id, "");
    std::string response;
    int ret = 0;
    {
      thread_unlocker unlocker;
      ret = core->exec_command(target, request, response);
    }
    return py::make_tuple(ret, response);
  } catch (const std::exception &e) {
    return py::make_tuple(false, utf8::utf8_from_native(e.what()));
  } catch (...) {
    return py::make_tuple(false, "Failed to execute");
  }
}

std::shared_ptr<script_wrapper::settings_wrapper> script_wrapper::settings_wrapper::create(unsigned int plugin_id) {
  return std::make_shared<settings_wrapper>(get_core(), plugin_id);
}

std::string script_wrapper::settings_wrapper::get_string(std::string path, std::string key, std::string def) { return settings.get_string(path, key, def); }
void script_wrapper::settings_wrapper::set_string(std::string path, std::string key, std::string value) { settings.set_string(path, key, value); }
void script_wrapper::settings_wrapper::remove_key(std::string path, std::string key) { settings.remove_key(path, key); }
bool script_wrapper::settings_wrapper::get_bool(std::string path, std::string key, bool def) { return settings.get_bool(path, key, def); }
void script_wrapper::settings_wrapper::set_bool(std::string path, std::string key, bool value) { settings.set_bool(path, key, value); }
int script_wrapper::settings_wrapper::get_int(std::string path, std::string key, int def) { return settings.get_int(path, key, def); }
void script_wrapper::settings_wrapper::set_int(std::string path, std::string key, int value) { settings.set_int(path, key, value); }
boost::python::list script_wrapper::settings_wrapper::get_section(std::string path) { return convert(settings.get_keys(path)); }
void script_wrapper::settings_wrapper::save() { settings.save(); }

void script_wrapper::settings_wrapper::settings_register_key(std::string path, std::string key, std::string stype, std::string title, std::string description,
                                                             std::string defaultValue) {
  settings.register_key(path, key, "string", title, description, defaultValue, false, false, false);
}
void script_wrapper::settings_wrapper::settings_register_path(std::string path, std::string title, std::string description) {
  settings.register_path(path, title, description, false, false);
}
py::tuple script_wrapper::settings_wrapper::query(py::object request) {
  try {
    std::string response;
    std::string req = pybuf(request, "settings query");
    if (req.empty()) {
      return py::make_tuple(false, "Failed to parse request");
    }
    NSCAPI::errorReturn ret = core->settings_query(req, response);
    return py::make_tuple(ret, pybuf(response));
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Query failed", e);
    return py::make_tuple(false, utf8::utf8_from_native(e.what()));
  } catch (...) {
    NSC_LOG_ERROR_EX("Query failed");
    return py::make_tuple(false, std::string());
  }
}

namespace {
// The scripts this process has loaded, by the globals dict each runs in: the
// module instance it belongs to and the name its entries are stored under.
// Keyed by the dict's address, which a script cannot choose; the loader takes
// an entry out before it lets the dict go, so an address is never looked up
// after it could have been reused.
struct storage_owner {
  unsigned int plugin_id;
  std::string script_name;
};
boost::mutex storage_owners_mutex;
std::map<PyObject *, storage_owner> storage_owners;
}  // namespace

void script_wrapper::storage_wrapper::register_script(PyObject *globals, unsigned int plugin_id, const std::string &script_name) {
  boost::lock_guard<boost::mutex> lock(storage_owners_mutex);
  storage_owners[globals] = storage_owner{plugin_id, script_name};
}

void script_wrapper::storage_wrapper::unregister_script(PyObject *globals) {
  boost::lock_guard<boost::mutex> lock(storage_owners_mutex);
  storage_owners.erase(globals);
}

std::shared_ptr<script_wrapper::storage_wrapper> script_wrapper::storage_wrapper::create() {
  // The globals of the Python frame that called Storage.get(): borrowed, and
  // NULL when no Python code is running.
  PyObject *globals = PyEval_GetGlobals();
  boost::lock_guard<boost::mutex> lock(storage_owners_mutex);
  const std::map<PyObject *, storage_owner>::const_iterator it = globals == nullptr ? storage_owners.end() : storage_owners.find(globals);
  if (it == storage_owners.end()) {
    throw std::runtime_error("Storage.get() has to be called by the script itself, not by a module it imports: get the store in the script and pass it on");
  }
  return std::make_shared<storage_wrapper>(get_core(), it->second.plugin_id, it->second.script_name);
}

// The script's entries in `context`. Throws when the store could not be read
// (Boost.Python raises it as a RuntimeError) rather than hand back nothing: a
// script would take that for "never stored", and the usual read-add-write
// would put its starting value over the real one. Releases the GIL for the
// call into the core.
nscapi::core_helper::storage_map script_wrapper::storage_wrapper::read(const std::string &context, const std::string &key) {
  nscapi::core_helper::storage_map entries;
  bool ok;
  {
    thread_unlocker unlocker;
    // own_only: a script names the context, so it must not be able to name
    // one an older agent left entries in and take them over.
    ok = nscapi::core_helper(core, plugin_id).read_storage(scripts::storage_context(script_name, context), entries, true, key);
  }
  if (!ok) throw std::runtime_error("Storage could not be read (see the agent's log); nothing was returned");
  return entries;
}

std::string script_wrapper::storage_wrapper::get_string(std::string context, std::string key, std::string def) {
  const nscapi::core_helper::storage_map entries = read(context, key);
  const nscapi::core_helper::storage_map::const_iterator it = entries.find(key);
  return it == entries.end() ? def : it->second;
}

bool script_wrapper::storage_wrapper::set_string(std::string context, std::string key, std::string value, bool flush, bool transient, long long ttl) {
  // The store is protobuf strings. One that is not UTF-8 (a bytes object
  // converts as it is) serializes but does not parse on the core's side,
  // which put_storage would report as a plain failure: refuse it here, where
  // the script can be told why. Boost.Python raises this as a ValueError.
  if (!utf8::is_valid(script_name) || !utf8::is_valid(context) || !utf8::is_valid(key) || !utf8::is_valid(value)) {
    throw std::invalid_argument("Storage holds UTF-8 text: encode binary data (e.g. as hex) before storing it");
  }
  // Also a ValueError.
  if (ttl < 0) throw std::invalid_argument("ttl is a number of seconds, 0 or more (0: the default, 30 days)");
  // A ttl on its own asks for an entry that expires as well.
  const nscapi::core_helper::storage_lifetime lifetime = transient || ttl > 0 ? nscapi::core_helper::storage_lifetime::transient(ttl)
                                                                             : nscapi::core_helper::storage_lifetime::persistent();
  thread_unlocker unlocker;
  return nscapi::core_helper(core, plugin_id).put_storage(scripts::storage_context(script_name, context), key, value, false, false, flush, lifetime);
}

py::dict script_wrapper::storage_wrapper::get_all(std::string context) {
  const nscapi::core_helper::storage_map entries = read(context);
  py::dict ret;
  for (const nscapi::core_helper::storage_map::value_type &e : entries) {
    ret[e.first] = e.second;
  }
  return ret;
}
