// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <atomic>
#include <memory>
#include <nscapi/command_alias.hpp>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/protobuf/command.hpp>
#include <string>

#include "commands.hpp"
#include "script_interface.hpp"

class CheckExternalScripts : public nscapi::impl::simple_plugin {
 private:
  std::shared_ptr<script_provider_interface> provider_;
  alias::command_handler aliases_;
  unsigned int timeout;
  bool kill_tree;
  // Where scripts are started from: the base a relative command is rooted at
  // (the folder above the scripts folder, or ${base-path}) and the directory
  // the child runs in (the same folder, or empty for the launcher's own
  // choice - see exec_arguments). Rewritten by every reload while query
  // threads read it in handle_command, so the pair is published whole, as
  // one atomically swapped object.
  struct launch_site {
    std::string root;
    std::string working_directory;
  };
  std::shared_ptr<const launch_site> launch_;
  bool allowArgs_;
  bool allowNasty_;

 public:
  // Discovery probe (module.json "discovery"): the scripts under the
  // configured script root, by name, for the web UI's script picker. Lists
  // the root and nothing above it; runs only when asked.
  void fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response);

  CheckExternalScripts();
  virtual ~CheckExternalScripts();
  // Module calls
  bool loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode);
  bool unloadModule();
  void prepareShutdown();
  void query_fallback(const PB::Commands::QueryRequestMessage_Request &request, PB::Commands::QueryResponseMessage_Response *response,
                      const PB::Commands::QueryRequestMessage &request_message);
  bool commandLineExec(const int target_mode, const PB::Commands::ExecuteRequestMessage_Request &request,
                       PB::Commands::ExecuteResponseMessage_Response *response, const PB::Commands::ExecuteRequestMessage &request_message);

 private:
  void handle_command(const commands::command_object &cd, const std::list<std::string> &args, PB::Commands::QueryResponseMessage_Response *response);
  void handle_alias(const alias::command_object &cd, const std::list<std::string> &args, PB::Commands::QueryResponseMessage_Response *response);
  void addAllScriptsFrom(std::string str_path);
  void add_command(std::string key, std::string arg);
  void add_alias(std::string key, std::string command);
  void add_wrapping(std::string key, std::string command);
};
