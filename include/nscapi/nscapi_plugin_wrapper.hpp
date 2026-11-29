// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <mutex>
#include <NSCAPI.h>

#include <cstring>
#include <list>
#include <map>
#include <memory>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_wrapper.hpp>
#include <nscapi/nscapi_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <str/utf8.hpp>
#include <string>

namespace nscapi {

struct module_version {
  int major;
  int minor;
  int revision;
};
template <class impl_type>
struct plugin_instance_data {
  // The deleted copy constructor below suppresses the implicit default one,
  // and in C++20 the class is not an aggregate either.
  plugin_instance_data() = default;
  plugin_instance_data(const plugin_instance_data &) = delete;
  plugin_instance_data &operator=(const plugin_instance_data &) = delete;

  typedef std::map<unsigned int, std::shared_ptr<impl_type> > plugin_list_type;
  plugin_list_type plugins;
  // Entry points run on the core's worker threads while load/unload run on
  // another, so every access to the map is locked. A plain mutex, not a
  // shared_mutex: this header is compiled by the MSVC toolsets NSCP targets
  // for Windows, which build as C++14, so std::shared_mutex is not declared
  // there. Every critical section here is a lookup in a map with one entry
  // per loaded module, so a reader/writer lock would buy nothing.
  mutable std::mutex mutex;
  // The instance for id, or null when none exists. Only NSLoadModuleEx may
  // create one (see create()): an unloaded module used to be resurrected as a
  // fresh instance that never saw loadModuleEx by the next log line.
  std::shared_ptr<impl_type> get(unsigned int id) const {
    std::lock_guard<std::mutex> lock(mutex);
    const auto it = plugins.find(id);
    if (it != plugins.end()) {
      return it->second;
    }
    return std::shared_ptr<impl_type>();
  }
  std::shared_ptr<impl_type> create(unsigned int id) {
    std::lock_guard<std::mutex> lock(mutex);
    const auto it = plugins.find(id);
    if (it != plugins.end()) {
      return it->second;
    }
    std::shared_ptr<impl_type> impl = std::make_shared<impl_type>();
    plugins[id] = impl;
    return impl;
  }
  void erase(unsigned int id) {
    std::lock_guard<std::mutex> lock(mutex);
    plugins.erase(id);
  }
  void add_alias(const unsigned int existing_id, const unsigned int new_id) {
    std::shared_ptr<impl_type> old = get(existing_id);
    if (!old) return;
    std::lock_guard<std::mutex> lock(mutex);
    plugins[new_id] = old;
  }
};

struct helpers {
  static void wrap_string(const std::string &string, char **buffer, unsigned int *buffer_len) {
    // TODO: Make this global to allow remote deletion!!!
    const size_t buf_len = string.size();
    *buffer = new char[buf_len + 10];
    std::memcpy(*buffer, string.c_str(), buf_len + 1);
    (*buffer)[buf_len] = 0;
    (*buffer)[buf_len + 1] = 0;
    *buffer_len = static_cast<unsigned int>(buf_len);
  }
  int static wrap_string(char *buffer, std::size_t bufLen, std::string str, int defaultReturnCode) {
    // @todo deprecate this
    if (str.length() >= bufLen) {
      std::string sstr = str.substr(0, bufLen - 2);
      return NSCAPI::isInvalidBufferLen;
    }
    strncpy(buffer, str.c_str(), bufLen);
    return defaultReturnCode;
  }
};
template <class impl_class>
struct basic_wrapper_static {
  static int NSModuleHelperInit(core_api::lpNSAPILoader f) {
    try {
      return plugin_singleton->get_core()->load_endpoints(f) ? NSCAPI::api_return_codes::isSuccess : NSCAPI::api_return_codes::hasFailed;
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: wrapModuleHelperInit");
      return NSCAPI::api_return_codes::hasFailed;
    }
  }
  static void set_alias(const char *default_alias, const char *alias) { nscapi::plugin_singleton->get_core()->set_alias(default_alias, alias); }
  static int NSLoadModule() { return NSCAPI::api_return_codes::hasFailed; }
  static int NSGetModuleName(char *buf, int buflen) {
    try {
      return helpers::wrap_string(buf, buflen, impl_class::getModuleName(), NSCAPI::api_return_codes::isSuccess);
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSGetModuleName");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
  static int NSGetModuleDescription(char *buf, int buflen) {
    try {
      return helpers::wrap_string(buf, buflen, impl_class::getModuleDescription(), NSCAPI::api_return_codes::isSuccess);
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSGetModuleDescription");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
  // Module flags (NSCAPI::module_flags) the core reads when it inventories a
  // module: today only "experimental". The generated module class derives the
  // value from module.json, so a module that declares nothing reports none.
  static int NSGetModuleFlags(int *flags) {
    try {
      *flags = impl_class::getModuleFlags();
      return NSCAPI::api_return_codes::isSuccess;
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSGetModuleFlags");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
  // What kind of module this is (module.json "category"), for grouping it in
  // listings. Optional for the core: a module without it has no category.
  static int NSGetModuleCategory(char *buf, int buflen) {
    try {
      return helpers::wrap_string(buf, buflen, impl_class::getModuleCategory(), NSCAPI::api_return_codes::isSuccess);
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSGetModuleCategory");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
  static int NSGetModuleVersion(int *major, int *minor, int *revision) {
    try {
      nscapi::module_version version = impl_class::getModuleVersion();
      *major = version.major;
      *minor = version.minor;
      *revision = version.revision;
      return NSCAPI::api_return_codes::isSuccess;
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSGetModuleVersion");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
  static void NSDeleteBuffer(char **buffer) {
    try {
      delete[] *buffer;
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSDeleteBuffer");
    }
  }
};

template <class impl_class>
struct basic_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit basic_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}
  basic_wrapper(const basic_wrapper &) = delete;
  basic_wrapper &operator=(const basic_wrapper &) = delete;
  int NSLoadModuleEx(const unsigned int id, char *alias, const int mode) {
    try {
      return NSLoadModuleExNoExcept(id, alias, mode);
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("NSLoadModuleEx", e);
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSLoadModuleEx");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
  int NSLoadModuleExNoExcept(unsigned int id, char *alias, int mode) {
    if (!instance) {
      return NSCAPI::api_return_codes::hasFailed;
    }
    instance->set_id(id);
    return instance->loadModuleEx(alias, mode) ? NSCAPI::api_return_codes::isSuccess : NSCAPI::api_return_codes::hasFailed;
  }
  int NSUnloadModule() {
    try {
      if (instance && instance->unloadModule()) {
        return NSCAPI::api_return_codes::isSuccess;
      }
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSUnloadModule");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
};

template <class impl_class>
struct on_start_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit on_start_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}
  NSCAPI::boolReturn NSStartModule() {
    try {
      if (!instance) return NSCAPI::bool_return::isfalse;
      return instance->startModule();
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSStartModule");
      return NSCAPI::bool_return::isfalse;
    }
  }
};

template <class impl_class>
struct prepare_shutdown_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit prepare_shutdown_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}
  int NSPrepareShutdown() {
    try {
      if (instance) {
        instance->prepareShutdown();
      }
      return NSCAPI::api_return_codes::isSuccess;
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSPrepareShutdown");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
};
template <class impl_class>
struct message_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit message_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}
  void NSHandleMessage(const char *request_buffer, unsigned int request_buffer_len) {
    try {
      if (!instance) return;
      instance->handleMessageRAW(std::string(request_buffer, request_buffer_len));
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSHandleMessage");
    }
  }
  NSCAPI::boolReturn NSHasMessageHandler() {
    try {
      if (instance && instance->hasMessageHandler()) return NSCAPI::bool_return::istrue;
    } catch (...) {
      NSC_LOG_CRITICAL("Unknown exception in: NSHasMessageHandler");
    }
    return NSCAPI::bool_return::isfalse;
  }
};
template <class impl_class>
struct command_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit command_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}

  NSCAPI::nagiosReturn NSHandleCommand(const char *request_buffer, const unsigned int request_buffer_len, char **reply_buffer, unsigned int *reply_buffer_len) {
    try {
      if (!instance) return NSCAPI::cmd_return_codes::hasFailed;
      std::string request(request_buffer, request_buffer_len), reply;
      const NSCAPI::nagiosReturn retCode = instance->handleRAWCommand(request, reply);
      helpers::wrap_string(reply, reply_buffer, reply_buffer_len);
      if (!plugin_helper::isMyNagiosReturn(retCode)) {
        NSC_LOG_ERROR("A module returned an invalid return code");
      }
      return retCode;
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("NSHandleCommand", e);
      return NSCAPI::cmd_return_codes::hasFailed;
    } catch (...) {
      NSC_LOG_ERROR_EX("NSHandleCommand");
      return NSCAPI::cmd_return_codes::hasFailed;
    }
  }
  NSCAPI::boolReturn NSHasCommandHandler() {
    try {
      if (instance && instance->hasCommandHandler()) return NSCAPI::bool_return::istrue;
    } catch (...) {
      NSC_LOG_ERROR_EX("NSHasCommandHandler");
    }
    return NSCAPI::bool_return::isfalse;
  }
};

template <class impl_class>
struct routing_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit routing_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}

  NSCAPI::nagiosReturn NSRouteMessage(const wchar_t *channel, const wchar_t *command, const char *request_buffer, const unsigned int request_buffer_len,
                                      char **reply_buffer, unsigned int *reply_buffer_len) {
    try {
      if (!instance) return NSCAPI::cmd_return_codes::returnIgnored;
      std::string request(request_buffer, request_buffer_len), reply;
      const NSCAPI::nagiosReturn retCode = instance->RAWRouteMessage(channel, command, request, reply);
      helpers::wrap_string(reply, reply_buffer, reply_buffer_len);
      return retCode;
    } catch (...) {
      NSC_LOG_ERROR_EX("NSRouteMessage");
    }
    return NSCAPI::cmd_return_codes::returnIgnored;
  }
  NSCAPI::boolReturn NSHasRoutingHandler() {
    try {
      if (instance && instance->hasRoutingHandler()) return NSCAPI::bool_return::istrue;
    } catch (...) {
      NSC_LOG_ERROR_EX("NSHasRoutingHandler");
    }
    return NSCAPI::bool_return::isfalse;
  }
};

template <class impl_class>
struct submission_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit submission_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}

  NSCAPI::nagiosReturn NSHandleNotification(const char *channel, const char *buffer, unsigned int buffer_len, char **response_buffer,
                                            unsigned int *response_buffer_len) {
    try {
      if (!instance) return NSCAPI::cmd_return_codes::hasFailed;
      std::string request(buffer, buffer_len), reply;
      NSCAPI::nagiosReturn retCode = instance->handleRAWNotification(channel, request, reply);
      helpers::wrap_string(reply, response_buffer, response_buffer_len);
      // return helpers::wrap_string(reply, response_buffer, response_buffer_len, retCode);
      return retCode;
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("NSHandleNotification", e);
    } catch (...) {
      NSC_LOG_ERROR_EX("NSHandleNotification");
    }
    return NSCAPI::cmd_return_codes::hasFailed;
  }
  NSCAPI::boolReturn NSHasNotificationHandler() {
    try {
      if (instance && instance->hasNotificationHandler()) return NSCAPI::bool_return::istrue;
    } catch (...) {
      NSC_LOG_ERROR_EX("NSHasNotificationHandler");
    }
    return NSCAPI::bool_return::isfalse;
  }
};

template <class impl_class>
struct cliexec_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit cliexec_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}

  int NSCommandLineExec(const int target_mode, char *request_buffer, unsigned int request_buffer_len, char **response_buffer,
                        unsigned int *response_buffer_len) {
    try {
      if (!instance) return NSCAPI::cmd_return_codes::hasFailed;
      std::string request(request_buffer, request_buffer_len), reply;
      const NSCAPI::nagiosReturn retCode = instance->commandRAWLineExec(target_mode, request, reply);
      helpers::wrap_string(reply, response_buffer, response_buffer_len);
      return retCode;
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("NSCommandLineExec", e);
    } catch (...) {
      NSC_LOG_ERROR_EX("NSCommandLineExec");
    }
    return NSCAPI::cmd_return_codes::hasFailed;
  }
};

template <class impl_class>
struct metrics_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit metrics_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}

  int NSFetchMetrics(char **response_buffer, unsigned int *response_buffer_len) {
    try {
      if (!instance) return NSCAPI::api_return_codes::hasFailed;
      std::string reply;
      NSCAPI::nagiosReturn retCode = instance->fetchMetrics(reply);
      helpers::wrap_string(reply, response_buffer, response_buffer_len);
      return retCode;
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("NSFetchMetrics", e);
    } catch (...) {
      NSC_LOG_ERROR_EX("NSFetchMetrics");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
  int NSSubmitMetrics(const char *buffer, const unsigned int buffer_len) {
    try {
      if (!instance) return NSCAPI::api_return_codes::hasFailed;
      std::string reply(buffer, buffer_len);
      return instance->submitMetrics(reply);
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("NSFetchMetrics", e);
    } catch (...) {
      NSC_LOG_ERROR_EX("NSFetchMetrics");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
};

template <class impl_class>
struct facts_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit facts_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}

  int NSFetchFacts(const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer, unsigned int *response_buffer_len) {
    try {
      if (!instance) return NSCAPI::api_return_codes::hasFailed;
      const std::string request = request_buffer == nullptr ? std::string() : std::string(request_buffer, request_buffer_len);
      std::string reply;
      const NSCAPI::nagiosReturn retCode = instance->fetchFacts(request, reply);
      helpers::wrap_string(reply, response_buffer, response_buffer_len);
      return retCode;
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("NSFetchFacts", e);
    } catch (...) {
      NSC_LOG_ERROR_EX("NSFetchFacts");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
};

template <class impl_class>
struct diagnostics_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit diagnostics_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}

  int NSFetchDiagnostics(char **response_buffer, unsigned int *response_buffer_len) {
    try {
      if (!instance) return NSCAPI::api_return_codes::hasFailed;
      std::string reply;
      const NSCAPI::nagiosReturn retCode = instance->fetchDiagnostics(reply);
      helpers::wrap_string(reply, response_buffer, response_buffer_len);
      return retCode;
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("NSFetchDiagnostics", e);
    } catch (...) {
      NSC_LOG_ERROR_EX("NSFetchDiagnostics");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
};

template <class impl_class>
struct discovery_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit discovery_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}

  int NSFetchDiscovery(const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer, unsigned int *response_buffer_len) {
    try {
      if (!instance) return NSCAPI::api_return_codes::hasFailed;
      const std::string request = request_buffer == nullptr ? std::string() : std::string(request_buffer, request_buffer_len);
      std::string reply;
      const NSCAPI::nagiosReturn retCode = instance->fetchDiscovery(request, reply);
      helpers::wrap_string(reply, response_buffer, response_buffer_len);
      return retCode;
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("NSFetchDiscovery", e);
    } catch (...) {
      NSC_LOG_ERROR_EX("NSFetchDiscovery");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
};

template <class impl_class>
struct event_wrapper {
  std::shared_ptr<impl_class> instance;
  explicit event_wrapper(std::shared_ptr<impl_class> instance) : instance(instance) {}

  int NSOnEvent(const char *buffer, const unsigned int buffer_len) {
    try {
      std::string message(buffer, buffer_len);
      return instance->onRAWEvent(message);
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("NSOnEvent", e);
    } catch (...) {
      NSC_LOG_ERROR_EX("NSOnEvent");
    }
    return NSCAPI::api_return_codes::hasFailed;
  }
};

}  // namespace nscapi
