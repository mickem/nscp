// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <nscapi/nscapi_discovery_helper.hpp>
#include <atomic>
#include <check/path_access_policy.hpp>
#include <memory>
#include <nscapi/nscapi_facts_helper.hpp>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/diagnostics.hpp>
#include <nscapi/protobuf/metrics.hpp>

#include "collector_thread.hpp"
#include "growth_spots.hpp"

class CheckDisk : public nscapi::impl::simple_plugin {
  bool show_errors_;
  // A reload replaces the collector while checks are running: the core calls
  // loadModuleEx(reloadStart) on the live module without waiting for the
  // threads that are inside handleCommand. Publishing the pointer atomically
  // and taking a copy in every check keeps the old instance alive until the
  // last check that observed it returns, instead of freeing its mutexes and
  // trend snapshot under a check that is reading them.
  std::shared_ptr<collector_thread> collector_;
  // Which paths a caller may name in check_files, check_single_file,
  // check_largest_files and check_disk_write. Open by default, so an upgrade changes nothing; see
  // docs/docs/concepts/check-access.md.
  check::access::path_policy file_access_;
  // Whether this module is configured to produce the `storage.volumes` fact
  // set ([/settings/disk/facts]). Read by fetchFacts on the core's scheduler
  // while a reload may be writing it.
  std::atomic<bool> facts_volumes_{false};
  // How much of each metrics section fetchMetrics publishes
  // ([/settings/disk/metrics]). Rebuilt and swapped whole by every load, a
  // reload included, while the metrics thread may be reading it.
  nscapi::metrics_level::policy_holder metrics_levels_;
  // The disk.growth_spots walker ([/settings/disk/diagnostics] growth spots),
  // null while the section is off. Replaced on a reload like the collector,
  // and published the same way: fetchDiagnostics runs on the core's thread.
  std::shared_ptr<growth_spots::walker> growth_spots_;

 public:
  CheckDisk();
  virtual ~CheckDisk() {}

  // Module calls
  bool loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode);
  bool unloadModule();

  std::wstring get_filter(unsigned int drvType);

  // Check commands
  NSCAPI::nagiosReturn check_filesize(const std::string &target, const std::string &command, std::list<std::string> &arguments, std::string &msg,
                                      std::string &perf);
  NSCAPI::nagiosReturn check_files(const std::string &target, const std::string &command, std::list<std::string> &arguments, std::string &msg,
                                   std::string &perf);
  void check_files(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_single_file(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_drivesize(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_disk_io(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_disk_write(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_disk_health(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_uncpath(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_storagepool(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_shadowcopy(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_fsrm_quota(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_share(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_smb_client(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_smart(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_mount(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void check_largest_files(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

  // Metrics
  void fetchMetrics(PB::Metrics::MetricsMessage::Response *response);

  // Host facts
  void fetchFacts(const nscapi::facts::request &request, nscapi::facts::response &response);

  // Diagnostics: copies the growth-spots walker's last round, never walks.
  void fetchDiagnostics(PB::Diagnostics::DiagnosticsMessage *response);
  // Discovery probes (module.json "discovery"): `host.volumes`, the volumes
  // of this host, which the check recommender reads.
  void fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response);

  // Legacy checks
  void checkDriveSize(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
  void checkFiles(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

  // The collector as every caller must read it: a shared_ptr, never a raw
  // pointer into one. Returning `get_collector_ptr().get()` would hand back a
  // pointer whose owning temporary dies at the end of the caller's expression,
  // so a reload replacing the member could free the collector under a caller
  // that still held it - the very race the atomic publication above exists to
  // close. Never dereference the member directly either: a reload can replace
  // it between the test and the call.
  std::shared_ptr<collector_thread> get_collector_ptr() const { return std::atomic_load(&collector_); }
};
