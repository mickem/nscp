// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <Server.h>

#include <boost/thread/thread.hpp>
#include <list>
#include <memory>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/settings_functions.hpp>
#include <string>
#include <vector>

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

  // `nscp ncpa install [--token <token>] [--allowed-hosts <hosts>] ...`: enable
  // the module and configure the agent so the NCPA tree is complete. With
  // `--web-user <name>` it also adds a WEBServer user whose password is the
  // token, for a monitoring server that already holds the token (Nagios XI).
  bool cli_install(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response);
  // `nscp ncpa token --set <token> [--backup] [--web-user <name>]`: store the
  // token hashed, and move the web user that logs in with it along.
  bool cli_token(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response);

 private:
  void stop_server();
  // Hash `token` (unless it already is a hash) and stage it under `key`.
  // False, with `error` set, when it cannot be hashed. `stored` receives what
  // was staged, so the same value can be staged for a web user.
  bool stage_token(nscapi::protobuf::functions::settings_query &query, const std::string &key, const std::string &token, std::string &how, std::string &error,
                   std::string *stored_out = nullptr);
  // The token as it is configured now (normally its hash), or "" when none is set.
  std::string configured_token();
  // One value as the settings store holds it, or "" when it is not set.
  std::string read_setting(const std::string &path, const std::string &key);
  // Whether /settings/WEB/server/users/<name> holds a user.
  bool web_user_exists(const std::string &name);
  // Whether `install --web-user <name>` may write its user and role: false,
  // with `error` set, when the name is one WEBServer uses itself or already
  // belongs to a user or role this command did not write. An existing user is
  // this command's when its role carries its own name and its password is
  // `token`, the token as configured now.
  bool web_user_available(const std::string &name, const std::string &token, std::string &error);
  // Whether `token --web-user <name>` may replace that user's password: false,
  // with `error` set, unless it exists, is not a name WEBServer uses itself,
  // has the role of its own name that `install --web-user` gives it, and either
  // logs in with a token now or has a role with the grants install writes.
  bool web_user_is_token_user(const std::string &name, std::string &error);
  // Whether /modules loads WEBServer as the settings are now, under its own
  // name. `alias` is set to a name it is loaded under instead of or beside
  // that, if any: such an instance has its settings under /settings/WEB/<alias>.
  bool web_server_enabled(std::string &alias);
  // The web users whose stored password is this very value, which is how the
  // ones that log in with the token are told apart.
  std::vector<std::string> web_users_with_password(const std::string &password);
  // The web users with a password other than `name` and `admin`, each with its
  // role: who else can log in once WEBServer is enabled.
  std::vector<std::string> other_web_users(const std::string &name);

  std::shared_ptr<Mongoose::Server> server_;
  // The token rate limiter. Created once and handed to every controller, so a
  // settings reload does not reset it.
  std::shared_ptr<ncpa_auth_state> auth_;
  // The `delta` samples of the built-in tree. Likewise created once, so a
  // reload does not restart every delta.
  std::shared_ptr<ncpa_tree_state> tree_;
  // Threads freeing a server released from one of its own threads: they run
  // the controller's destructor, so the destructor waits for them.
  std::list<std::shared_ptr<boost::thread>> retired_;
};
