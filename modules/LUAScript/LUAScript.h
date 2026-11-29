// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <atomic>
#include <boost/scoped_ptr.hpp>
#include <lua/lua_core.hpp>
#include <lua/lua_script.hpp>
#include <memory>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/protobuf/command.hpp>
#include <scripts/script_interface.hpp>
#include <scripts/script_nscp.hpp>
#include <scripts/script_root.hpp>

class LUAScript : public nscapi::impl::simple_plugin {
 private:
  // Shared so a dispatch can hold its own reference across unloadModule; all
  // three are replaced on every reload, so they are read and written with
  // std::atomic_load / atomic_store only.
  std::shared_ptr<scripts::script_manager<lua::lua_traits> > scripts_;
  std::shared_ptr<lua::lua_runtime> lua_runtime_;
  std::shared_ptr<scripts::nscp::nscp_runtime_impl> nscp_runtime_;
  // The scripts folder (`script root`): replaced on every reload too, while a
  // web worker may be running `lua list` through commandLineExec, so it is
  // published the same way as the three above.
  scripts::root::published_folder root_;

  boost::filesystem::path scripts_folder() const { return root_.get(); }

  void start_scripts();

 public:
  // Discovery probe (module.json "discovery"): the scripts under the
  // configured script root, by name, for the web UI's script picker. Lists
  // the root and nothing above it; runs only when asked.
  void fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response);

  LUAScript() {}
  virtual ~LUAScript() {}
  // Module calls
  bool loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode);
  bool startModule();

  bool unloadModule();
  void query_fallback(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                      const PB::Commands::QueryRequestMessage &request_message);
  bool commandLineExec(const int target_mode, const PB::Commands::ExecuteRequestMessage::Request &request,
                       PB::Commands::ExecuteResponseMessage::Response *response, const PB::Commands::ExecuteRequestMessage &request_message);
  void execute_script(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response);
  bool exec_script_command(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response,
                           const PB::Commands::ExecuteRequestMessage &request_message);
  void handleNotification(const std::string &channel, const PB::Commands::QueryResponseMessage::Response &request,
                          PB::Commands::SubmitResponseMessage::Response *response, const PB::Commands::SubmitRequestMessage &request_message);

  bool reload(std::wstring &msg);

  bool loadScript(std::string alias, std::string file);
  //	NSCAPI::nagiosReturn execute_and_load(std::list<std::wstring> args, std::wstring &message);
  //	NSCAPI::nagiosReturn handleSimpleNotification(const std::wstring channel, const std::wstring source, const std::wstring command, NSCAPI::nagiosReturn
  // code, std::wstring msg, std::wstring perf); 	NSCAPI::nagiosReturn handleRAWCommand(const wchar_t* char_command, const std::string &request,
  // std::string &response); 	NSCAPI::nagiosReturn commandLineExec(const std::wstring &command, std::list<std::wstring> &arguments, std::wstring &result);
};
