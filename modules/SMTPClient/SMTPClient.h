// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/thread/thread.hpp>
#include <client/command_line_parser.hpp>
#include <client/notification_queue.hpp>
#include <condition_variable>
#include <ctime>
#include <map>
#include <mutex>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/nscapi_targets.hpp>
#include <nscapi/protobuf/command.hpp>

namespace po = boost::program_options;
namespace sh = nscapi::settings_helper;

namespace smtp_client {
struct smtp_client_handler;
}
namespace notification {
struct context;
}

class SMTPClient : public nscapi::impl::simple_plugin {
  std::string channel_;
  // The `hostname` setting as written; expanded into the handler at load.
  std::string hostname_;

  // What a result is handled with: the targets and handlers read from the
  // settings, and the handler with the agent-wide fallbacks (${ca-path}, the
  // expanded hostname). Each load builds a new one and publishes it whole, so
  // a call that takes one uses either the settings before a reload or the
  // ones after it throughout - never tables a reload has emptied and not yet
  // read again.
  struct settings_state {
    settings_state();
    // Held so loadModuleEx can hand it the resolved ${ca-path}; `client` owns
    // it as a handler_interface and cannot give it back.
    std::shared_ptr<smtp_client::smtp_client_handler> handler;
    client::configuration client;
  };

  // What a target with `notify = changes` keeps of a result until its mail
  // goes out: the result, and the two containers a submission would have
  // been sent with. And when the result arrived, which is what the context
  // of its mail (`include context`) is matched against when the mail is
  // built; it is not part of what the notifier saves, so a result restored
  // after a restart has none and its mail goes without context.
  struct notification_payload {
    PB::Commands::QueryResponseMessage::Response result;
    client::destination_container sender;
    client::destination_container target;
    std::time_t received = 0;
  };
  typedef client::notify::notifier<notification_payload> notifier_type;

  // One notifier per target with `notify = changes`, created by the first
  // result for it and closed by unloadModule() (and so by every reload,
  // which re-reads the policy). `accepting_` is false outside a load, so a
  // result that arrives mid-reload does not start a thread nobody stops. A
  // closed notifier refuses results and never writes its state again,
  // so one still held by a result in flight cannot lose that result or
  // overwrite its successor's state.
  std::mutex notifiers_mutex_;
  bool accepting_ = false;
  // Guarded by notifiers_mutex_ too: the published settings, replaced by a
  // load together with setting `accepting_`.
  std::shared_ptr<settings_state> state_;
  // Set for as long as loadModuleEx runs: a call that arrives meanwhile
  // waits for the settings it is reading (see settings()). Not on the
  // loading thread itself, which the core may call back into.
  bool loading_ = false;
  boost::thread::id loading_thread_;
  std::condition_variable loaded_;
  std::map<std::string, std::shared_ptr<notifier_type> > notifiers_;
  // Kept across reloads: the metrics are counters for the life of the agent.
  std::map<std::string, std::shared_ptr<client::notify::counters> > counters_;
  // The core storage context each notifier's state is kept in, keyed by
  // target.
  static const char *state_context() { return "smtp.notifications"; }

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
  void fetchMetrics(PB::Metrics::MetricsMessage::Response *response);

 private:
  void send_test(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response);
  void add_command(client::configuration &config, std::string key, std::string args);
  void add_target(client::configuration &config, std::string key, std::string args);
  std::shared_ptr<notifier_type> notifier_for(const std::string &target, const client::notify::policy &rules, const std::shared_ptr<settings_state> &from);
  void stop_notifiers();
  bool read_context(std::time_t received, notification::context &out);
  std::shared_ptr<settings_state> settings();
  void loaded();
};
