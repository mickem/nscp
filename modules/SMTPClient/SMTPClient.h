// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <client/command_line_parser.hpp>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/nscapi_targets.hpp>
#include <nscapi/protobuf/command.hpp>

namespace po = boost::program_options;
namespace sh = nscapi::settings_helper;

namespace smtp_client {
struct smtp_client_handler;
}

class SMTPClient : public nscapi::impl::simple_plugin {
  std::string channel_;
  // The `hostname` setting as written; expanded into the handler at load.
  std::string hostname_;
  // Held so loadModuleEx can hand it the resolved ${ca-path}; client_ owns it
  // as a handler_interface and cannot give it back.
  std::shared_ptr<smtp_client::smtp_client_handler> handler_;
  client::configuration client_;

 public:
  SMTPClient();
  virtual ~SMTPClient();
  // Module calls
  bool loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode);
  bool unloadModule();

  void query_fallback(const PB::Commands::QueryRequestMessage &request_message, PB::Commands::QueryResponseMessage &response_message);
  bool commandLineExec(const int target_mode, const PB::Commands::ExecuteRequestMessage &request, PB::Commands::ExecuteResponseMessage &response);
  void handleNotification(const std::string &channel, const PB::Commands::SubmitRequestMessage &request_message,
                          PB::Commands::SubmitResponseMessage *response_message);

 private:
  void send_test(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response);
  void add_command(std::string key, std::string args);
  void add_target(std::string key, std::string args);
};
