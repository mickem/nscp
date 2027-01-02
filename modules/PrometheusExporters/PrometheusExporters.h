// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/thread/mutex.hpp>
#include <memory>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/object.hpp>
#include <nscapi/settings/proxy.hpp>
#include <string>
#include <vector>

#include "exporter_config.hpp"
#include "exporter_scrape.hpp"

namespace exporters {

// One exporter as the settings hold it: a section under
// /settings/exporters/targets, or a single `name = url` line in that section.
struct target_object : public nscapi::settings_objects::object_instance_interface {
  typedef nscapi::settings_objects::object_instance_interface parent;

  std::string url;
  int timeout = 10;

  target_object(std::string alias, std::string path) : parent(alias, path) {}

  void read(nscapi::settings_helper::settings_impl_interface_ptr proxy, bool oneliner, bool is_sample) override;
};
typedef nscapi::settings_objects::object_handler<target_object> target_objects;

}  // namespace exporters

// Serves the metrics of other Prometheus exporters through the agent's web
// server. The module measures nothing itself and starts nothing: the
// exporters run as services of their own, and what a scraper reads is their
// exposition, byte for byte.
//
// The `scrape` verb fetches one exporter's metrics over loopback HTTP;
// WEBServer calls it for GET /api/v2/exporters/<name>/metrics once the caller
// has passed its TLS, allowed hosts, login and grant, so the exporter itself
// never has to listen on anything but 127.0.0.1.
class PrometheusExporters : public nscapi::impl::simple_plugin {
 public:
  PrometheusExporters();
  virtual ~PrometheusExporters();

  bool loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode);
  bool unloadModule();

  void check_exporter(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

  // `nscp exporters add --preset node` / `--name x --url ...`
  bool cli_add(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response);
  // `nscp exporters list [--json]`
  bool cli_list(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response);
  // `nscp exporters scrape --name <name>`
  bool cli_scrape(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response);

  // For tests: the function a scrape goes through, in place of loopback HTTP.
  void set_scraper(exporters::scraper scrape) { scrape_ = std::move(scrape); }
  // The configured exporters, by name. A copy: a settings reload replaces
  // the list while a check or a scrape may be reading it.
  std::vector<exporters::target_config> targets() const;
  bool find(const std::string &name, exporters::target_config &out) const;

 private:
  void add_target(const std::string &key, const std::string &value);
  // The configured exporters as a scrape takes them. One whose name cannot be
  // used is logged and left out; one whose url cannot is logged and kept, so
  // that check_exporter reports it as down.
  std::vector<exporters::target_config> read_targets(const std::string &targets_path);
  std::string targets_path() const;
  std::string read_setting(const std::string &path, const std::string &key);

  exporters::target_objects targets_;
  // The section the exporters are read from and `add` writes to. It follows
  // the module's alias, so it is resolved in loadModuleEx and never spelled
  // out anywhere else. Guarded by mutex_: a settings reload rewrites it.
  std::string targets_path_;
  // Loaded under an alias of its own: `add` must not enable a second,
  // default instance next to it. Guarded by mutex_.
  bool aliased_ = false;
  mutable boost::mutex mutex_;
  // Guarded by mutex_.
  std::vector<exporters::target_config> active_;
  exporters::scraper scrape_;
};
