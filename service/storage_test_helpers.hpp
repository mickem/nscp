// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// What the storage tests (storage_test.cpp, storage_backend_test.cpp) share:
// a stand-in plugin, a logger that records errors, and the file store's
// on-disk format written by hand.

#pragma once

#include <boost/filesystem.hpp>
#include <fstream>
#include <map>
#include <memory>
#include <nscapi/protobuf/io.hpp>
#include <nscapi/protobuf/storage.hpp>
#include <nsclient/logger/logger.hpp>
#include <string>
#include <utility>
#include <vector>

#include "path_manager.hpp"
#include "plugins/plugin_interface.hpp"
#include "storage_file_backend.hpp"
#include "storage_manager.hpp"

namespace storage_test {

// A loaded module, as far as storage can tell: an id, a module name and an
// optional alias. Nothing else is ever called on it.
class storage_test_plugin : public nsclient::core::plugin_interface {
 public:
  storage_test_plugin(unsigned int id, std::string module, std::string alias = "") : plugin_interface(id, std::move(alias)), module_(std::move(module)) {}

  bool load_plugin(NSCAPI::moduleLoadMode) override { return true; }
  bool has_start() override { return false; }
  bool start_plugin() override { return true; }
  bool has_prepare_shutdown() override { return false; }
  void prepare_shutdown_plugin() override {}
  void unload_plugin() override {}
  std::string getName() override { return module_; }
  std::string getDescription() override { return module_; }
  std::string get_version() override { return "1.0.0"; }
  bool hasCommandHandler() override { return false; }
  NSCAPI::nagiosReturn handleCommand(std::string, std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasNotificationHandler() override { return false; }
  NSCAPI::nagiosReturn handleNotification(const char *, std::string &, std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  NSCAPI::nagiosReturn handle_schedule(const std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasMessageHandler() override { return false; }
  void handleMessage(const char *, unsigned int) override {}
  bool has_on_event() override { return false; }
  NSCAPI::nagiosReturn on_event(const std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasMetricsFetcher() override { return false; }
  NSCAPI::nagiosReturn fetchMetrics(std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasFactsFetcher() override { return false; }
  NSCAPI::nagiosReturn fetchFacts(const std::string &, std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasMetricsSubmitter() override { return false; }
  NSCAPI::nagiosReturn submitMetrics(const std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool has_command_line_exec() override { return false; }
  int commandLineExec(bool, std::string &, std::string &) override { return 0; }
  bool has_routing_handler() override { return false; }
  bool route_message(const char *, const char *, unsigned int, char **, char **, unsigned int *) override { return false; }
  bool is_duplicate(boost::filesystem::path, std::string) override { return false; }
  std::string getModule() override { return module_; }
  void on_log_message(const std::string &) override {}

 private:
  std::string module_;
};

// Records error lines so a test can tell a quiet success from a logged failure.
class recording_logger : public nsclient::logging::logger {
 public:
  std::vector<std::string> errors;

  void trace(const std::string &, const char *, int, const std::string &) override {}
  std::vector<std::string> debugs;
  void debug(const std::string &, const char *, int, const std::string &message) override { debugs.push_back(message); }
  std::vector<std::string> infos;
  void info(const std::string &, const char *, int, const std::string &message) override { infos.push_back(message); }
  std::vector<std::string> warnings;
  void warning(const std::string &, const char *, int, const std::string &message) override { warnings.push_back(message); }
  void error(const std::string &, const char *, int, const std::string &message) override { errors.push_back(message); }
  void critical(const std::string &, const char *, int, const std::string &message) override { errors.push_back(message); }
  bool should_trace() const override { return false; }
  bool should_debug() const override { return false; }
  bool should_info() const override { return false; }
  bool should_warning() const override { return true; }
  bool should_error() const override { return true; }
  bool should_critical() const override { return true; }
  void raw(const std::string &) override {}
  void add_subscriber(nsclient::logging::logging_subscriber_instance) override {}
  nsclient::logging::unsubscribe_result close_subscriber(nsclient::logging::logging_subscriber_instance) override { return {}; }
  void reopen_subscriber(nsclient::logging::logging_subscriber_instance) override {}
  bool drop_subscriber(nsclient::logging::logging_subscriber_instance) override { return false; }
  nsclient::logging::unsubscribe_result remove_subscriber(nsclient::logging::logging_subscriber_instance) override { return {}; }
  std::vector<nsclient::logging::logging_subscriber_instance> clear_subscribers() override { return {}; }
  bool startup() override { return false; }
  bool shutdown() override { return false; }
  void destroy() override {}
  void configure() override {}
  void set_log_level(std::string) override {}
  std::string get_log_level() const override { return ""; }
  void set_backend(std::string) override {}
};

inline PB::Storage::Storage::Entry make_entry(const std::string &context, const std::string &key, const std::string &value) {
  PB::Storage::Storage::Entry e;
  e.set_context(context);
  e.set_key(key);
  e.set_value(value);
  return e;
}

inline std::map<std::string, std::string> as_map(const nsclient::core::storage_manager::entry_list &list) {
  std::map<std::string, std::string> ret;
  for (const auto &e : list) ret[e.key()] = e.value();
  return ret;
}

// A storage_manager over the file store, whatever store the build uses.
inline std::shared_ptr<nsclient::core::storage_manager> make_file_store(const nsclient::core::path_instance &path,
                                                                        const nsclient::logging::logger_instance &logger) {
  return std::make_shared<nsclient::core::storage_manager>(
      logger, std::unique_ptr<nsclient::core::storage_backend>(new nsclient::core::storage_file_backend(path, logger)));
}

struct stored_block {
  std::string owner;
  std::string context;
  std::string key;
  std::string value;
};

template <typename T>
void write_chunk(::google::protobuf::io::CodedOutputStream &stream, const T &obj) {
  const std::string tmp = obj.SerializeAsString();
  stream.WriteVarint32(static_cast<uint32_t>(tmp.size()));
  stream.WriteString(tmp);
}

template <typename T>
bool read_chunk(::google::protobuf::io::CodedInputStream &stream, T &obj) {
  uint32_t size = 0;
  if (!stream.ReadVarint32(&size)) return false;
  std::string tmp;
  if (!stream.ReadString(&tmp, size)) return false;
  return obj.ParseFromString(tmp);
}

// A file store (nsclient.db) as an agent of the given file version wrote it.
// Version 1 is an agent without per-module owners: every entry owned by
// whatever plugin had id 0 at the time.
inline void write_store_file(const boost::filesystem::path &file, long long version, const std::vector<stored_block> &blocks) {
  std::ofstream out(file.string().c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
  ::google::protobuf::io::OstreamOutputStream raw(&out);
  ::google::protobuf::io::CodedOutputStream coded(&raw);
  ::PB::Storage::Storage::File header;
  header.set_version(version);
  header.set_entries(static_cast<long long>(blocks.size()));
  write_chunk(coded, header);
  for (const stored_block &b : blocks) {
    ::PB::Storage::Storage::Block block;
    block.set_owner(b.owner);
    block.mutable_entry()->set_context(b.context);
    block.mutable_entry()->set_key(b.key);
    block.mutable_entry()->set_value(b.value);
    write_chunk(coded, block);
  }
}

}  // namespace storage_test
