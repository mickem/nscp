// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <list>
#include <memory>
#include <mutex>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/settings/object.hpp>
#include <string>
#include <vector>

#include "screen_checks.hpp"
#include "screen_state.hpp"

// On-screen validation for kiosks and wall screens: is the screen showing
// what it should? check_screen compares configured regions of the console's
// screen with references learned on the device; check_window inspects the
// windows on it. Both only observe: nothing is clicked or typed, and no
// screenshot leaves the device.
//
// The agent runs in session 0, where there is no desktop to look at, so the
// pixels are read by nscp-screen-helper.exe, which this module starts inside
// the logged-in console session for every check (screen_source_win.cpp).
// The module keeps the region settings, the learned references (a file under
// ${data-path}) and each region's change history; the helper keeps nothing.
//
// No thread of its own: a check starts the helper and waits for it, so a
// settings reload only swaps the region list.
class CheckScreen : public nscapi::impl::simple_plugin {
  struct region_object : public nscapi::settings_objects::object_instance_interface {
    typedef nscapi::settings_objects::object_instance_interface parent;
    int monitor = 0;
    std::string area;
    std::string mask;
    region_object(std::string alias, std::string path) : parent(alias, path) {}
    void read(nscapi::settings_helper::settings_impl_interface_ptr proxy, bool oneliner, bool is_sample) override;
  };
  typedef nscapi::settings_objects::object_handler<region_object> region_handler;

  region_handler regions_;
  std::string helper_path_;
  std::string root_path_;
  std::string references_path_;
  unsigned int timeout_ = 30;
  ::check_screen::change_tracker history_;

  // What a check reads: swapped whole on load, so a check running during a
  // settings reload sees either the old regions or the new ones.
  std::mutex mutex_;
  std::shared_ptr<const std::vector<::check_screen::region_config>> active_;

  void add_region(const std::string &key, const std::string &value);
  ::check_screen::screen_context context();

 public:
  CheckScreen() {}

  bool loadModuleEx(const std::string &alias, NSCAPI::moduleLoadMode mode);
  bool unloadModule();

  void check_screen(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_window(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

  NSCAPI::nagiosReturn commandLineExec(int target_mode, const std::string &command, const std::list<std::string> &arguments, std::string &result);
};
