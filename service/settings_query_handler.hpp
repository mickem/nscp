// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <nscapi/protobuf/settings.hpp>
#include <nsclient/logger/logger.hpp>
#include <timer.hpp>

#include "nsclient_core_interface.hpp"

namespace nsclient {

namespace core {

class settings_query_handler {
  logging::logger_instance logger_;
  const PB::Settings::SettingsRequestMessage &request_;
  std::shared_ptr<core_interface> core_;
  timer t;

 public:
  settings_query_handler(std::shared_ptr<core_interface> core, const PB::Settings::SettingsRequestMessage &request);

  void parse(PB::Settings::SettingsResponseMessage &response);

  void parse_inventory(const PB::Settings::SettingsRequestMessage::Request::Inventory &q, PB::Settings::SettingsResponseMessage::Response *rp);
  void parse_query(const PB::Settings::SettingsRequestMessage::Request::Query &q, PB::Settings::SettingsResponseMessage::Response *rp);
  void parse_registration(const PB::Settings::SettingsRequestMessage::Request::Registration &q, int plugin_id,
                          PB::Settings::SettingsResponseMessage::Response *rp);
  void parse_update(const PB::Settings::SettingsRequestMessage::Request::Update &q, PB::Settings::SettingsResponseMessage::Response *rp);
  void parse_control(const PB::Settings::SettingsRequestMessage::Request::Control &q, PB::Settings::SettingsResponseMessage::Response *rp);
  void parse_diff(const PB::Settings::SettingsRequestMessage::Request::Diff &q, PB::Settings::SettingsResponseMessage::Response *rp);
  void parse_validate(PB::Settings::SettingsResponseMessage::Response *rp);

 private:
  bool save_or_stage(PB::Settings::SettingsResponseMessage::Response *rp);

 private:
  void recurse_find(PB::Settings::SettingsResponseMessage::Response::Query *rpp, const std::string base, bool recurse, bool fetch_keys, bool redact);
  // Returns "***" for a non-empty value whose key is registered sensitive
  // when redact is set, otherwise the value unchanged. Mirrors parse_diff's
  // masking so every read path treats sensitive keys the same way.
  static std::string redact_value(const std::string &path, const std::string &key, const std::string &value, bool redact);
  // Why `update` cannot be made - its key is overridden from the environment -
  // or empty when it can.
  static std::string update_refusal(const PB::Settings::SettingsRequestMessage::Request::Update &update);
  // Say on `info` which environment variable overrides the key, if one does.
  static void report_override(const std::string &path, const std::string &key, PB::Settings::Information *info);
  // The registered default of a key as a reader may see it: empty where
  // redact_value() would mask a value of that key.
  static std::string redact_default(const std::string &path, const std::string &key, const std::string &value, bool redact);
  void settings_add_plugin_data(const std::set<unsigned int> &plugins, PB::Settings::Information *info);
  logging::logger_instance get_logger() const { return logger_; }
};

}  // namespace core
}  // namespace nsclient
