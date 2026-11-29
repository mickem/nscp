// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <NSCAPI.h>

#include <boost/filesystem/path.hpp>
#include <memory>
#include <nsclient/logger/logger.hpp>
#include <string>
#include <utility>
namespace nsclient {
namespace core {
class plugin_exception : public std::exception {
  // The strings live behind shared_ptr so the (implicit) copy constructor is
  // noexcept: a thrown exception may be copied during propagation, and a
  // throwing copy there would call std::terminate (cert-err60-cpp). Copying a
  // shared_ptr only bumps a refcount.
  std::shared_ptr<const std::string> file_;
  std::shared_ptr<const std::string> error_;

 public:
  //////////////////////////////////////////////////////////////////////////
  /// Constructor takes an error message.
  /// @param module The module name
  /// @param error the error message
  plugin_exception(std::string module, std::string error)
      : file_(std::make_shared<const std::string>(std::move(module))), error_(std::make_shared<const std::string>(std::move(error))) {}
  ~plugin_exception() noexcept override = default;

  //////////////////////////////////////////////////////////////////////////
  /// Retrieve the error message from the exception.
  /// @return the error message
  const char *what() const noexcept override { return error_->c_str(); }
  std::string file() const { return *file_; }
  std::string reason() const { return *error_; }
};

class plugin_interface : public logging::logging_subscriber {
  unsigned int plugin_id_;
  std::string alias_;

 public:
  // The id of an instance that is not a loaded module: one opened only to read
  // its name and description (plugin_manager::probe_module), or a cache entry
  // for a module that has been unloaded. No command, channel or setting is
  // ever registered under it.
  static constexpr unsigned int no_plugin_id = static_cast<unsigned int>(-1);

  plugin_interface(const unsigned int id, std::string alias) : plugin_id_(id), alias_(std::move(alias)) {}

  virtual ~plugin_interface() = default;

  virtual bool load_plugin(NSCAPI::moduleLoadMode mode) = 0;
  // True when the last reload had to go ahead with calls into the module still
  // in flight. Only the DLL plugin holds calls off during a reload; everything
  // else has nothing to race with.
  virtual bool reload_raced() const { return false; }
  // True when the calling thread is itself executing inside this module, i.e.
  // the request asking for this is being served by the module it names.
  virtual bool is_dispatching_on_this_thread() const { return false; }
  virtual bool has_start() = 0;
  virtual bool start_plugin() = 0;
  virtual bool has_prepare_shutdown() = 0;
  virtual void prepare_shutdown_plugin() = 0;
  virtual void unload_plugin() = 0;

  virtual std::string getName() = 0;
  virtual std::string getDescription() = 0;
  virtual std::string get_version() = 0;
  // Whether the module declared itself experimental (module.json). A module
  // built before the flag existed does not report one, hence the default.
  virtual bool is_experimental() { return false; }
  // What kind of module it is (module.json "category": check, database,
  // container, server, client, script, scheduling, tool), or empty when it
  // declares none.
  virtual std::string get_category() { return ""; }

  virtual bool hasCommandHandler() = 0;
  virtual NSCAPI::nagiosReturn handleCommand(std::string request, std::string &reply) = 0;
  virtual bool hasNotificationHandler() = 0;
  virtual NSCAPI::nagiosReturn handleNotification(const char *channel, std::string &request, std::string &reply) = 0;
  virtual NSCAPI::nagiosReturn handle_schedule(const std::string &request) = 0;
  virtual bool hasMessageHandler() = 0;
  virtual void handleMessage(const char *data, unsigned int len) = 0;
  virtual bool has_on_event() = 0;
  virtual NSCAPI::nagiosReturn on_event(const std::string &request) = 0;
  virtual bool hasMetricsFetcher() = 0;
  virtual NSCAPI::nagiosReturn fetchMetrics(std::string &request) = 0;
  // Facts producer: the core tells the module why it is asking this round
  // (a serialised PB::Facts::FactsQueryMessage) and gets the sets the module
  // produced back as a PB::Facts::FactsMessage. See
  // service/fact_repository.hpp for what the document is.
  virtual bool hasFactsFetcher() = 0;
  virtual NSCAPI::nagiosReturn fetchFacts(const std::string &request, std::string &response) = 0;
  // Diagnostics producer: no request, the module's sections back as a
  // serialised PB::Diagnostics::DiagnosticsMessage. Not pure: only a DLL
  // module built with `"diagnostics": "produce"` has one.
  virtual bool hasDiagnosticsFetcher() { return false; }
  virtual NSCAPI::nagiosReturn fetchDiagnostics(std::string &) { throw plugin_exception(get_alias_or_name(), "Module does not produce diagnostics"); }
  // Discovery producer: a serialised PB::Discovery::DiscoveryRequestMessage
  // in (LIST, or RUN one probe), a DiscoveryResponseMessage back. Not pure:
  // only a DLL module whose module.json declares "discovery" has one.
  virtual bool hasDiscoveryFetcher() { return false; }
  virtual NSCAPI::nagiosReturn fetchDiscovery(const std::string &, std::string &) {
    throw plugin_exception(get_alias_or_name(), "Module does not answer discovery probes");
  }
  virtual bool hasMetricsSubmitter() = 0;
  virtual NSCAPI::nagiosReturn submitMetrics(const std::string &request) = 0;
  virtual bool has_command_line_exec() = 0;
  virtual int commandLineExec(bool targeted, std::string &request, std::string &reply) = 0;
  virtual bool has_routing_handler() = 0;
  virtual bool route_message(const char *channel, const char *buffer, unsigned int buffer_len, char **new_channel_buffer, char **new_buffer,
                             unsigned int *new_buffer_len) = 0;

  virtual bool is_duplicate(boost::filesystem::path file, std::string alias) = 0;
  virtual std::string getModule() = 0;

  std::string get_alias() { return alias_; }
  std::string get_alias_or_name() {
    if (!alias_.empty()) return alias_;
    return getModule();
  }
  unsigned int get_id() const { return plugin_id_; }
};
}  // namespace core
}  // namespace nsclient