// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckDisk.h"

#ifdef WIN32
#include <windows.h>
#endif

#include <algorithm>
#include <cctype>
#include <compat.hpp>
#include <file_helpers.hpp>
#include <limits>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/nscapi_plugin_wrapper.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/helpers.hpp>
#include <set>
#include <str/format.hpp>
#include <str/utf8.hpp>
#include <vector>

#include "check_disk_health.hpp"
#include "check_disk_write.hpp"
#include "check_drive.hpp"
#include "check_files.hpp"
#include "check_fsrm_quota.hpp"
#include "check_largest_files.hpp"
#include "check_mount.hpp"
#include "check_shadowcopy.hpp"
#include "check_share.hpp"
#include "check_single_file.hpp"
#include "check_smart.hpp"
#include "check_smb_client.hpp"
#include "check_storagepool.hpp"
#include "check_uncpath.hpp"
#include "file_finder.hpp"
#include "filter.hpp"
#include "storage_facts.hpp"

namespace sh = nscapi::settings_helper;
namespace po = boost::program_options;

CheckDisk::CheckDisk() : show_errors_(false), file_access_("file", "files", "/settings/disk") {}

namespace {

// One key per child bundle fetchMetrics publishes under `disk`, named after
// the bundle ([/settings/disk/metrics]).
// clang-format off
const nscapi::metrics_level::section_key metrics_sections[] = {
  {"io", "DISK I/O METRICS",
   "Level for disk.io, I/O rates, latencies and queue lengths per physical disk, and the _Total row that aggregates them. summary keeps the "
   "_Total row (disk.io._Total.*) and drops the per-disk rows."},
  {"free", "DISK FREE METRICS",
   "Level for disk.free, space per mounted volume plus disk.free.total.{total,free,used,user_free,free_pct,used_pct}: the space of every volume "
   "listed added up, with the shares recomputed from the sums. A filesystem mounted at several places (the same device id or block device) is counted once, and ZFS datasets are added as the pool they share (what each has used plus the pool's free space once, so snapshots "
   "and unmounted datasets are not in it); on Windows every volume listed is added. "
   "The total is published at full and at summary; summary keeps only it and drops the per-volume rows. It has no used_change_1h/24h, and it is "
   "left out when no volume reports a size, and when a volume is itself named total."},
};
// clang-format on

// Both sections have an aggregate for a summary to keep.
const std::set<std::string> metrics_summarisable = {"io", "free"};
// The collector hands out an immutable, shared snapshot (null before it has
// ticked, or when no collector is running); the check wants a plain map. The
// caller keeps the snapshot alive for the duration of the check.
const check_drive::trend_map &deref_trends(const collector_thread::trend_snapshot &snapshot) {
  static const check_drive::trend_map empty;
  return snapshot ? *snapshot : empty;
}
const check_drive::change_map &deref_changes(const collector_thread::change_snapshot &snapshot) {
  static const check_drive::change_map empty;
  return snapshot ? *snapshot : empty;
}

// Publish the logical drive list as a host tag (`drives=c:,d:`), consumed by
// the web UI and by fleet group selectors. Windows-only: on other platforms
// mount points are too dynamic to make a useful identity-style tag.
void publish_drives_tag(const nscapi::core_wrapper *core) {
#ifdef WIN32
  wchar_t buffer[512];
  const DWORD length = GetLogicalDriveStringsW(511, buffer);
  if (length == 0 || length >= 512) return;
  std::string drives;
  for (const wchar_t *drive = buffer; *drive != L'\0'; drive += wcslen(drive) + 1) {
    std::string entry = utf8::cvt<std::string>(std::wstring(drive));
    while (!entry.empty() && entry.back() == '\\') entry.pop_back();
    std::transform(entry.begin(), entry.end(), entry.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (entry.empty()) continue;
    if (!drives.empty()) drives += ",";
    drives += entry;
  }
  if (!drives.empty()) core->set_tag("drives", drives);
#else
  (void)core;
#endif
}
}  // namespace

bool CheckDisk::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode) {
  // A reload replaces the collector: stop the running one first. Publish the
  // replacement atomically and configure it through the local copy: a check
  // running right now holds its own reference to whichever instance it read,
  // so the old one dies when that check returns rather than under it.
  const std::shared_ptr<collector_thread> previous = std::atomic_load(&collector_);
  if (previous) previous->stop();
  const std::shared_ptr<collector_thread> fresh = std::make_shared<collector_thread>(get_core(), get_id());
  // The hour and day of used-space history live in memory only: hand them to
  // the replacement, or every settings reload (a fleet bundle, a change in the
  // web UI) would make used_change_1h/24h unknown for another hour or day.
  // The old collector's thread is joined, so its history is safe to copy.
  if (previous) fresh->seed_used_history(previous->get_used_history());
  std::atomic_store(&collector_, fresh);

  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
  settings.set_alias("disk", alias);

  // A reload calls loadModuleEx again on the live module and the predefined
  // entries below are appended, so drop them or every reload doubles the
  // list. The mode and the allow list are replaced by their callbacks and
  // stay in force meanwhile, so a check arriving mid-reload is not let
  // through an open gate.
  file_access_.reset();

  // clang-format off
  settings.alias().add_path_to_settings()
    ("files", sh::fun_values_path([this](const auto& key, const auto& value) { file_access_.add_predefined(key, value); }),
      "PREDEFINED PATHS", "Files and folders the disk checks may use by name, as <name> = <path>.\n"
      "A name defined here can be used as file=<name> (or path=<name>) in any access mode, and is the only thing accepted "
      "when 'file access' is set to predefined.")
    ;
  // clang-format on

  std::string collection_interval, trend_interval, trend_retention;
  // clang-format off
  settings.alias().add_key_to_settings()
    .add_string("file access", sh::string_fun_key([this](const auto& value) { file_access_.set_mode(value); }, "any"),
        "FILE ACCESS MODE",
        "Which paths a caller may ask check_files, check_single_file, check_largest_files and check_disk_write to use: any (the default - any path the caller names, which is "
        "how every earlier release behaved), allowed (only paths matching 'allowed files') or predefined (only names defined in the "
        "[/settings/disk/files] section).\n"
        "These checks do not return file contents, but they enumerate whole directory trees (name, size, timestamps) and can report a file's checksum, so "
        "on a host where callers may pass arguments (NRPE with 'allow arguments', or the REST API) this decides how much of the filesystem a check can "
        "describe. See the 'Restricting what a check may read' section of the documentation.")
    .add_string("allowed files", sh::string_fun_key([this](const auto& value) { file_access_.set_allow_list(value); }, ""),
        "ALLOWED PATHS",
        "Comma separated list of paths the disk checks may use when 'file access' is set to allowed.\n"
        "An entry naming a directory (or a path which does not exist yet) allows it and everything beneath it at any depth; an entry naming an existing "
        "file is that single file; an entry containing * or ? is a wildcard matched against the whole path, where * and ? do not cross a directory "
        "separator and ** does. Paths are resolved (`..` is flattened and symbolic links and junctions are followed) before they are matched, so a link "
        "planted inside an allowed directory does not widen it.")
    .add_string("disable", sh::string_key(&fresh->disable_, ""),
        "Disable automatic checks",
        "A comma separated list of checks to disable in the collector: disk_io, disk_free, trend. "
        "Please note disabling these will mean part of NSClient++ will no longer function as expected.", true)
    .add_string("collection interval", sh::string_key(&collection_interval, "10s"),
        "Collection interval",
        "How often disk I/O and disk free data is sampled. All rates (IOPS, bytes/sec) and latencies reported by check_disk_io and check_disk_health "
        "are averages over one such interval, so lowering it makes them react faster and follow short spikes more closely, at the cost of more "
        "frequent sampling. Duration, e.g. 10s.", true)
    .add_int("max collection errors", sh::int_key(&fresh->max_collection_errors, 10),
        "Maximum consecutive collection errors",
        "How many consecutive failed fetches disable a collection (disk I/O or disk free) for the rest of the process lifetime. "
        "A single failure is not treated as the source being unavailable, since the collector retries on the next interval and any success resets "
        "the count. Set to 0 to retry forever.", true)
    .add_string("trend interval", sh::string_key(&trend_interval, "5m"),
        "Trend sampling interval",
        "How often a used-space sample is kept per drive for the check_drivesize trend keywords (full_in/rate). Duration, e.g. 5m.", true)
    .add_string("trend retention", sh::string_key(&trend_retention, "7d"),
        "Trend history retention",
        "How much used-space history is kept per drive; bounds the largest useful trend-window. Duration, e.g. 7d.", true)
    ;
  // clang-format on

  bool diagnostics_growth_spots = false;
  std::string growth_spots_interval;
  // clang-format off
  settings.alias().add_key_to_settings("diagnostics")
    .add_bool("growth spots", sh::bool_key(&diagnostics_growth_spots, false),
        "GROWTH SPOTS",
        "Produce the disk.growth_spots diagnostics table: the size of the places that usually fill a disk - the temp directories (TEMP, the "
        "Windows Temp directory; TMPDIR, /tmp and /var/tmp), the log directories (the agent's own, the Windows Logs and event log directories; "
        "/var/log), the page and swap files and, on Windows, the shadow-copy storage in use per volume (which needs an elevated agent). "
        "Directories are walked by a thread of their own, the first time shortly after this is switched on and then every 'growth spots "
        "interval' (a settings reload keeps that schedule): one directory at a time with a pause between them, at background I/O priority, for at most 30 seconds per directory "
        "and 2 minutes per round; a walk that hits a limit reports the size so far and marks the table truncated. Links, junctions and mount "
        "points are not followed and entries that cannot be read are skipped and counted. Kept with a failed check and served on "
        "/api/v2/diagnostics while [/settings/core/failed checks] capture diagnostics is on. Paths and sizes leave the host with it.")
    .add_string("growth spots interval", sh::string_key(&growth_spots_interval, "10m"),
        "GROWTH SPOTS INTERVAL",
        "How often the growth spots are measured while 'growth spots' is on. Duration, at least 10s, e.g. 10m.")
    ;
  // clang-format on

  bool facts_volumes = false;
  // clang-format off
  settings.alias().add_key_to_settings("facts")
    .add_bool(storage_facts::id_volumes, sh::bool_key(&facts_volumes, false),
        "STORAGE VOLUMES FACTS",
        "Collect the `storage.volumes` fact set: one record per volume check_drivesize drive=* would report - its mount point (the record id, the "
        "same value check_drivesize calls `drive`), the device behind it, the filesystem, the drive type, the label and the size. Not the free "
        "space: that is monitoring, and it lives in check_drivesize. Cheap - the same enumeration the check does, re-read every facts round because "
        "volumes come and go - and a remote volume is listed without a size rather than asked for one, so a dead share cannot stall the round. "
        "Nothing is collected while this is off.")
    ;
  // clang-format on

  nscapi::metrics_level::settings_values metrics_levels;
  {
    sh::settings_keys_easy_init keys = settings.alias().add_key_to_settings("metrics");
    keys.add_string("default", sh::string_key(&metrics_levels.default_value, "full"), nscapi::metrics_level::default_key_title(),
                    nscapi::metrics_level::default_key_description());
    for (const nscapi::metrics_level::section_key &section : metrics_sections) {
      keys.add_string(section.key, sh::string_key(&metrics_levels.sections[section.key], ""), section.title,
                      std::string(section.description) + " Empty (the default) inherits 'default'.");
    }
  }

  settings.register_all();
  settings.notify();

  // Which fact sets fetchFacts builds is configuration, so it is re-read on
  // every load, a reload included: the core drops a set a producer stops
  // returning, and that is what turning it off means.
  facts_volumes_.store(facts_volumes);

  // The metrics levels, likewise re-read on every load and swapped whole: the
  // metrics thread keeps whichever policy it took for the rest of its round.
  std::vector<std::string> metrics_errors;
  metrics_levels_.set(nscapi::metrics_level::make_policy(metrics_levels, settings.alias().get_settings_path("metrics"), metrics_errors));
  for (const std::string &e : metrics_errors) NSC_LOG_ERROR(e);

  if (!file_access_.get_config_error().empty()) NSC_LOG_ERROR_STD(file_access_.get_config_error());

  try {
    const long long interval = str::format::stox_as_time_sec<long long>(collection_interval, "s");
    // One second is the floor: it is what the Windows performance counters
    // themselves update at, so a shorter interval only costs queries. The
    // ceiling is what the collector can hold without narrowing: a value past
    // it would wrap to a negative wait, and the collector would spin.
    if (interval < 1) throw std::invalid_argument("must be at least 1 second");
    // Parenthesised so the Windows `max` macro (windows.h, included above)
    // does not eat the call.
    if (interval > (std::numeric_limits<int>::max)()) throw std::invalid_argument("is too large");
    fresh->collection_interval = static_cast<int>(interval);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("Invalid collection interval (using the default 10s): " + std::string(e.what()));
    fresh->collection_interval = 10;
  }

  try {
    fresh->trend_interval = str::format::stox_as_time_sec<long long>(trend_interval, "s");
    fresh->trend_retention = str::format::stox_as_time_sec<long long>(trend_retention, "s");
    if (fresh->trend_interval <= 0 || fresh->trend_retention <= 0) throw std::invalid_argument("must be positive");
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("Invalid trend interval/retention (using defaults 5m/7d): " + std::string(e.what()));
    fresh->trend_interval = 300;
    fresh->trend_retention = 7 * 24 * 3600;
  }
  if (fresh->max_collection_errors < 0) fresh->max_collection_errors = 0;

  // The collector above is stopped and replaced on every load, a reload
  // included, so it has to be started again here or every disk_io, disk_free
  // and trend check reads an empty collector until the service is restarted.
  if (mode != NSCAPI::dontStart) {
    fresh->start();
  }
  if (mode == NSCAPI::normalStart) {
    publish_drives_tag(get_core());
  }

  // The growth-spots walker, like the collector, is stopped and replaced on
  // every load; off means no thread at all and no section.
  const std::shared_ptr<growth_spots::walker> previous_walker = std::atomic_load(&growth_spots_);
  if (previous_walker) previous_walker->stop();
  std::shared_ptr<growth_spots::walker> walker;
  if (diagnostics_growth_spots && mode != NSCAPI::dontStart) {
    walker = std::make_shared<growth_spots::walker>();
    walker->agent_log_dir = get_core()->expand_path("${log-path}");
    try {
      const long long seconds = str::format::stox_as_time_sec<long long>(growth_spots_interval, "s");
      if (seconds < 10) throw std::invalid_argument("must be at least 10 seconds");
      if (seconds > 7 * 24 * 3600) throw std::invalid_argument("must be at most 7 days");
      walker->interval = std::chrono::seconds(seconds);
    } catch (const std::exception &e) {
      NSC_LOG_ERROR("Invalid growth spots interval (using the default 10m): " + std::string(e.what()));
    }
    if (previous_walker) walker->seed(previous_walker->get());
    walker->start();
  }
  std::atomic_store(&growth_spots_, walker);
  return true;
}

void CheckDisk::fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response) {
  if (request.probe() == "host.volumes") {
    // The volumes the `storage` fact set lists: the selection check_drivesize
    // drive=* makes, so every id is a drive the check accepts.
    for (const storage_facts::volume &v : storage_facts::gather()) {
      if (v.id.empty()) continue;
      response.record(v.id)
          .value("device", v.device)
          .value("filesystem", v.filesystem)
          .value("type", v.type)
          .value("label", v.label)
          .value("size_bytes", static_cast<long long>(v.size_bytes));
    }
  }
}

void CheckDisk::fetchDiagnostics(PB::Diagnostics::DiagnosticsMessage *response) {
  // Copies the last round; nothing while the section is off, which is how
  // the core learns it was switched off.
  const std::shared_ptr<growth_spots::walker> walker = std::atomic_load(&growth_spots_);
  if (!walker) return;
  growth_spots::add_section(response, walker->get());
}

void CheckDisk::fetchFacts(const nscapi::facts::request &, nscapi::facts::response &response) {
  if (!facts_volumes_.load()) return;
  // Every round, whatever its reason: unlike what CheckSystem reports, the
  // volume list does change while the process runs (a USB disk, a new mount),
  // and reading it costs what one check_drivesize drive=* costs.
  try {
    storage_facts::publish(storage_facts::gather(), std::time(nullptr), response);
  } catch (const std::exception &e) {
    // Named against the set rather than failing the round: the core keeps the
    // volumes it already holds and reports why they are stale.
    response.error(storage_facts::set_storage, "Failed to enumerate volumes: " + utf8::utf8_from_native(e.what()));
  }
}

bool CheckDisk::unloadModule() {
  const std::shared_ptr<collector_thread> collector = get_collector_ptr();
  if (collector) {
    collector->stop();
  }
  const std::shared_ptr<growth_spots::walker> walker = std::atomic_load(&growth_spots_);
  if (walker) walker->stop();
  return true;
}

void CheckDisk::check_disk_io(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  const std::shared_ptr<collector_thread> collector = get_collector_ptr();
  if (!collector) {
    nscapi::protobuf::functions::set_response_bad(*response, "Collector not started");
    return;
  }
  const std::string unavailable = disk_io_check::unavailable_reason();
  if (!unavailable.empty()) {
    nscapi::protobuf::functions::set_response_bad(*response, unavailable);
    return;
  }
  try {
    disk_io_check::check::check_disk_io(request, response, collector->get_disk_io());
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to get disk I/O data: " + std::string(e.what()));
  }
}

void CheckDisk::check_disk_health(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  const std::shared_ptr<collector_thread> collector = get_collector_ptr();
  if (!collector) {
    nscapi::protobuf::functions::set_response_bad(*response, "Collector not started");
    return;
  }
  try {
    auto data = disk_health_check::join(collector->get_disk_io(), collector->get_disk_free(), disk_device_check::query());
    disk_health_check::check::check_disk_health(request, response, data);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to get disk health data: " + std::string(e.what()));
  }
}

void CheckDisk::check_disk_write(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    check_disk_write_command::check(request, response, file_access_);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to run disk write test: " + std::string(e.what()));
  }
}

void CheckDisk::check_uncpath(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    uncpath_check::check::check_uncpath(request, response);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to check UNC path: " + std::string(e.what()));
  }
}

void CheckDisk::check_storagepool(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    storagepool_check::check::check_storagepool(request, response);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to check storage pool: " + std::string(e.what()));
  }
}

void CheckDisk::check_shadowcopy(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    shadowcopy_check::check::check_shadowcopy(request, response);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to check shadow copies: " + std::string(e.what()));
  }
}

void CheckDisk::check_fsrm_quota(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    fsrm_quota_check::check::check_fsrm_quota(request, response);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to check FSRM quotas: " + std::string(e.what()));
  }
}

void CheckDisk::check_share(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    share_check::check::check_share(request, response);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to check shares: " + std::string(e.what()));
  }
}

void CheckDisk::check_smb_client(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    smb_client_check::check::check_smb_client(request, response);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to check SMB client shares: " + std::string(e.what()));
  }
}

void CheckDisk::check_smart(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    smart_check::check_smart(request, response);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to read SMART data: " + std::string(e.what()));
  }
}

void CheckDisk::fetchMetrics(PB::Metrics::MetricsMessage::Response *response) {
  const std::shared_ptr<collector_thread> collector = get_collector_ptr();
  if (!collector) return;

  using namespace nscapi::metrics;

  // One copy for the whole round: a reload swapping the policy meanwhile
  // takes effect on the next one.
  const std::shared_ptr<const nscapi::metrics_level::policy> levels = metrics_levels_.get();
  if (!levels->publishes_anything()) return;

  PB::Metrics::MetricsBundle *bundle = response->add_bundles();
  bundle->set_key("disk");

  const auto disks = levels->publishes("io") ? collector->get_disk_io() : disk_io_check::disks_type();
  if (!disks.empty()) {
    PB::Metrics::MetricsBundle *section = bundle->add_children();
    section->set_key("io");
    describe(section, "Disk I/O per physical disk, sampled by the background collector");
    for (const disk_io_check::disks_type::value_type &v : disks) {
      v.build_metrics(section);
    }
  }

  const auto drives = levels->publishes("free") ? collector->get_disk_free() : disk_free_check::drives_type();
  if (!drives.empty()) {
    PB::Metrics::MetricsBundle *section = bundle->add_children();
    section->set_key("free");
    describe(section, "Space per mounted volume");
    // Keyed like the disk-free rows themselves, so a direct lookup.
    const collector_thread::change_snapshot changes = collector->get_used_changes();
    for (const disk_free_check::drives_type::value_type &v : drives) {
      const used_history::changes *c = nullptr;
      if (changes) {
        const used_history::change_map::const_iterator it = changes->find(v.name);
        if (it != changes->end()) c = &it->second;
      }
      v.build_metrics(section, c);
    }
    // disk.free.total.*, after every volume so the keys the section had keep
    // their places, and labelled drive="total" like the CPU section's total.
    disk_free_check::disk_free total;
    if (disk_free_check::metrics_total(drives, total)) total.build_metrics(section);
  }

  // The disk-I/O section needs no total of its own: the collector already
  // reports a `_Total` row, which is what its summary keeps.
  nscapi::metrics_level::apply(*levels, bundle, metrics_summarisable);
}

void CheckDisk::checkDriveSize(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
#ifndef WIN32
  // Deprecated legacy command. Its argument-shim path is not supported on this
  // platform; the modern check_drivesize covers all of its functionality.
  return nscapi::protobuf::functions::set_response_bad(*response,
                                                       "checkDriveSize is a deprecated legacy command and is not supported on this platform; use "
                                                       "check_drivesize instead.");
#endif
  boost::program_options::options_description desc;

  std::vector<std::string> times;
  std::vector<std::string> types;
  std::string perf_unit;
  nscapi::program_options::add_help(desc);
  // clang-format off
  desc.add_options()
    ("CheckAll", po::value<std::string>()->implicit_value("true"), "Checks all drives.")
    ("CheckAllOthers", po::value<std::string>()->implicit_value("true"), "Checks all drives turns the drive option into an exclude option.")
    ("Drive", po::value<std::vector<std::string>>(&times), "The drives to check")
    ("FilterType", po::value<std::vector<std::string>>(&types), "The type of drives to check fixed, remote, cdrom, ramdisk, removable")
    ("perf-unit", po::value<std::string>(&perf_unit), "Force performance data to use a given unit prevents scaling which can cause problems over time in some graphing solutions.")
    ;
  // clang-format on
  compat::addShowAll(desc);
  compat::addAllNumeric(desc);
  compat::addAllNumeric(desc, "Free");
  compat::addAllNumeric(desc, "Used");

  boost::program_options::variables_map vm;
  std::vector<std::string> extra;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response, true, extra)) return;
  std::string warn, crit;

  request.clear_arguments();
  compat::matchFirstNumeric(vm, "used", "free", warn, crit);
  compat::matchFirstNumeric(vm, "used", "used", warn, crit, "Used");
  compat::matchFirstNumeric(vm, "free", "free", warn, crit, "Free");
  compat::inline_addarg(request, warn);
  compat::inline_addarg(request, crit);
  if (vm.count("CheckAll")) request.add_arguments("drive=*");
  bool exclude = false;
  if (vm.count("CheckAllOthers")) {
    request.add_arguments("drive=*");
    exclude = true;
  }
  if (!perf_unit.empty()) request.add_arguments("perf-config=free(unit:" + perf_unit + ")used(unit:" + perf_unit + ")");
  request.add_arguments("detail-syntax=%(drive_or_id) Total: %(size) - Used: %(used) (%(used_pct)%) - Free: %(free) (%(free_pct)%)");
  compat::matchShowAll(vm, request);
  std::string keyword = exclude ? "exclude=" : "drive=";
  for (const std::string &t : times) {
    request.add_arguments(keyword + t);
  }
  for (const std::string &t : extra) {
    request.add_arguments(keyword + t);
  }

  if (!types.empty()) {
    std::string type_list = "";
    for (const std::string &s : types) {
      if (!type_list.empty()) type_list += ", ";
      type_list += "'" + s + "'";
    }
    request.add_arguments("filter=type in (" + type_list + ")");
  }
  compat::log_args(request);
  const std::shared_ptr<collector_thread> collector = get_collector_ptr();
  const collector_thread::trend_snapshot trends = collector ? collector->get_drive_trends() : collector_thread::trend_snapshot();
  const collector_thread::change_snapshot changes = collector ? collector->get_used_changes() : collector_thread::change_snapshot();
  check_drive::check(request, response, deref_trends(trends), deref_changes(changes));
}

void CheckDisk::check_drivesize(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  const std::shared_ptr<collector_thread> collector = get_collector_ptr();
  const collector_thread::trend_snapshot trends = collector ? collector->get_drive_trends() : collector_thread::trend_snapshot();
  const collector_thread::change_snapshot changes = collector ? collector->get_used_changes() : collector_thread::change_snapshot();
  check_drive::check(request, response, deref_trends(trends), deref_changes(changes));
}

void CheckDisk::checkFiles(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
#ifndef WIN32
  // Deprecated legacy command. Its argument-shim path is not supported on this
  // platform; the modern check_files covers all of its functionality.
  return nscapi::protobuf::functions::set_response_bad(
      *response, "checkFiles is a deprecated legacy command and is not supported on this platform; use check_files instead.");
#endif
  boost::program_options::options_description desc;

  std::vector<std::string> times;
  std::vector<std::string> types;
  std::string syntax = "${filename}";
  std::string master_syntax = "${list}";
  std::string path;
  std::string pattern;
  std::string filter;
  std::string warn2;
  std::string crit2;
  bool debug = false;
  int maxDepth = 0;
  nscapi::program_options::add_help(desc);
  // clang-format off
  desc.add_options()
    ("syntax", po::value<std::string>(&syntax), "Syntax for individual items (detail-syntax).")
    ("master-syntax", po::value<std::string>(&master_syntax), "Syntax for top syntax (top-syntax).")
    ("path", po::value<std::string>(&path), "The file or path to check")
    ("pattern", po::value<std::string>(&pattern), "Deprecated and ignored")
    ("alias", po::value<std::string>(), "Deprecated and ignored")
    ("debug", po::value<bool>(&debug)->implicit_value(true)->default_value(false), "Debug")
    ("max-dir-depth", po::value<int>(&maxDepth), "The maximum level to recurse")
    ("filter", po::value<std::string>(&filter), "The filter to use when including files in the check")
    ("warn", po::value<std::string>(&warn2), "Deprecated and ignored")
    ("crit", po::value<std::string>(&crit2), "Deprecated and ignored")
    ;
  // clang-format on
  compat::addAllNumeric(desc);

  boost::program_options::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;
  std::string warn, crit;

  request.clear_arguments();
  compat::matchFirstNumeric(vm, "count", "count", warn, crit);
  if (!warn.empty() && !warn2.empty()) {
    NSC_LOG_ERROR("Duplicate warnings not supported.");
  } else if (!warn2.empty()) {
    boost::replace_all(warn2, ":", " ");
    warn = "warn=count " + warn2;
  }
  if (!crit.empty() && !crit2.empty()) {
    NSC_LOG_ERROR("Duplicate warnings not supported.");
  } else if (!crit2.empty()) {
    boost::replace_all(crit2, ":", " ");
    crit = "crit=count " + crit2;
  }
  compat::inline_addarg(request, warn);
  compat::inline_addarg(request, crit);
  compat::inline_addarg(request, "filter=", filter);
  compat::inline_addarg(request, "pattern=", pattern);

  boost::replace_all(syntax, "%filename%", "%(filename)");
  boost::replace_all(syntax, "%size%", "%(size)");
  boost::replace_all(syntax, "%write%", "%(written)");
  compat::inline_addarg(request, "detail-syntax=", syntax);

  boost::replace_all(master_syntax, "%list%", "%(list)");
  boost::replace_all(master_syntax, "%count%", "%(count)");
  boost::replace_all(master_syntax, "%total%", "%(total)");
  compat::inline_addarg(request, "top-syntax=", master_syntax);
  compat::inline_addarg(request, "path=", path);
  if (debug) request.add_arguments("debug");
  if (maxDepth > 0) request.add_arguments("max-depth=" + str::xtos(maxDepth));
  // Legacy CheckFiles historically returned OK for "0 matching files" when
  // the user only supplied MaxWarn/MaxCrit thresholds (i.e. an empty result
  // set was simply "below the warning threshold"). Modern check_files now
  // defaults empty-state to "unknown", which surfaces in legacy callers as
  // a spurious UNKNOWN status (issue #717). Preserve the legacy behaviour
  // by defaulting empty-state to ok for this shim.
  request.add_arguments("empty-state=ok");
  compat::log_args(request);
  check_files(request, response);
}

void CheckDisk::check_files(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_files_command::check(request, response, file_access_);
}

void CheckDisk::check_single_file(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_single_file_command::check(request, response, file_access_);
}

void CheckDisk::check_mount(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_mount_command::check(request, response);
}

void CheckDisk::check_largest_files(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_largest_files_command::check(request, response, file_access_);
}
