// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "python_script.hpp"

#include <boost/filesystem/path.hpp>
#include <memory>
#include <str/utf8.hpp>

#include "script_wrapper.hpp"

#ifdef __linux__
#include <dlfcn.h>
#endif

namespace py = boost::python;

BOOST_PYTHON_MODULE(NSCP) {
  py::class_<script_wrapper::settings_wrapper, std::shared_ptr<script_wrapper::settings_wrapper>>("Settings", py::no_init)
      .def("get", &script_wrapper::settings_wrapper::create)
      .staticmethod("get")
      .def("create", &script_wrapper::settings_wrapper::create)
      .staticmethod("create")
      .def("get_section", &script_wrapper::settings_wrapper::get_section)
      .def("get_string", &script_wrapper::settings_wrapper::get_string)
      .def("set_string", &script_wrapper::settings_wrapper::set_string)
      .def("remove_key", &script_wrapper::settings_wrapper::remove_key)
      .def("get_bool", &script_wrapper::settings_wrapper::get_bool)
      .def("set_bool", &script_wrapper::settings_wrapper::set_bool)
      .def("get_int", &script_wrapper::settings_wrapper::get_int)
      .def("set_int", &script_wrapper::settings_wrapper::set_int)
      .def("save", &script_wrapper::settings_wrapper::save)
      .def("register_path", &script_wrapper::settings_wrapper::settings_register_path)
      .def("register_key", &script_wrapper::settings_wrapper::settings_register_key)
      .def("query", &script_wrapper::settings_wrapper::query);
  py::class_<script_wrapper::function_wrapper, std::shared_ptr<script_wrapper::function_wrapper>>("Registry", py::no_init)
      .def("get", &script_wrapper::function_wrapper::create)
      .staticmethod("get")
      .def("create", &script_wrapper::function_wrapper::create)
      .staticmethod("create")
      .def("function", &script_wrapper::function_wrapper::register_function)
      .def("simple_function", &script_wrapper::function_wrapper::register_simple_function)
      .def("cmdline", &script_wrapper::function_wrapper::register_cmdline)
      .def("simple_cmdline", &script_wrapper::function_wrapper::register_simple_cmdline)
      .def("subscription", &script_wrapper::function_wrapper::subscribe_function)
      .def("simple_subscription", &script_wrapper::function_wrapper::subscribe_simple_function)
      .def("submit_metrics", &script_wrapper::function_wrapper::register_submit_metrics)
      .def("fetch_metrics", &script_wrapper::function_wrapper::register_fetch_metrics)
      .def("event_pb", &script_wrapper::function_wrapper::register_event_pb)
      .def("event", &script_wrapper::function_wrapper::register_event)
      .def("query", &script_wrapper::function_wrapper::query);
  py::class_<script_wrapper::command_wrapper, std::shared_ptr<script_wrapper::command_wrapper>>("Core", py::no_init)
      .def("get", &script_wrapper::command_wrapper::create)
      .staticmethod("get")
      .def("create", &script_wrapper::command_wrapper::create)
      .staticmethod("create")
      .def("simple_query", &script_wrapper::command_wrapper::simple_query)
      .def("query", &script_wrapper::command_wrapper::query)
      .def("simple_exec", &script_wrapper::command_wrapper::simple_exec)
      .def("exec", &script_wrapper::command_wrapper::exec)
      .def("simple_submit", &script_wrapper::command_wrapper::simple_submit)
      .def("submit", &script_wrapper::command_wrapper::submit)
      .def("reload", &script_wrapper::command_wrapper::reload)
      .def("load_module", &script_wrapper::command_wrapper::load_module)
      .def("unload_module", &script_wrapper::command_wrapper::unload_module)
      .def("expand_path", &script_wrapper::command_wrapper::expand_path);
  py::class_<script_wrapper::storage_wrapper, std::shared_ptr<script_wrapper::storage_wrapper>>("Storage", py::no_init)
      .def("get", &script_wrapper::storage_wrapper::create)
      .staticmethod("get")
      .def("get_string", &script_wrapper::storage_wrapper::get_string, (py::arg("context"), py::arg("key"), py::arg("default") = std::string()))
      .def("set_string", &script_wrapper::storage_wrapper::set_string,
           (py::arg("context"), py::arg("key"), py::arg("value"), py::arg("flush") = false, py::arg("transient") = false, py::arg("ttl") = 0LL))
      .def("get_all", &script_wrapper::storage_wrapper::get_all);

  py::enum_<script_wrapper::status>("status")
      .value("CRITICAL", script_wrapper::CRIT)
      .value("WARNING", script_wrapper::WARN)
      .value("UNKNOWN", script_wrapper::UNKNOWN)
      .value("OK", script_wrapper::OK);
  py::def("log", script_wrapper::log_msg);
  py::def("log_err", script_wrapper::log_error);
  py::def("log_deb", script_wrapper::log_debug);
  py::def("log_error", script_wrapper::log_error);
  py::def("log_debug", script_wrapper::log_debug);
  py::def("sleep", script_wrapper::sleep);
}

static bool has_init = false;

void python_script::init(const std::string &python_cache_path, const std::string &lib_python_path) {
  NSC_DEBUG_MSG("boot python");

  if (!has_init) {
    has_init = true;
    PyImport_AppendInittab("NSCP", &PyInit_NSCP);
    // Py_SetProgramName("NSCP");

    if (!python_cache_path.empty()) {
      PyConfig config;
      PyConfig_InitPythonConfig(&config);
      PyStatus status = PyConfig_SetBytesString(&config, &config.pycache_prefix, python_cache_path.c_str());
      if (PyStatus_Exception(status)) {
        NSC_LOG_ERROR("Failed to setup python cache path: " + python_cache_path);
        PyConfig_Clear(&config);
        return;
      }
      status = Py_InitializeFromConfig(&config);
      if (PyStatus_Exception(status)) {
        NSC_LOG_ERROR("Failed to initialize Python");
        PyConfig_Clear(&config);
        return;
      }

      PyConfig_Clear(&config);
    }

#ifdef __linux__
    if (!lib_python_path.empty()) {
      void *lib = dlopen(lib_python_path.c_str(), RTLD_NOW | RTLD_GLOBAL);
      if (!lib) {
        NSC_LOG_ERROR("Failed to promote Python library to global: " + std::string(dlerror()));
      }
    }
#endif

    Py_Initialize();
#if PY_VERSION_HEX < 0x03090000
    PyEval_InitThreads();
#endif
    PyEval_SaveThread();
  }

  try {
    {
      script_wrapper::thread_locker locker;
      try {
        NSC_DEBUG_MSG("Prepare python");

        PyRun_SimpleString("from io import StringIO");
        PyRun_SimpleString("import sys");
        PyRun_SimpleString("sys.stderr = StringIO()");

      } catch (py::error_already_set &) {
        script_wrapper::log_exception(__FILE__, __LINE__);
      }
    }
  } catch (std::exception &e) {
    NSC_LOG_ERROR_EXR("load python scripts", e);
  } catch (...) {
    NSC_LOG_ERROR_EX("load python scripts");
  }
}

void python_script::destroy() {
  NSC_DEBUG_MSG("unloading python");
  // Release the registered Python callable handles while the interpreter
  // is still alive. The handles are stored in a static shared_ptr whose
  // destructor would otherwise run during process atexit, after libpython
  // has already torn down its runtime, causing a SIGSEGV in
  // _PyInterpreterState_GET() during Py_DECREF.
  if (script_wrapper::functions::instance) {
    script_wrapper::thread_locker locker;
    script_wrapper::functions::destroy();
  }
  /*
  if (Py_FinalizeEx() < 0) {
      NSC_LOG_ERROR("Failed to unload python");
      return;
  }
   */
  // PyMem_RawFree("NSCP");
}

python_script::python_script(unsigned int plugin_id, const std::string base_path, const std::string plugin_alias, const std::string script_alias,
                             const std::string script)
    : base_path(base_path), plugin_id(plugin_id), storage_name(script_alias.empty() ? boost::filesystem::path(script).stem().string() : script_alias) {
  {
    script_wrapper::thread_locker locker;
    {
      localDict.reset(new boost::python::dict());
    }
  }

  NSC_DEBUG_MSG_STD("Loading python script: " + script);
  _exec(script);
  NSC_DEBUG_MSG_STD("Initializing script: " + script);
  callFunction("init", plugin_id, plugin_alias, script_alias);
}
python_script::~python_script() {
  callFunction("shutdown");
  {
    script_wrapper::thread_locker locker;
    {
      if (localDict) script_wrapper::storage_wrapper::unregister_script(localDict->ptr());
      localDict.reset();
    }
  }
}
bool python_script::callFunction(const std::string &functionName) {
  try {
    script_wrapper::thread_locker locker;
    try {
      if (!localDict->has_key(functionName)) return true;
      py::object scriptFunction = py::extract<py::object>(localDict->get(functionName));
      if (scriptFunction) scriptFunction();
      return true;
    } catch (py::error_already_set &) {
      script_wrapper::log_exception(__FILE__, __LINE__);
      return false;
    }
  } catch (...) {
    NSC_LOG_ERROR("Unknown exception");
    return false;
  }
}
bool python_script::callFunction(const std::string &functionName, const std::list<std::string> &args) {
  try {
    script_wrapper::thread_locker locker;
    try {
      if (!localDict->has_key(functionName)) return true;
      py::object scriptFunction = py::extract<py::object>(localDict->get(functionName));
      if (scriptFunction) scriptFunction(script_wrapper::convert(args));
      return true;
    } catch (py::error_already_set &) {
      script_wrapper::log_exception(__FILE__, __LINE__);
      return false;
    }
  } catch (...) {
    NSC_LOG_ERROR("Unknown exception");
    return false;
  }
}
bool python_script::callFunction(const std::string &functionName, unsigned int i1, const std::string &s1, const std::string &s2) {
  try {
    script_wrapper::thread_locker locker;
    try {
      if (!localDict->has_key(functionName)) return true;
      py::object scriptFunction = py::extract<py::object>(localDict->get(functionName));
      if (scriptFunction) scriptFunction(i1, s1, s2);
      return true;
    } catch (py::error_already_set &) {
      script_wrapper::log_exception(__FILE__, __LINE__, functionName);
      return false;
    }
  } catch (...) {
    NSC_LOG_ERROR("Unknown exception");
    return false;
  }
}

py::object pystr2(std::string str) { return py::object(py::handle<>(PyUnicode_FromString(str.c_str()))); }

void python_script::_exec(const std::string &scriptfile) {
  try {
    script_wrapper::thread_locker locker;
    try {
      py::object main_module = py::import("__main__");
      py::dict globalDict = py::extract<py::dict>(main_module.attr("__dict__"));
      if (localDict) script_wrapper::storage_wrapper::unregister_script(localDict->ptr());
      localDict.reset(new py::dict(globalDict.copy()));
      // Before the script runs: its top-level code may ask for its store.
      script_wrapper::storage_wrapper::register_script(localDict->ptr(), plugin_id, storage_name);
      localDict->setdefault("__file__", scriptfile);
      // localDict.attr("plugin_id") = plugin_id;
      // localDict.attr("plugin_alias") = alias;

      PyRun_SimpleString("from io import StringIO");
      PyRun_SimpleString("import sys");
      PyRun_SimpleString("sys.stderr = StringIO()");

      boost::filesystem::path path = base_path;
      path /= "python";
      path /= "lib";
      NSC_DEBUG_MSG("Lib path: " + path.string());
      try {
#ifdef WIN32
        const std::string lib_path = path.generic_string();
#else
        const std::string lib_path = path.string();
#endif
        // Append to sys.path through the Python object API rather than building a
        // code string: a base path containing a single quote would otherwise
        // terminate the PyRun_SimpleString literal and execute arbitrary Python.
        py::import("sys").attr("path").attr("append")(lib_path);
      } catch (py::error_already_set &) {
        NSC_LOG_ERROR("Failed to setup env for script: " + scriptfile);
        script_wrapper::log_exception(__FILE__, __LINE__, scriptfile);
        return;
      }

      py::object main = py::import("__main__");

      py::object global(main.attr("__dict__"));

      py::object sFile = pystr2(scriptfile);
      FILE *fp = _Py_fopen_obj(sFile.ptr(), "r");
      if (fp == NULL) {
        // The file was there when find_file looked, but opening it failed:
        // permissions, an exclusive lock, or it went away in between. Running
        // with a NULL stream reads it inside the tokenizer, which is a crash
        // with no Python exception to catch.
        NSC_LOG_ERROR("Failed to open script: " + scriptfile);
        script_wrapper::log_exception(__FILE__, __LINE__, scriptfile);
        return;
      }
      // PyRun_File does not close the stream it is handed, so every load and
      // every reload leaked a descriptor; PyRun_FileEx closes it on all paths.
      // A NULL result means the script raised: surface it as a load failure
      // rather than leaving the exception set for an unrelated call to find.
      py::handle<> result(py::allow_null(PyRun_FileEx(fp, scriptfile.c_str(), Py_file_input, localDict->ptr(), localDict->ptr(), 1)));
      if (!result) throw py::error_already_set();
    } catch (py::error_already_set &) {
      NSC_LOG_ERROR("Failed to load script: " + scriptfile);
      script_wrapper::log_exception(__FILE__, __LINE__, scriptfile);
    } catch (const std::exception &e) {
      NSC_LOG_ERROR("Failed to load script: " + scriptfile);
      NSC_LOG_ERROR_EXR("python script", e);
    } catch (...) {
      NSC_LOG_ERROR("Failed to load script: " + scriptfile);
      NSC_LOG_ERROR_EX("python script");
    }
  } catch (...) {
    NSC_LOG_ERROR_EX("python");
  }
}
