// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <Server.h>

#include <atomic>
#include <boost/thread/thread.hpp>
#include <list>
#include <memory>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <nscapi/protobuf/settings_functions.hpp>
#include <string>

struct ncpa_auth_state;
struct ncpa_tree_state;

// Serves the Nagios NCPA HTTP API (port 5693) so Nagios Core and XI can poll
// the agent with the stock check_ncpa.py plugin and the XI NCPA wizard. The
// module measures nothing itself: it is a bridge over the agent's own queries,
// the way the check_nt server is.
class NCPAServer : public nscapi::impl::simple_plugin {
 public:
  NCPAServer();
  virtual ~NCPAServer();

  bool loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode);
  void prepareShutdown();
  bool unloadModule();

  // The metrics snapshot the built-in tree (cpu, memory, system/uptime) is
  // answered from, handed over by the core about once a second.
  void submitMetrics(const PB::Metrics::MetricsMessage &response) const;

  // `nscp ncpa install [--token <token>] [--allowed-hosts <hosts>] ...`: enable
  // the module and configure the agent so the NCPA tree is complete.
  bool cli_install(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response);
  // `nscp ncpa token --set <token> [--backup]`: store the token hashed.
  bool cli_token(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response);

 private:
  void stop_server();
  // Hash `token` (unless it already is a hash) and stage it under `key`.
  // False, with `error` set, when it cannot be hashed.
  bool stage_token(nscapi::protobuf::functions::settings_query &query, const std::string &key, const std::string &token, std::string &how, std::string &error);

  std::shared_ptr<Mongoose::Server> server_;
  // The token rate limiter. Created once and handed to every controller, so a
  // settings reload does not reset it.
  std::shared_ptr<ncpa_auth_state> auth_;
  // The metrics snapshot and the `delta` samples. Likewise created once: a
  // reload must not leave the tree empty until the next metrics round.
  std::shared_ptr<ncpa_tree_state> tree_;
  // Whether the "the tree is incomplete" line has been written for the
  // current settings; submitMetrics is const and runs on the metrics thread.
  mutable std::atomic<int> rounds_seen_{0};
  // Threads freeing a server released from one of its own threads: they run
  // the controller's destructor, so the destructor waits for them.
  std::list<std::shared_ptr<boost::thread>> retired_;
};
