// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <memory>
#include <nscapi/nscapi_core_wrapper.hpp>
#include <settings/client/settings_client_interface.hpp>
#include <settings/core_lifetime.hpp>
#include <settings/settings_core.hpp>

namespace settings_client {
// The settings core is owned by settings_manager and retired at shutdown
// (destroy_settings()), while a proxy can outlive it inside whatever plugin or
// registry still holds it. So every call takes a lease on the core for its own
// duration (see settings::core_lifetime): shutdown waits for a call in flight,
// and a call after the core is gone throws a settings_exception instead of
// reading freed memory. The log forwarders drop the line instead, since a
// logging call must not throw.
class settings_proxy : public nscapi::settings_helper::settings_impl_interface {
 private:
  std::shared_ptr<settings::core_lifetime> lifetime_;

 public:
  typedef settings::core_lifetime::lease<settings::settings_core> core_lease;

  explicit settings_proxy(std::shared_ptr<settings::core_lifetime> lifetime) : lifetime_(std::move(lifetime)) {}

  typedef std::list<std::string> string_list;

  inline core_lease get_core() const { return settings::core_lifetime::acquire<settings::settings_core>(lifetime_); }
  inline core_lease try_get_core() const { return settings::core_lifetime::try_acquire<settings::settings_core>(lifetime_); }
  inline settings::instance_ptr get_impl() const { return get_core()->get(); }
  virtual void register_path(std::string path, std::string title, std::string description, bool advanced, bool is_sample) {
    get_core()->register_path(0xffff, path, title, description, advanced, is_sample);
  }

  virtual void register_subkey(std::string path, std::string title, std::string description, bool advanced, bool is_sample) {
    get_core()->register_subkey(0xffff, path, title, description, advanced, is_sample);
  }

  void register_user_keys(std::string path) override { get_core()->register_user_keys(0xffff, path); }

  virtual void register_key(std::string path, std::string key, std::string type, std::string title, std::string description, std::string defValue,
                            bool advanced, bool is_sample, bool is_sensitive) {
    const core_lease core = get_core();
    core->register_key(0xffff, path, key, type, title, description, defValue, advanced, is_sample);
    if (is_sensitive) {
      core->add_sensitive_key(0xffff, path, key);
    }
  }
  virtual void register_tpl(std::string path, std::string title, std::string icon, std::string description, std::string fields) {}

  // The instance is only used while the lease is held: get_impl() alone would
  // hand back an instance that outlives the core's lease.
  virtual std::string get_string(std::string path, std::string key, std::string def) { return get_core()->get()->get_string(path, key, def); }
  virtual void set_string(std::string path, std::string key, std::string value) { get_core()->get()->set_string(path, key, value); }

  virtual string_list get_sections(std::string path) { return get_core()->get()->get_sections(path); }
  virtual string_list get_keys(std::string path) { return get_core()->get()->get_keys(path); }
  virtual std::string expand_path(std::string key) { return get_core()->expand_path(key); }

  virtual void remove_key(std::string path, std::string key) { return get_core()->get()->remove_key(path, key); }
  virtual void remove_path(std::string path) { return get_core()->get()->remove_path(path); }

  virtual void err(const char* file, int line, std::string message) {
    if (const core_lease core = try_get_core()) core->get_logger()->error("settings", file, line, message);
  }
  virtual void warn(const char* file, int line, std::string message) {
    if (const core_lease core = try_get_core()) core->get_logger()->warning("settings", file, line, message);
  }
  virtual void info(const char* file, int line, std::string message) {
    if (const core_lease core = try_get_core()) core->get_logger()->info("settings", file, line, message);
  }
  virtual void debug(const char* file, int line, std::string message) {
    if (const core_lease core = try_get_core()) core->get_logger()->debug("settings", file, line, message);
  }
};
}  // namespace settings_client
