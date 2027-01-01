// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckSystem.h"

#include <win/sysinfo/sysinfo.h>

#include <boost/algorithm/string.hpp>
#include <boost/assign/list_of.hpp>
#include <boost/json.hpp>
#include <boost/program_options.hpp>
#include <compat.hpp>
#include <facts/host_facts.hpp>
#include <facts/network_facts.hpp>
#include <facts/service_facts.hpp>
#include <discovery/presence.hpp>
#include <facts/software_facts.hpp>
#include <atomic>
#include <map>
#include <memory>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/settings/helper.hpp>
#include <nsclient/nsclient_exception.hpp>
#include <nscp_time.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <set>
#include <time_windows.hpp>
#include <utility>
#include <vector>
#include <win/com_helpers.hpp>
#include <win/pdh/pdh_enumerations.hpp>
#include <win/services.hpp>
#include <win/sysinfo/win_sysinfo.hpp>

#include "check_battery.hpp"
#include "cpu_reader.hpp"
#include "disable_list.hpp"
#include "check_cpu_frequency.hpp"
#include "check_gpu.hpp"
#include "check_hardware.hpp"
#include "check_hostname.hpp"
#include "check_installed_software.hpp"
#include "check_kernel_memory.hpp"
#include "check_kernel_stats.hpp"
#include "check_load.hpp"
#include "check_memory.hpp"
#include "check_os_updates.hpp"
#include "check_patch_age.hpp"
#include "check_pending_reboot.hpp"
#include "check_printjobs.hpp"
#include "check_printqueue.hpp"
#include "check_process.hpp"
#include "check_process_history.hpp"
#include "check_registry.hpp"
#include "check_sensors.hpp"
#include "check_service.h"
#include "check_swap_io.hpp"
#include "check_temperature.hpp"
#include "check_vmware_guest.hpp"
#include "check_w32time.hpp"
#include "counter_filter.hpp"
#include "filter.hpp"
#include "module.hpp"
#include "system_facts.hpp"
#include "tick_count.h"

namespace sh = nscapi::settings_helper;
namespace po = boost::program_options;
namespace json = boost::json;

std::pair<bool, std::string> validate_counter(std::string counter) {
  PDH::PDHQuery pdh;
  PDH::pdh_instance instance;
  try {
    std::size_t pos = counter.find("($INSTANCE$)");
    if (pos != std::string::npos) {
      std::string c = counter;
      str::utils::replace(c, "$INSTANCE$", "*");
      std::string err;
      bool no_instances = false;
      bool status = true;
      const std::list<std::string> expanded = PDH::Enumerations::expand_wild_card_path(c, err, no_instances);
      // Nothing behind the wildcard. Say so: an object with no instances at
      // the moment is a valid counter, an unexpandable path is not.
      if (expanded.empty() && no_instances) return std::make_pair(true, "ok (no instances)");
      if (expanded.empty() && !err.empty()) return std::make_pair(false, "query failed: " + err);
      for (const std::string &s : expanded) {
        std::string::size_type pos1 = s.find('(');
        std::string tag = s;
        if (pos1 != std::string::npos) {
          std::string::size_type pos2 = s.find(')', pos1);
          if (pos2 != std::string::npos) tag = s.substr(pos1 + 1, pos2 - pos1 - 1);
        }
        std::pair<bool, std::string> ret = validate_counter(s);
        status &= ret.first;
        if (!err.empty()) err += ", ";
        err += tag + "=" + ret.second;
      }
      return std::make_pair(status, err);
    }
    instance = PDH::factory::create(counter);
    pdh.addCounter(instance);
    pdh.open();
    pdh.gatherData();
    pdh.close();
    return std::make_pair(true, "ok(" + str::xtos(instance->get_value()) + ")");
  } catch (const PDH::pdh_exception &e) {
    try {
      pdh.gatherData();
      pdh.close();
      return std::make_pair(true, "ok-rate(" + str::xtos(instance->get_value()) + ")");
    } catch (const std::exception &) {
      std::pair<bool, std::string> p(false, "query failed: EXCEPTION" + e.reason());
      return p;
    }
  } catch (const std::exception &e) {
    std::pair<bool, std::string> p(false, "query failed: EXCEPTION" + utf8::utf8_from_native(e.what()));
    return p;
  }
}

void load_counters(std::map<std::string, std::string> &counters, sh::settings_registry &settings) {
  // clang-format off
  settings.alias().add_path_to_settings()
    ("counters", sh::string_map_path(&counters),
      "PDH COUNTERS", "Define various PDH counters to check.",
      "COUNTER", "For more configuration options add a dedicated section")
    ;
  // clang-format on

  settings.register_all();
  settings.notify();
  settings.clear();

  std::string path = settings.alias().get_settings_path("counters");
}

/**
 * New version of the load call.
 * Start the background collector thread and let it run until unloadModule() is called.
 * @return true
 */
namespace {
// Publish one tag per configured [/settings/system/windows/service-tags]
// entry (service name -> tag name): `<tag>=enabled` when the service exists
// AND is running, otherwise the tag is removed. Lets operators surface "what
// runs here" facts (e.g. MSSQLSERVER=sql-server) that fleet group selectors
// and the web UI can use.
void publish_service_tags(const nscapi::core_wrapper *core, const std::map<std::string, std::string> &service_tags) {
  for (const auto &entry : service_tags) {
    const std::string &service = entry.first;
    const std::string &tag = entry.second;
    if (service.empty() || tag.empty()) continue;
    bool running = false;
    try {
      const win_list_services::service_info info = win_list_services::get_service_info("", service);
      running = info.state == SERVICE_RUNNING;
    } catch (const nsclient::nsclient_exception &) {
      // Service does not exist: treated the same as not running.
    } catch (const std::exception &) {
    }
    // An empty value removes the tag, so a stopped/removed service clears
    // its tag on the next (re)load rather than lingering forever.
    core->set_tag(tag, running ? "enabled" : "");
  }
}

// Publish `sqlserver=detected` as a host tag when SQL Server instances are
// registered on this machine. Consumers (the web UI, fleet group selectors
// like `sqlserver = "detected"`) use this to know what runs on the host
// without probing it. Registry-based so stopped instances still count.
void detect_sql_server_tag(const nscapi::core_wrapper *core) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Microsoft SQL Server\\Instance Names\\SQL", 0, KEY_READ | KEY_WOW64_64KEY, &key) !=
      ERROR_SUCCESS) {
    return;
  }
  DWORD values = 0;
  const bool detected =
      RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &values, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS && values > 0;
  RegCloseKey(key);
  if (detected) {
    core->set_tag("sqlserver", "detected");
  }
}

// One key per child bundle fetchMetrics publishes under `system`, named after
// the bundle ([/settings/system/windows/metrics]).
// clang-format off
const nscapi::metrics_level::section_key metrics_sections[] = {
  {"mem", "MEMORY METRICS",
   "Level for system.mem, commit charge, virtual address space, page file and physical memory. It has no per-instance samples, so summary is "
   "the same as full."},
  {"cpu", "CPU METRICS",
   "Level for system.cpu, CPU time over the last 5 minutes per core and in total. summary keeps the total row (system.cpu.total.*) and drops "
   "the per-core rows."},
  {"pressure", "PRESSURE METRICS",
   "Level for system.pressure, the processor queue length and page faults per second. It has no per-instance samples, so summary is the same "
   "as full."},
  {"uptime", "UPTIME METRICS",
   "Level for system.uptime, time since boot. It has no per-instance samples, so summary is the same as full."},
  {"metrics", "PERFORMANCE COUNTER METRICS",
   "Level for system.metrics, the performance counters the agent samples (one sample per instance of a wildcard counter) and the handle, "
   "thread and process counts. The instances of a counter are whatever the counter defines, so there is no aggregate to keep and summary is "
   "the same as full."},
  {"network", "NETWORK METRICS",
   "Level for system.network, traffic per adapter plus system.network.total.*: the nine per-second rates (bytes and packets received and sent, "
   "errors, discards) added up over the physical adapters that have counters, each counted once. A loopback adapter is left out, and so is a NIC "
   "team's own adapter and any counter row Windows reports under a name no physical adapter has, since those repeat bytes the team's members "
   "and the listed adapters already counted. A virtual switch adapter Windows lists as physical (Hyper-V vEthernet) is still added. "
   "The total is published at full and at summary; summary keeps only it and drops the per-adapter rows. It is left out when no physical "
   "adapter has counters, and when an adapter is itself named total."},
  {"temperature", "TEMPERATURE METRICS",
   "Level for system.temperature, the temperature of each thermal zone. There is no aggregate to keep, so summary is the same as full."},
  {"cpu_frequency", "CPU FREQUENCY METRICS",
   "Level for system.cpu_frequency, the clock frequency of each processor. There is no aggregate to keep, so summary is the same as full."},
  {"battery", "BATTERY METRICS",
   "Level for system.battery, the state of each battery. There is no aggregate to keep, so summary is the same as full."},
  {"os_updates", "OS UPDATES METRICS",
   "Level for system.os_updates, the number of updates available by classification. It has no per-instance samples, so summary is the same as "
   "full."},
  {"process_history", "PROCESS HISTORY METRICS",
   "Level for system.process_history (published only while 'process history' is on). summary keeps the count, running and unique_processes "
   "totals and drops the per-executable rows."},
  {"realtime", "REAL-TIME FILTER METRICS",
   "Level for system.realtime, how often each configured real-time filter has matched or failed. There is no aggregate to keep, so summary is "
   "the same as full."},
};
// clang-format on

// The sections whose summary drops per-instance samples. Every other section
// has no aggregate to fall back on, and summary publishes it in full.
const std::set<std::string> metrics_summarisable = {"cpu", "network", "process_history"};

// The number of active processor groups. Looked up at runtime because
// GetActiveProcessorGroupCount does not exist before Windows 7, and the
// legacy-xp build still has to load there (where the answer is always one).
unsigned long active_processor_groups() {
  typedef WORD(WINAPI * group_count_fn)();
  const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
  if (kernel == nullptr) return 1;
  const auto fn = reinterpret_cast<group_count_fn>(GetProcAddress(kernel, "GetActiveProcessorGroupCount"));
  if (fn == nullptr) return 1;
  const WORD groups = fn();
  return groups == 0 ? 1 : groups;
}
}  // namespace

bool CheckSystem::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode) {
  if (mode == NSCAPI::normalStart) {
    win_list_services::init();
    detect_sql_server_tag(get_core());
  }
  std::map<std::string, std::string> service_tags;
  bool facts_os = false;
  bool facts_hardware = false;
  bool facts_network_interfaces = false;
  bool facts_software_installed = false;
  bool facts_services_installed = false;
  sensors_check::web_config sensors_web;
  // A reload replaces the collector: stop the running one first so its
  // threads are joined before the checks start reading the new instance.
  // Publish the replacement atomically and configure it through the local
  // copy: a check running right now holds its own reference to whichever
  // instance it read, so the old one dies when that check returns rather than
  // under it (the member is read by every check thread, see get_collector()).
  if (const std::shared_ptr<pdh_thread> previous = std::atomic_load(&collector_)) previous->stop();
  const std::shared_ptr<pdh_thread> fresh = std::make_shared<pdh_thread>(get_core(), get_id());
  std::atomic_store(&collector_, fresh);
  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
  settings.set_alias("system", alias, "windows");
  pdh_checker.counters_.set_path(settings.alias().get_settings_path("counters"));
  // A reload calls loadModuleEx again on the live module and the predefined
  // entries are appended, so drop them; the modes and allow lists are
  // replaced by their callbacks and stay in force meanwhile.
  pdh_checker.counter_access_.reset();
  registry_access_.reset();

  fresh->set_path(settings.alias().get_settings_path("real-time/memory"), settings.alias().get_settings_path("real-time/cpu"),
                  settings.alias().get_settings_path("real-time/process"), settings.alias().get_settings_path("real-time/checks"));

  // clang-format off
  settings.alias().add_path_to_settings()
    ("Windows system", "Section for system checks and system settings")

    ("counters", sh::fun_values_path([this] (auto key, auto value) { this->add_counter(key, value); }),
        "PDH Counters", "Add counters to check",
        "COUNTER", "For more configuration options add a dedicated section")

    ("registry", sh::fun_values_path([this] (auto key, auto value) { registry_access_.add_predefined(key, value); }),
        "PREDEFINED REGISTRY KEYS", "Registry keys the registry checks may use by name, as <name> = <key>.\n"
        "A name defined here can be used as key=<name> in any access mode, and is the only thing accepted when "
        "'registry access' is set to predefined.")

    ("real-time/memory", sh::fun_values_path([this, fresh] (auto key, auto value) { fresh->add_realtime_mem_filter(nscapi::settings_proxy::create(get_id(), get_core()), key, value); }),
        "Realtime memory filters", "A set of filters to use in real-time mode",
        "FILTER", "For more configuration options add a dedicated section")

    ("real-time/cpu", sh::fun_values_path([this, fresh] (auto key, auto value) { fresh->add_realtime_cpu_filter(nscapi::settings_proxy::create(get_id(), get_core()), key, value); }),
        "Realtime cpu filters", "A set of filters to use in real-time mode",
        "FILTER", "For more configuration options add a dedicated section")

    ("real-time/process", sh::fun_values_path([this, fresh] (auto key, auto value) { fresh->add_realtime_proc_filter(nscapi::settings_proxy::create(get_id(), get_core()), key, value); }),
        "Realtime process filters", "A set of filters to use in real-time mode",
        "FILTER", "For more configuration options add a dedicated section")

    ("real-time/checks", sh::fun_values_path([this, fresh] (auto key, auto value) { fresh->add_realtime_legacy_filter(nscapi::settings_proxy::create(get_id(), get_core()), key, value); }),
        "Legacy generic filters", "A set of filters to use in real-time mode",
        "FILTER", "For more configuration options add a dedicated section")

    ("service-tags", sh::string_map_path(&service_tags),
        "Service tags", "Windows services to surface as host tags: each key is a service name and each value the tag to publish. When the service exists and is running the tag is published as <tag>=enabled (removed otherwise). Example: MSSQLSERVER=sql-server",
        "SERVICE", "The tag to publish when this service is running")
    ;

  settings.alias().add_key_to_settings("facts")
  .add_bool("os", sh::bool_key(&facts_os, false),
        "OS FACTS",
        "Collect the `os` fact set: the OS family, product name and kernel version, the CPU architecture, whether the host is virtualized, the DNS "
        "domain it is in and the time zone. Cheap - every value is read from the cached version info, GetNativeSystemInfo, CPUID, GetComputerNameEx and GetTimeZoneInformation, and nothing is "
        "collected while this is off.")

  .add_bool("hardware", sh::bool_key(&facts_hardware, false),
        "HARDWARE FACTS",
        "Collect the `hardware` fact set: the system manufacturer and model as the firmware reports them, the number of logical processors and the "
        "installed memory in whole GB, and the SMBIOS system UUID (`smbios_uuid`), the key that joins this host to its virtual machine record on "
        "a hypervisor. Cheap - the vendor and model come from the SMBIOS strings the kernel publishes under "
        "HKLM\\HARDWARE\\DESCRIPTION\\System\\BIOS and the UUID from the raw SMBIOS table (GetSystemFirmwareTable), not from WMI.")

  .add_bool(network_facts::id_interfaces, sh::bool_key(&facts_network_interfaces, false),
        "NETWORK INTERFACES FACTS",
        "Collect the `network.interfaces` fact set: one record per network adapter except the loopback - its description (the record id, the same "
        "value check_network calls `name`), the connection name (`Ethernet`, `Wi-Fi`), the hardware address, the link state, the negotiated speed and "
        "the IPv4 and IPv6 addresses on it. No traffic counters: those are monitoring, and live in check_network. Cheap - one GetAdaptersAddresses "
        "call, no WMI - and re-read every facts round, because addresses change with a DHCP lease.")

  .add_bool(service_facts::id_installed, sh::bool_key(&facts_services_installed, false),
      "INSTALLED SERVICES FACTS",
      "Collect services.installed: every local Windows service, including stopped and disabled services, with its name, display name and "
      "startup type (the check_service vocabulary). No state, process IDs, accounts or command lines. Read every facts round except startup; "
      "failures retain the previous inventory. Limited to 2500 records with a truncation error.")

  .add_bool(software_facts::id_installed, sh::bool_key(&facts_software_installed, false),
        "INSTALLED SOFTWARE FACTS",
        "Collect the `software.installed` fact set: one record per installed program - its name (the record id, the same value "
        "check_installed_software calls `name`), version, publisher, architecture, install date and size. The source is the registry's Uninstall "
        "hives (the 64-bit and 32-bit machine views and every loaded per-user hive), exactly as check_installed_software reads them, never "
        "Win32_Product. Entries hidden from Programs and Features (SystemComponent) are left out. The largest set there is: a few hundred records on "
        "a typical host, and the list is truncated (with an error saying so) past the point where it would not fit the facts document.")
  ;

  settings.alias().add_key_to_settings("diagnostics")
  .add_bool("processes", sh::bool_key(&fresh->diagnostics_processes, false),
        "PROCESS TABLES",
        "Produce the processes.top_cpu and processes.top_memory diagnostics tables: the processes using the most CPU over the last second and "
        "the ones with the largest working set, with their name, pid, CPU share, working set and private bytes - never their command line. "
        "Kept with a failed check and served on /api/v2/diagnostics while [/settings/core/failed checks] capture diagnostics is on. Turns on "
        "the collector's per-process CPU sampling ('process cpu'), which it needs: one extra process-table query a second.")
  .add_bool("services", sh::bool_key(&fresh->diagnostics_services, false),
        "SERVICES IN TROUBLE",
        "Produce the services.problems diagnostics table: the services that are not where they should be - what check_service flags by default "
        "(an automatic service that is not running, unless it is delayed, trigger-started, still starting or stopped cleanly), and any service "
        "that stopped "
        "with an error - with their state, exit code, executable (never its arguments), account and when their process started. Read from the "
        "service control manager every 30 seconds by the collector, opening only the services whose status already looks wrong. Kept with a "
        "failed check and served on /api/v2/diagnostics while [/settings/core/failed checks] capture diagnostics is on. The service events "
        "(services.events) come from CheckEventLog: [/settings/eventlog/diagnostics] services.")
  ;

  settings.alias().add_key_to_settings("sensors")
  .add_string("web server url", sh::string_key(&sensors_web.url, "http://127.0.0.1:8085/data.json"),
        "LIBREHARDWAREMONITOR WEB SERVER",
        "The address of the data.json that LibreHardwareMonitor's remote web server serves. Current LibreHardwareMonitor releases have no WMI provider, "
        "so this is how check_sensors reads them: switch the web server on in LibreHardwareMonitor (Options, Remote Web Server, Run) and it listens "
        "where the default points. It is asked only when LibreHardwareMonitor's WMI provider publishes no sensors. Plain http only. Set it to empty to "
        "never ask the web server. A user and password do not go in the address (http://user:password@host is refused): use the two keys below.\n"
        "The readings are whatever answers at this address: while LibreHardwareMonitor is not running, any local user can listen on its port, answer "
        "with readings of their own and be sent the user and password below, when those are set. Set it to empty on a host where that matters and "
        "the helper is not used.")
  .add_string("web server user", sh::string_key(&sensors_web.user, ""),
        "LIBREHARDWAREMONITOR WEB SERVER USER",
        "The user name, when LibreHardwareMonitor's web server is set to require authentication (HTTP Basic).")
  .add_password("web server password", sh::string_key(&sensors_web.password, ""),
        "LIBREHARDWAREMONITOR WEB SERVER PASSWORD",
        "The password, when LibreHardwareMonitor's web server is set to require authentication. It is sent unencrypted to whatever answers at the url, "
        "which is the reason to keep the url on the loopback interface.")
  ;

  settings.alias().add_key_to_settings()
  .add_string("counter access", sh::string_fun_key([this](const auto& value) { pdh_checker.counter_access_.set_mode(value); }, "any"),
        "COUNTER ACCESS MODE",
        "Which performance counters a caller may ask check_pdh (check_counter) to read: any (the default - any counter path the caller names, which is how "
        "every earlier release behaved), allowed (only paths matching 'allowed counters') or predefined (only the counters configured in the "
        "[/settings/system/windows/counters] section).\n"
        "PDH exposes every performance object on the machine, so on a host where callers may pass arguments (NRPE with 'allow arguments', or the REST API) "
        "this decides how much of it a check can read. Counters configured in the counters section are always available by name, whatever the mode. See the "
        "'Restricting what a check may read' section of the documentation.")

  .add_string("allowed counters", sh::string_fun_key([this](const auto& value) { pdh_checker.counter_access_.set_allow_list(value); }, ""),
        "ALLOWED COUNTERS",
        "Comma separated list of counter paths check_pdh may read when 'counter access' is set to allowed. Entries may contain * and ?, for example "
        "\\Processor(*)\\*, \\Memory\\*.\n"
        "The pattern is matched against the counter path exactly as the caller wrote it, so include both the localized and English spellings if your hosts "
        "differ. It has no effect in the default any mode.")

  .add_string("registry access", sh::string_fun_key([this](const auto& value) { registry_access_.set_mode(value); }, "any"),
        "REGISTRY ACCESS MODE",
        "Which registry keys a caller may ask check_registry_key and check_registry_value to read: any (the default - any key the caller names, which is "
        "how every earlier release behaved), allowed (only keys at or below an entry in 'allowed registry keys') or predefined (only names defined in the "
        "[/settings/system/windows/registry] section).\n"
        "check_registry_value returns the value data itself, with binary values rendered as hex, and will walk a whole subtree when 'recursive' is set, so "
        "on a host where callers may pass arguments (NRPE with 'allow arguments', or the REST API) this decides how much of the registry a check can read. "
        "While this is not 'any' the 'computer' argument is also refused, so only the local registry is reachable. See the 'Restricting what a check may "
        "read' section of the documentation.")

  .add_string("allowed registry keys", sh::string_fun_key([this](const auto& value) { registry_access_.set_allow_list(value); }, ""),
        "ALLOWED REGISTRY KEYS",
        "Comma separated list of registry keys check_registry_key and check_registry_value may read when 'registry access' is set to allowed.\n"
        "An entry allows that key and everything below it, for example HKLM\\SOFTWARE\\MyApp. The match is on whole key names, so that entry does not "
        "also allow HKLM\\SOFTWARE\\MyAppOther. An entry containing * or ? is matched as a wildcard against the whole key instead. Both hive spellings "
        "(HKLM and HKEY_LOCAL_MACHINE) mean the same thing on either side of the comparison.")

  .add_string("default buffer length", sh::string_key(&fresh->default_buffer_size, "1h"),
        "Default buffer time", "Used to define the default size of range buffer checks (ie. CPU).")
  .add_string("subsystem", sh::string_key(&fresh->subsystem, "default"),
    "PDH subsystem", "Set which pdh subsystem to use.\nCurrently default and thread-safe are supported where thread-safe is slower but required if you have some problematic counters.", true)

    .add_bool("fetch core loads", sh::bool_key(&fresh->read_core_load, true),
        "Fetch core load", "Set to false to read only the total CPU load and skip the per-core values (check_cpu then has no core rows). The total is read the same way either way, so this does not change how close the figures are to Task Manager; to match Task Manager, enable 'use pdh for cpu'.", true)

    .add_bool("use pdh for cpu", sh::bool_key(&fresh->use_pdh_for_cpu, false),
      "Use PDH to fetch CPU load", "Read CPU load from the PDH counters (Processor Information) instead of the native reader. PDH figures are closer to Task Manager, but a counter can be missing or broken on some hosts, and warmup-state is not supported. On a host with more than 64 logical CPUs (more than one processor group) PDH is used whatever this key says, because the native reader only sees one group.", true)

    .add_bool("process history", sh::bool_key(&fresh->process_history_enabled, false),
      "Track process history", "Enable tracking of process history for use with check_process_history and check_process_history_new commands.")

    .add_bool("process cpu", sh::bool_key(&fresh->process_cpu_enabled, false),
      "Sample per-process CPU", "Sample per-process CPU usage once a second in the background so that 'check_process delta=true' can report CPU% without stalling the check for a second. Off by default (adds one system-process-table query per second); required for the delta=true CPU fields.")

    .add_string("disable", sh::string_key(&fresh->disable_, ""),
        "Disable automatic checks", "A comma separated list of checks to disable in the collector: battery,cpu,handles,load,network,temperature,cpu_frequency,os_updates,metrics,pdh. Please note disabling these will mean part of NSClient++ will no longer function as expected.", true)
    ;

  // Cache the configured timezone (issue #365). The value is owned by the
  // module and resolved at load; it is not persisted in the settings core.
  // Mirrors the pattern used by WEBServer/NRPEServer for "allowed hosts".
  settings.alias()
      .add_parent("/settings/default")
      .add_key_to_settings()
      .add_string("timezone", sh::string_key(&timezone_, "local"),
          "Timezone", "Timezone used to render dates such as boot time. Accepts 'local' (default), 'utc', or any POSIX TZ string parseable by Boost.Date_time (e.g. 'MST-07' or 'EST-05EDT,M3.2.0,M11.1.0').", true);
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

  if (!pdh_checker.counter_access_.get_config_error().empty()) NSC_LOG_ERROR_STD(pdh_checker.counter_access_.get_config_error());
  if (!registry_access_.get_config_error().empty()) NSC_LOG_ERROR_STD(registry_access_.get_config_error());

  // A section switched on turns on what it needs: the process tables are
  // read off the per-process CPU sample, so that sampling is on with them.
  if (fresh->diagnostics_processes) fresh->process_cpu_enabled = true;

  fresh->ensure_default(nscapi::settings_proxy::create(get_id(), get_core()));
  fresh->add_samples(nscapi::settings_proxy::create(get_id(), get_core()));
  pdh_checker.counters_.add_samples(nscapi::settings_proxy::create(get_id(), get_core()));

  if (!pdh_checker.counters_.has_object("disk_queue_length")) add_counter("disk_queue_length", "\\PhysicalDisk($INSTANCE$)\\% Disk Time");
  if (!pdh_checker.counters_.has_object("memory_pages_sec")) add_counter("memory_pages_sec", "\\Memory\\Pages/sec");
  const std::set<std::string> disabled = disable_list::parse(fresh->disable_);
  const cpu_reader::choice cpu_choice =
      cpu_reader::choose(active_processor_groups(), fresh->use_pdh_for_cpu, disabled.count("pdh") > 0, disabled.count("cpu") > 0);
  fresh->use_pdh_for_cpu = cpu_choice.use_pdh;
  fresh->pdh_cpu_reason = cpu_choice.reason;
  if (!cpu_choice.reason.empty() || !cpu_choice.warning.empty()) {
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
      if (!cpu_choice.warning.empty()) {
        NSC_LOG_ERROR("check_cpu: " + cpu_choice.warning);
      } else {
        NSC_LOG_MESSAGE("check_cpu: " + cpu_choice.reason);
      }
    }
  }
  if (fresh->use_pdh_for_cpu) {
    if (!pdh_checker.counters_.has_object("cpu_total")) add_rrd_counter("cpu_total", "\\Processor Information($INSTANCE$)\\% Processor Utility");
    if (!pdh_checker.counters_.has_object("cpu_kernel")) add_rrd_counter("cpu_kernel", "\\Processor Information($INSTANCE$)\\% Privileged Utility");
  }

  // Which fact sets fetchFacts builds is configuration, so it is re-read on
  // every load, a reload included - turning a set off has to take effect
  // without a restart, and the core drops a set a producer stops returning.
  facts_os_.store(facts_os);
  facts_hardware_.store(facts_hardware);
  facts_network_interfaces_.store(facts_network_interfaces);
  facts_software_installed_.store(facts_software_installed);
  facts_services_installed_.store(facts_services_installed);

  // Where check_sensors finds LibreHardwareMonitor's web server, swapped whole
  // like the collector: a check running now keeps the copy it took.
  std::atomic_store(&sensors_web_, std::shared_ptr<const sensors_check::web_config>(std::make_shared<sensors_check::web_config>(sensors_web)));

  // The metrics levels, likewise re-read on every load and swapped whole: the
  // metrics thread keeps whichever policy it took for the rest of its round.
  std::vector<std::string> metrics_errors;
  metrics_levels_.set(nscapi::metrics_level::make_policy(metrics_levels, settings.alias().get_settings_path("metrics"), metrics_errors));
  for (const std::string &e : metrics_errors) NSC_LOG_ERROR(e);

  if (mode == NSCAPI::normalStart) {
    // The selector tags, on the other hand, describe the machine rather than
    // its configuration: gathered once at start, because nothing they read
    // can change without the host restarting anyway.
    // The tags are the same gather, and seeding the cache here means the
    // first facts round has a snapshot to report rather than collecting
    // again a moment later.
    host_facts::publish_tags(get_core(), facts_cache_.get("startup", []() { return system_facts::gather(); }).values);
    publish_service_tags(get_core(), service_tags);
  }

  // The collector above is stopped and replaced on every load, a reload
  // included, so its counters have to be registered and it has to be started
  // again here. Leaving this under normalStart left a reload with a fresh
  // collector that held no counters and was never started, so check_cpu,
  // check_memory and check_network read nothing until the service restarted.
  if (mode != NSCAPI::dontStart) {
    for (const check_pdh::counter_config_handler::object_instance object : pdh_checker.counters_.get_object_list()) {
      try {
        PDH::pdh_object counter;
        counter.alias = object->get_alias();
        counter.path = object->counter;
        counter.help = object->help;
        counter.unit = object->unit;

        counter.set_strategy(object->collection_strategy);
        counter.set_instances(object->instances);
        counter.set_buffer_size(object->buffer_size);
        counter.set_type(object->type);
        counter.add_flags(object->flags);
        counter.set_resolution(object->resolution);

        fresh->add_counter(counter);
      } catch (const PDH::pdh_exception &e) {
        NSC_LOG_ERROR("Failed to load: " + object->get_alias() + ": " + e.reason());
      }
    }
    fresh->start();
  }

  return true;
}

/**
 * Unload (terminate) module.
 * Attempt to stop the background processing thread.
 * @return true if successfully, false if not (if not things might be bad)
 */
bool CheckSystem::unloadModule() {
  const std::shared_ptr<pdh_thread> collector = get_collector();
  if (collector && !collector->stop()) {
    NSC_LOG_ERROR("Could not exit the thread, memory leak and potential corruption may be the result...");
  }
  pdh_checker.clear();
  return true;
}

std::string qoute(const std::string &s) {
  if (s.find(',') == std::string::npos) return s;
  return "\"" + s + "\"";
}

// Every filter has to match, which is what makes them narrow rather than
// replace: `--list SQL --filter Transactions` is the SQL counters that also
// mention Transactions. An empty filter matches everything, so a bare
// `--filter` is a no-op rather than an error.
//
// Case-insensitive, because this is the counter *browser*: you run it because
// you do not know the name yet, and `--list disk` finding nothing while
// `--list Disk` finds hundreds is a trap rather than a feature. PDH
// capitalises inconsistently on its own (`% Idle Time`, `Avg. Disk sec/Read`),
// and a localised Windows spells the names in a language whose casing nobody
// is going to guess.
//
// The fold is byte-wise ASCII. On a localised install the non-ASCII part of a
// name still has to be typed as it is spelled - which is what copying it out
// of an earlier listing gives you anyway.
static bool matches(const std::vector<std::string> &filters, const std::string &line) {
  for (const std::string &filter : filters) {
    if (!boost::algorithm::icontains(line, filter)) return false;
  }
  return true;
}

bool render_list(const PDH::Enumerations::Objects &list, bool validate, bool porcelain, bool json, const std::vector<std::string> &filters,
                 std::string &result) {
  if (!porcelain && !json) {
    result += "Listing counters\n";
    result += "---------------------------\n";
  }
  try {
    int total = 0, match = 0;
    json::array data;
    for (const PDH::Enumerations::Object &obj : list) {
      if (json) {
        if (obj.instances.empty()) {
          // Single-instance / instance-less object (also the --no-instances
          // case). Emit `\<obj>\<counter>` so the caller still sees every
          // counter; without this branch the JSON output is empty whenever
          // instance enumeration is skipped or unavailable.
          for (const std::string &count : obj.counters) {
            std::string line = "\\" + obj.name + "\\" + count;
            if (!matches(filters, line)) continue;
            data.push_back(json::value(line));
          }
        } else {
          for (const std::string &inst : obj.instances) {
            for (const std::string &count : obj.counters) {
              std::string line = "\\" + obj.name + "(" + inst + ")\\" + count;
              if (!matches(filters, line)) continue;
              data.push_back(json::value(line));
            }
          }
        }
      } else if (porcelain) {
        for (const std::string &inst : obj.instances) {
          std::string line = "\\" + obj.name + "(" + inst + ")\\";
          total++;
          if (!matches(filters, line)) continue;
          result += "instance," + qoute(obj.name) + "," + qoute(inst) + "\n";
          match++;
        }
        for (const std::string &count : obj.counters) {
          std::string line = "\\" + obj.name + "\\" + count;
          total++;
          if (!matches(filters, line)) continue;
          result += "counter," + qoute(obj.name) + "," + qoute(count) + "\n";
          match++;
        }
        if (obj.instances.empty() && obj.counters.empty()) {
          std::string line = "\\" + obj.name + "\\";
          total++;
          if (!matches(filters, line)) continue;
          result += "counter," + qoute(obj.name) + ",,\n";
          match++;
        } else if (!obj.error.empty()) {
          result += "error," + obj.name + "," + utf8::utf8_from_native(obj.error) + "\n";
        }
      } else if (!obj.error.empty()) {
        result += "Failed to enumerate counter " + obj.name + ": " + utf8::utf8_from_native(obj.error) + "\n";
      } else if (obj.instances.size() > 0) {
        for (const std::string &inst : obj.instances) {
          for (const std::string &count : obj.counters) {
            std::string line = "\\" + obj.name + "(" + inst + ")\\" + count;
            total++;
            if (!matches(filters, line)) continue;
            boost::tuple<bool, std::string> status;
            if (validate) {
              status = validate_counter(line);
              result += line + ": " + status.get<1>() + "\n";
            } else
              result += line + "\n";
            match++;
          }
        }
      } else {
        for (const std::string &count : obj.counters) {
          std::string line = "\\" + obj.name + "\\" + count;
          total++;
          if (!matches(filters, line)) continue;
          boost::tuple<bool, std::string> status;
          if (validate) {
            status = validate_counter(line);
            result += line + ": " + status.get<1>() + "\n";
          } else
            result += line + "\n";
          match++;
        }
      }
    }
    if (json) {
      result = json::serialize(data);
    } else if (!porcelain) {
      result += "---------------------------\n";
      result += "Listed " + str::xtos(match) + " of " + str::xtos(total) + " counters.";
    }
    return true;
  } catch (const PDH::pdh_exception &e) {
    result = "ERROR: Service enumeration failed: " + e.reason();
    return false;
  }
}

int CheckSystem::commandLineExec(const int, const std::string &command, const std::list<std::string> &arguments, std::string &result) {
  if (command == "pdh" || command == "help" || command.empty()) {
    namespace po = boost::program_options;

    std::string lookup, counter, list_string, computer, username, password;
    std::vector<std::string> filter_strings;
    po::options_description desc("Allowed options");
    // clang-format off
    desc.add_options()
      ("help,h", "Show help screen")
      ("porcelain", "Computer parsable format")
      ("json", "Format result as JSON")
      ("computer", po::value<std::string>(&computer), "The computer to fetch values from")
      ("user", po::value<std::string>(&username), "The username to login with (only meaningful if computer is specified)")
      ("password", po::value<std::string>(&password), "The password to login with (only meaningful if computer is specified)")
      ("lookup-index", po::value<std::string>(&lookup), "Lookup a numeric value in the PDH index table")
      ("lookup-name", po::value<std::string>(&lookup), "Lookup a string value in the PDH index table")
      ("expand-path", po::value<std::string>(&lookup), "Expand a counter path contaning wildcards into corresponding objects (for instance --expand-path \\System\\*)")
      ("check", "Check that performance counters are working")
      ("list", po::value<std::string>(&list_string)->implicit_value(""), "List counters and/or instances")
      ("validate", po::value<std::string>(&list_string)->implicit_value(""), "List counters and/or instances")
      ("all", "List/check all counters not configured counter")
      ("no-counters", "Do not recurse and list/validate counters for any matching items")
      ("no-instances", "Do not recurse and list/validate instances for any matching items")
      ("counter", po::value<std::string>(&counter)->implicit_value(""), "Specify which counter to work with")
      ("filter", po::value<std::vector<std::string> >(&filter_strings)->implicit_value(std::vector<std::string>(1, ""), ""),
        "Narrow the listing to the items which also match this (substring, case insensitive, matched against the whole \\object(instance)\\counter path).\n"
        "Applied on top of the value given to --list rather than replacing it, and repeatable: --list SQL --filter Databases --filter tempdb lists what matches all three.")
      ;
    // clang-format on
    boost::program_options::variables_map vm;

    if (command == "help") {
      std::stringstream ss;
      ss << "system helper Command line syntax:" << std::endl;
      ss << desc;
      result = ss.str();
      return NSCAPI::exec_return_codes::returnOK;
    }

    std::vector<std::string> args(arguments.begin(), arguments.end());
    po::parsed_options parsed = po::basic_command_line_parser<char>(args).options(desc).run();
    po::store(parsed, vm);
    po::notify(vm);

    bool porcelain = vm.count("porcelain");
    bool json = vm.count("json");
    bool all = vm.count("all");
    bool validate = vm.count("validate");
    bool no_objects = vm.count("no-counters");
    bool no_instances = vm.count("no-instances");
    bool list = vm.count("list") || (validate && counter.empty());
    // Everything anyone asked for a match on, in one place. --list/--validate
    // carry one as their value, --filter adds more, and --counter names the
    // object to work with - which narrows the listing just as much. They used
    // to share a single variable, so the last one written won and --filter
    // silently discarded what --list had been given.
    std::vector<std::string> filters;
    if (!list_string.empty()) filters.push_back(list_string);
    for (const std::string &f : filter_strings) {
      if (!f.empty()) filters.push_back(f);
    }
    if (!counter.empty()) filters.push_back(counter);

    if (vm.count("help") || (vm.count("check") == 0 && vm.count("list") == 0 && vm.count("validate") == 0 && lookup.empty())) {
      std::stringstream ss;
      ss << "system helper Command line syntax:" << std::endl;
      ss << desc;
      result = ss.str();
      return NSCAPI::exec_return_codes::returnERROR;
    }

    if (list) {
      if (all) {
        // If we specified all list all counters
        PDH::Enumerations::Objects lst = PDH::Enumerations::EnumObjects(!no_instances, !no_objects);
        return render_list(lst, validate, porcelain, json, filters, result) ? NSCAPI::exec_return_codes::returnOK : NSCAPI::exec_return_codes::returnERROR;
      } else {
        if (vm.count("counter")) {
          // If we specify a counter object we will only list instances of that
          PDH::Enumerations::Objects lst;
          lst.push_back(PDH::Enumerations::EnumObject(counter, !no_instances, !no_objects));
          return render_list(lst, validate, porcelain, json, filters, result) ? NSCAPI::exec_return_codes::returnOK : NSCAPI::exec_return_codes::returnERROR;
        } else {
          // If we specify no query we will list all configured counters
          int count = 0, match = 0;
          if (counters.empty()) {
            sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
            settings.set_alias("system", "system/windows", "windows");
            load_counters(counters, settings);
          }
          if (!porcelain) {
            result += "Listing configured counters\n";
            result += "---------------------------\n";
          }
          for (const counter_map_type::value_type v : counters) {
            std::string line = v.first + " = " + v.second;
            boost::tuple<bool, std::string> status;
            count++;
            if (!matches(filters, line)) continue;

            if (validate) status = validate_counter(v.second);

            if (porcelain)
              line = v.first + "," + v.second + "," + status.get<1>();
            else if (validate)
              line = v.first + " = " + v.second + ": " + status.get<1>();
            else
              line = v.first + " = " + v.second;
            result += line + "\n";
            match++;
          }
          if (!porcelain) {
            result += "---------------------------\n";
            result += "Listed " + str::xtos(match) + " of " + str::xtos(count) + " counters.";
            if (match == 0) {
              result +=
                  "No counters was found (perhaps you wanted the --all option to make this a global query, the default is so only look in configured "
                  "counters).";
            }
          }
        }
      }
      return NSCAPI::exec_return_codes::returnOK;
    } else if (vm.count("lookup-index")) {
      try {
        DWORD dw = PDH::PDHResolver::lookupIndex(lookup);
        if (porcelain) {
          result += str::xtos(dw);
        } else {
          result += "--+--[ Lookup Result ]----------------------------------------\n";
          result += "  | Index for '" + lookup + "' is " + str::xtos(dw) + "\n";
          result += "--+-----------------------------------------------------------";
        }
      } catch (const PDH::pdh_exception &e) {
        result += "Index not found: " + lookup + ": " + e.reason() + "\n";
        return NSCAPI::exec_return_codes::returnERROR;
      }
    } else if (vm.count("lookup-name")) {
      try {
        std::string name = PDH::PDHResolver::lookupIndex(str::stox<DWORD>(lookup));
        if (porcelain) {
          result += name;
        } else {
          result += "--+--[ Lookup Result ]----------------------------------------\n";
          result += "  | Index for '" + lookup + "' is " + name + "\n";
          result += "--+-----------------------------------------------------------";
        }
      } catch (const PDH::pdh_exception &e) {
        result += "Failed to lookup index: " + e.reason();
        return NSCAPI::exec_return_codes::returnERROR;
      }
    } else if (vm.count("expand-path")) {
      try {
        if (porcelain) {
          for (const std::string &s : PDH::PDHResolver::PdhExpandCounterPath(lookup)) {
            result += s + "\n";
          }
        } else {
          result += "--+--[ Lookup Result ]----------------------------------------";
          for (const std::string &s : PDH::PDHResolver::PdhExpandCounterPath(lookup)) {
            result += "  | Found '" + s + "\n";
          }
        }
      } catch (const PDH::pdh_exception &e) {
        result += "Failed to lookup index: " + e.reason();
        return NSCAPI::exec_return_codes::returnERROR;
      }
    } else {
      std::stringstream ss;
      ss << "pdh Command line syntax:" << std::endl;
      ss << desc;
      result = ss.str();
    }
    return NSCAPI::exec_return_codes::returnOK;
  }
  return NSCAPI::cmd_return_codes::returnIgnored;
}

void CheckSystem::checkCpu(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  boost::program_options::options_description desc;

  std::vector<std::string> times;
  nscapi::program_options::add_help(desc);
  desc.add_options()("time", po::value<std::vector<std::string>>(&times), "The time to check");
  compat::addShowAll(desc);
  compat::addAllNumeric(desc);
  compat::addOldNumeric(desc);

  boost::program_options::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;
  std::string warn, crit;

  request.clear_arguments();
  compat::matchFirstNumeric(vm, "load", "load", warn, crit);
  compat::matchFirstOldNumeric(vm, "load", warn, crit);
  compat::inline_addarg(request, warn);
  compat::inline_addarg(request, crit);
  if (vm.count("ShowAll")) {
    if (vm["ShowAll"].as<std::string>() == "long") request.add_arguments("filter=none");
    request.add_arguments("top-syntax=${status}: CPU Load: ${list}");
  }
  request.add_arguments("detail-syntax=${time}: average load ${load}%");
  for (const std::string &t : times) {
    request.add_arguments("time=" + t);
  }
  compat::log_args(request);
  check_cpu(request, response);
}

void CheckSystem::check_cpu(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  typedef check_cpu_filter::filter filter_type;
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);
  std::vector<std::string> times;
  bool show_all_cores = false;

  filter_type filter;
  filter_helper.add_options("load > 80", "load > 90", "core = 'total'", filter.get_filter_syntax(), "ignored");
  filter_helper.add_short_threshold("load", modern_filter::shorthand::above, modern_filter::shorthand::unit_percent_number, "80", "90");
  filter_helper.add_syntax("${status}: ${problem_list}", "${time}: ${load}%", "${core} ${time}", "", "%(status): CPU load is ok.");
  filter_helper.add_warmup_option();
  // clang-format off
  filter_helper.get_desc().add_options()
    ("time", po::value<std::vector<std::string>>(&times), "The time to check")
    ("cores", po::value<bool>(&show_all_cores)->implicit_value(true)->default_value(false),
    "This will remove the filter to  include the cores, if you use filter dont use this as well.")
    ;
  // clang-format on

  if (!filter_helper.parse_options()) return;

  if (show_all_cores && filter_helper.data.filter_string.size() == 1) {
    filter_helper.data.filter_string.clear();
  }

  if (times.empty()) {
    times.push_back("5m");
    times.push_back("1m");
    times.push_back("5s");
  }

  if (!filter_helper.build_filter(filter)) return;

  time_windows::list windows_to_check;
  const std::string time_error = time_windows::decode(times, windows_to_check);
  if (!time_error.empty()) return nscapi::protobuf::functions::set_response_bad(*response, time_error);

  const std::shared_ptr<pdh_thread> collector = get_collector();
  if (!collector) return nscapi::protobuf::functions::set_response_bad(*response, "Collector is not running");

  if (collector->use_pdh_for_cpu) {
    // The PDH counters cannot tell a warm-up from a counter that never
    // resolves, so this source has no warm-up to pick a status for. Refusing
    // the option says so instead of silently ignoring it.
    if (filter_helper.warmup_state_given()) {
      return nscapi::protobuf::functions::set_response_bad(
          *response, "warmup-state is not supported while CPU load is read from PDH counters (" +
                         (collector->pdh_cpu_reason.empty() ? std::string("'use pdh for cpu' is enabled in /settings/system/windows")
                                                            : collector->pdh_cpu_reason) +
                         "): that source cannot tell a warm-up from a counter that is unavailable");
    }
  } else {
    if (collector->is_disabled("cpu")) {
      // Without this guard the check would answer from a buffer that is never
      // updated, reporting frozen values as fresh samples (#1368).
      return nscapi::protobuf::functions::set_response_bad(
          *response, "CPU load sampling is disabled (remove cpu from disable in /settings/system/windows to use check_cpu)");
    }
    // The same contract as the Unix check: before the first sample there is no
    // load to report, and the buffer's empty slots would read as an idle machine.
    const boost::optional<sampling::status> status = collector->cpu_status();
    if (!status) {
      return nscapi::protobuf::functions::set_response_bad(*response, "Failed to read CPU data: the collector is busy (timed out waiting for its lock)");
    }
    if (filter_helper.answer_unless_sampled(status.value(), "CPU")) return;
  }

  for (const auto &window : windows_to_check) {
    const std::string &time = window.first;
    const long seconds = window.second;
    std::map<std::string, windows::system_info::load_entry> vals = collector->get_cpu_load(seconds);
    typedef std::map<std::string, windows::system_info::load_entry>::value_type vt;
    for (vt v : vals) {
      std::shared_ptr<check_cpu_filter::filter_obj> record(new check_cpu_filter::filter_obj(time, v.first, v.second));
      filter.match(record);
    }
  }
  filter_helper.post_process(filter);
}

void CheckSystem::checkUptime(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  boost::program_options::options_description desc;

  nscapi::program_options::add_help(desc);
  compat::addShowAll(desc);
  compat::addAllNumeric(desc);
  compat::addOldNumeric(desc);

  boost::program_options::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;
  std::string warn, crit;

  request.clear_arguments();
  compat::matchFirstNumeric(vm, "uptime", "uptime", warn, crit);
  compat::matchFirstOldNumeric(vm, "uptime", warn, crit);
  compat::inline_addarg(request, warn);
  compat::inline_addarg(request, crit);
  compat::matchShowAll(vm, request);
  if (vm.count("ShowAll") && vm["ShowAll"].as<std::string>() == "long") request.add_arguments("filter=none");
  compat::log_args(request);
  check_uptime(request, response);
}

void CheckSystem::check_uptime(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  typedef check_uptime_filter::filter filter_type;
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);
  std::vector<std::string> times;

  filter_type filter;
  std::string max_unit_str = "w";
  filter_helper.add_options("uptime < 2d", "uptime < 1d", "", filter.get_filter_syntax(), "ignored");
  filter_helper.add_short_threshold("uptime", modern_filter::shorthand::below, modern_filter::shorthand::unit_seconds, "2d", "1d");
  // The timezone label is rendered via the ${tz} placeholder so the configured
  // value (default "local") is reflected in the output (issue #365).
  filter_helper.add_syntax("${status}: ${list}", "uptime: ${uptime}h, boot: ${boot} (${tz})", "uptime", "", "");
  filter_helper.get_desc().add_options()(
      "max-unit", boost::program_options::value<std::string>(&max_unit_str)->default_value("w"),
      "Largest time unit used to render ${uptime}: s|m|h|d|w (default: w). For a 6-week uptime, w=>'6w 0d 00:00', d=>'42d 00:00', h=>'1008:00'.");

  if (!filter_helper.parse_options()) return;

  str::format::itos_as_time_unit max_unit;
  try {
    max_unit = str::format::parse_itos_as_time_unit(max_unit_str);
  } catch (const std::invalid_argument &e) {
    nscapi::protobuf::functions::set_response_bad(*response, e.what());
    return;
  }

  if (!filter_helper.build_filter(filter)) return;

  unsigned long long value = nscpGetTickCount64();
  if (value == 0) value = GetTickCount();
  value /= 1000;

  // `now` is rendered in the configured zone; `boot` is derived as
  // `now - uptime` so it lands in the same wall-clock as `now`.
  boost::posix_time::ptime now = nscp_time::now(timezone_);
  boost::posix_time::ptime epoch(boost::gregorian::date(1970, 1, 1));
  boost::posix_time::ptime boot = now - boost::posix_time::time_duration(0, 0, value);

  long long now_delta = (boost::posix_time::second_clock::universal_time() - epoch).total_seconds();
  long long uptime = static_cast<long long>(value);
  std::shared_ptr<check_uptime_filter::filter_obj> record(new check_uptime_filter::filter_obj(uptime, now_delta, boot, timezone_, max_unit));
  filter.match(record);
  filter_helper.post_process(filter);
}

namespace {
struct bios_info {
  std::string serial;
  std::string version;
  std::string manufacturer;
};

// Inventory-only BIOS fields from Win32_BIOS. Best-effort: initialises COM for
// the call (tolerating an apartment already initialised elsewhere) and returns
// empty strings on any failure, so check_os_version never fails just because WMI
// is unavailable or the class cannot be read.
bios_info fetch_bios_info() {
  bios_info out;
  // Scoped COM init (tolerates an apartment already initialised elsewhere).
  const com_helper::mta_scope com;
  try {
    wmi_impl::query q("SELECT SerialNumber, SMBIOSBIOSVersion, Manufacturer FROM Win32_BIOS", "root\\CIMV2", "", "");
    wmi_impl::row_enumerator rows = q.execute();
    if (rows.has_next()) {
      const wmi_impl::row r = rows.get_next();
      out.serial = r.get_string("SerialNumber");
      out.version = r.get_string("SMBIOSBIOSVersion");
      out.manufacturer = r.get_string("Manufacturer");
    }
  } catch (...) {
    // Inventory only — never fail the check on WMI errors; leave fields empty.
  }
  return out;
}
}  // namespace

void CheckSystem::check_os_version(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  typedef os_version_filter::filter filter_type;
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);

  filter_type filter;
  filter_helper.add_options("version <= 50", "version <= 50", "", filter.get_filter_syntax(), "ignored");
  filter_helper.add_syntax("${status}: ${list}", "${version} (${kernel_version}) ${arch}", "version", "", "");

  if (!filter_helper.parse_options()) return;

  if (!filter_helper.build_filter(filter)) return;

  std::shared_ptr<os_version_filter::filter_obj> record(new os_version_filter::filter_obj());
  OSVERSIONINFOEX *info = windows::system_info::get_versioninfo();
  record->major_version = info->dwMajorVersion;
  record->minor_version = info->dwMinorVersion;
  record->build = info->dwBuildNumber;
  record->plattform = info->dwPlatformId;
  record->version_s = windows::system_info::get_version_string();
  record->version_i = windows::system_info::get_version();
  std::vector<std::string> suites = windows::system_info::get_suite_list();
  record->suite = str::format::join(suites, ",");

  // GetNativeSystemInfo reports the true hardware architecture even for a 32-bit
  // process under WOW64 (GetSystemInfo would report x86 there).
  SYSTEM_INFO sysinfo = {};
  GetNativeSystemInfo(&sysinfo);
  record->arch = os_version_filter::arch_from_native(sysinfo.wProcessorArchitecture);

  // UBR (Update Build Revision) is the patch level within a build — the ".xxxx"
  // in "10.0.19045.3803" that dwBuildNumber alone omits. It lives only in the
  // registry (there is no Win32 API for it) and is absent pre-Windows 10, where
  // it stays 0. Force the 64-bit view so a 32-bit agent under WOW64 reads it.
  const win_registry::value_info ubr_val =
      win_registry::read_value(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", "UBR", KEY_WOW64_64KEY);
  record->ubr = ubr_val.exists ? ubr_val.int_value : 0;
  // On Windows the NT kernel version is the OS version; expose the full
  // major.minor.build.ubr as a single shorthand.
  record->kernel_version = os_version_filter::format_kernel_version(info->dwMajorVersion, info->dwMinorVersion, info->dwBuildNumber, record->ubr);

  // Inventory-only BIOS fields (never alert; empty when WMI is unavailable).
  const bios_info bios = fetch_bios_info();
  record->serial = bios.serial;
  record->bios_version = bios.version;
  record->manufacturer = bios.manufacturer;

  filter.match(record);

  filter_helper.post_process(filter);
}

void CheckSystem::check_network(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    const std::shared_ptr<pdh_thread> collector = get_collector();
    if (!collector) return nscapi::protobuf::functions::set_response_bad(*response, "Collector is not running");
    network_check::check::check_network(request, response, collector->get_network());
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to get network data: " + std::string(e.what()));
  }
}

void CheckSystem::check_temperature(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    const std::shared_ptr<pdh_thread> collector = get_collector();
    if (!collector) return nscapi::protobuf::functions::set_response_bad(*response, "Collector is not running");
    temperature_check::check::check_temperature(request, response, collector->get_temperature());
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to get temperature data: " + std::string(e.what()));
  }
}

void CheckSystem::check_cpu_frequency(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    const std::shared_ptr<pdh_thread> collector = get_collector();
    if (!collector) return nscapi::protobuf::functions::set_response_bad(*response, "Collector is not running");
    cpu_frequency_check::check::check_cpu_frequency(request, response, collector->get_cpu_frequency());
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to get CPU frequency data: " + std::string(e.what()));
  }
}

void CheckSystem::check_battery(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    const std::shared_ptr<pdh_thread> collector = get_collector();
    if (!collector) return nscapi::protobuf::functions::set_response_bad(*response, "Collector is not running");
    battery_check::check::check_battery(request, response, collector->get_battery());
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to get battery data: " + std::string(e.what()));
  }
}

void CheckSystem::check_os_updates(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    const std::shared_ptr<pdh_thread> collector = get_collector();
    if (!collector) return nscapi::protobuf::functions::set_response_bad(*response, "Collector is not running");
    os_updates_check::check::check_os_updates(request, response, collector->get_os_updates());
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to get OS updates data: " + std::string(e.what()));
  }
}

void CheckSystem::check_process_history(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    const std::shared_ptr<pdh_thread> collector = get_collector();
    if (!collector) return nscapi::protobuf::functions::set_response_bad(*response, "Collector is not running");
    process_history_check::check::check_process_history(request, response, collector->get_process_history());
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to get process history data: " + std::string(e.what()));
  }
}

void CheckSystem::check_process_history_new(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    const std::shared_ptr<pdh_thread> collector = get_collector();
    if (!collector) return nscapi::protobuf::functions::set_response_bad(*response, "Collector is not running");
    process_history_check::check::check_process_history_new(request, response, collector->get_process_history());
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to get process history data: " + std::string(e.what()));
  }
}

void CheckSystem::checkServiceState(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  boost::program_options::options_description desc;
  std::vector<std::string> excludes;

  nscapi::program_options::add_help(desc);
  // clang-format off
  desc.add_options()
    ("CheckAll", po::value<std::string>()->implicit_value("true"), "Check all services.")
    ("exclude", po::value<std::vector<std::string> >(&excludes), "Exclude services")
    ;
  // clang-format on

  compat::addShowAll(desc);

  boost::program_options::variables_map vm;
  std::vector<std::string> extra;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response, true, extra)) return;
  std::string filter, crit;

  request.clear_arguments();
  request.add_arguments("detail-syntax=${name}: ${state}");
  if (vm.count("ShowAll")) {
    request.add_arguments("top-syntax=${status}: ${list}");
  } else {
    request.add_arguments("top-syntax=${status}: ${crit_list} delayed (${warn_list})");
  }

  std::string tmp;
  for (const std::string &rsn : extra) {
    std::string sn = boost::trim_copy(rsn);
    if (sn.empty()) continue;
    std::string ss = "running";
    const std::string::size_type pos = sn.find('=');
    if (pos != std::string::npos) {
      ss = sn.substr(pos + 1);
      sn = sn.substr(0, pos);
    }
    request.add_arguments("service=" + sn);
    str::format::append_list(tmp, "( name like '" + sn + "' and state != '" + ss + "' )", " or ");
  }
  if (!tmp.empty()) {
    if (crit.empty())
      crit = tmp;
    else
      crit += tmp;
  }

  for (const std::string &s : excludes) {
    if (!s.empty()) request.add_arguments("exclude=" + s);
  }
  if (!crit.empty()) request.add_arguments("crit=" + crit);
  if (!filter.empty()) request.add_arguments("filter=" + filter);

  compat::log_args(request);
  check_service(request, response);
}

void CheckSystem::check_service(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  service_checks::check(request, response);
}

void CheckSystem::check_pagefile(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  typedef check_page_filter::filter filter_type;
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);

  filter_type filter;
  filter_helper.add_options("used > 60%", "used > 80%", "", filter.get_filter_syntax(), "ignored");
  filter_helper.add_short_threshold("free", modern_filter::shorthand::below, modern_filter::shorthand::unit_percent, "40", "20");
  filter_helper.add_syntax("${status}: ${list}", "${name} ${used} (${size})", "${name}", "", "");

  if (!filter_helper.parse_options()) return;

  if (!filter_helper.build_filter(filter)) return;

  windows::system_info::pagefile_info total("total");
  for (const windows::system_info::pagefile_info &info : windows::system_info::get_pagefile_info()) {
    std::shared_ptr<check_page_filter::filter_obj> record(new check_page_filter::filter_obj(info));
    modern_filter::match_result ret = filter.match(record);
    // if (ret.matched_bound)
    total.add(info);
  }
  std::shared_ptr<check_page_filter::filter_obj> record(new check_page_filter::filter_obj(total));
  filter.match(record);

  filter_helper.post_process(filter);
}

void CheckSystem::check_swap_io(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  swap_io_check::check_swap_io(request, response);
}

void CheckSystem::checkMem(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  boost::program_options::options_description desc;

  std::vector<std::string> types;
  nscapi::program_options::add_help(desc);
  desc.add_options()("type", po::value<std::vector<std::string>>(&types), "The types to check");
  compat::addShowAll(desc);
  compat::addAllNumeric(desc);
  compat::addOldNumeric(desc);

  boost::program_options::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;
  std::string warn, crit;

  request.clear_arguments();
  compat::matchFirstNumeric(vm, "used", "free", warn, crit);
  compat::matchFirstOldNumeric(vm, "used", warn, crit);
  compat::inline_addarg(request, warn);
  compat::inline_addarg(request, crit);
  compat::matchShowAll(vm, request);
  request.add_arguments("detail-syntax=%(type): Total: %(size) - Used: %(used) (%(used_pct)%) - Free: %(free) (%(free_pct)%)");
  for (const std::string &t : types) {
    if (t == "page" || t == "paged")
      request.add_arguments("type=committed");
    else
      request.add_arguments("type=" + t);
  }
  compat::log_args(request);
  check_memory(request, response);
}

/**
 * Check available memory and return various check results
 * Example: checkMem showAll maxWarn=50 maxCrit=75
 *
 * @param command Command to execute
 * @param argLen The length of the argument buffer
 * @param **char_args The argument buffer
 * @param &msg String to put message in
 * @param &perf String to put performance data in
 * @return The status of the command
 */
void CheckSystem::check_memory(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  memory_checks::memory::check(request, response);
}

void CheckSystem::checkProcState(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  boost::program_options::options_description desc;
  std::vector<std::string> excludes;

  nscapi::program_options::add_help(desc);
  compat::addShowAll(desc);
  compat::addAllNumeric(desc, "Count");

  boost::program_options::variables_map vm;
  std::vector<std::string> extra;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response, true, extra)) return;
  std::string filter, warn, crit;

  request.clear_arguments();

  compat::matchFirstNumeric(vm, "count", "count", warn, crit, "Count");
  compat::matchShowAll(vm, request);

  if (compat::hasFirstNumeric(vm, "Count")) {
    NSC_DEBUG_MSG("Warning: Max...Count might be parsed incorrectly");
    request.add_arguments("detail-syntax=${exe} : ${count}");
    for (const std::string &s : extra) {
      std::string::size_type pos = s.find('=');
      if (pos != std::string::npos) {
        request.add_arguments("process=" + s.substr(0, pos));
        str::format::append_list(filter, "( exe like '" + s.substr(0, pos) + "' and state = '" + s.substr(pos + 1) + "' )", " or ");
      } else {
        request.add_arguments("process=" + s);
        str::format::append_list(filter, "(exe like '" + s + "' and state = 'started')", " or ");
      }
    }
  } else {
    request.add_arguments("detail-syntax=${exe} : ${state}");
    std::string tmp;
    for (const std::string &rpn : extra) {
      std::string pn = boost::trim_copy(rpn);
      if (!pn.empty()) {
        std::string::size_type pos = pn.find('=');
        if (pos != std::string::npos) {
          request.add_arguments("process=" + pn.substr(0, pos));
          str::format::append_list(tmp, "(exe like '" + pn.substr(0, pos) + "' and state != '" + pn.substr(pos + 1) + "')", " or ");
        } else {
          request.add_arguments("process=" + pn);
          str::format::append_list(tmp, "(exe like '" + pn + "' and state != 'started')", " or ");
        }
      }
    }
    if (!tmp.empty()) {
      if (crit.empty())
        crit = "crit=" + tmp;
      else
        crit += tmp;
    }
  }
  compat::inline_addarg(request, warn);
  compat::inline_addarg(request, crit);
  // 	if (!crit.empty())
  // 		request.add_arguments("crit=" + crit);
  if (!filter.empty()) request.add_arguments("filter=" + filter);

  compat::log_args(request);
  check_process(request, response);
}
void CheckSystem::check_process(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  const std::shared_ptr<pdh_thread> collector = get_collector();
  if (!collector) return nscapi::protobuf::functions::set_response_bad(*response, "Collector is not running");
  process_checks::active::check(request, response, collector->get_process_cpu_deltas(), collector->process_cpu_enabled);
}

void CheckSystem::checkCounter(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  boost::program_options::options_description desc;

  std::vector<std::string> counter_list;
  nscapi::program_options::add_help(desc);
  desc.add_options()("Counter", po::value<std::vector<std::string>>(&counter_list), "The time to check");
  compat::addShowAll(desc);
  compat::addAllNumeric(desc);

  boost::program_options::variables_map vm;
  std::vector<std::string> extra;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response, true, extra)) return;
  std::string warn, crit;

  request.clear_arguments();
  compat::matchFirstNumeric(vm, "value", "value", warn, crit);
  compat::inline_addarg(request, warn);
  compat::inline_addarg(request, crit);
  compat::matchShowAll(vm, request);

  for (const std::string &s : extra) {
    if ((s.size() > 8) && (s.substr(0, 8) == "Counter:")) {
      std::string::size_type pos = s.find('=');
      if (pos != std::string::npos) {
        request.add_arguments("counter:" + s.substr(8));
      }
    } else if ((s.size() > 6) && (s.substr(0, 5) == "type=")) {
      request.add_arguments(s);
    }
  }

  for (const std::string &t : counter_list) {
    request.add_arguments("counter=" + t);
  }
  request.add_arguments("perf-config=*(suffix:none)");
  compat::log_args(request);
  check_pdh(request, response);
}

void CheckSystem::check_pdh(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  const std::shared_ptr<pdh_thread> collector = get_collector();
  if (!collector) return nscapi::protobuf::functions::set_response_bad(*response, "Collector is not running");
  pdh_checker.check_pdh(collector, request, response);
}

void CheckSystem::check_registry_key(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  registry_key_checks::check(request, response, registry_access_);
}

void CheckSystem::check_registry_value(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  registry_value_checks::check(request, response, registry_access_);
}

void CheckSystem::check_pending_reboot(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  pending_reboot_check::check_pending_reboot(request, response);
}

void CheckSystem::check_patch_age(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  patch_age_check::check_patch_age(request, response);
}

void CheckSystem::check_installed_software(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  installed_software_check::check(request, response);
}

void CheckSystem::check_load(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  const std::shared_ptr<pdh_thread> collector = get_collector();
  if (!collector) return nscapi::protobuf::functions::set_response_bad(*response, "Collector is not running");
  load_check::check_load(request, response, collector);
}

void CheckSystem::check_hardware(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  hardware_check::check(request, response);
}

void CheckSystem::check_sensors(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  const std::shared_ptr<const sensors_check::web_config> web = std::atomic_load(&sensors_web_);
  sensors_check::check_sensors(request, response, web ? *web : sensors_check::web_config());
}

void CheckSystem::check_hostname(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  hostname_check::check(request, response);
}

void CheckSystem::check_kernel_memory(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  kernel_memory_check::check_kernel_memory(request, response);
}

void CheckSystem::check_kernel_stats(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  kernel_stats_check::check_kernel_stats(request, response);
}

void CheckSystem::check_printqueue(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    printqueue_check::check::check_printqueue(request, response);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to check print queues: " + std::string(e.what()));
  }
}

void CheckSystem::check_printjobs(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    printjobs_check::check_printjobs(request, response);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to check print jobs: " + std::string(e.what()));
  }
}

void CheckSystem::check_w32time(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  w32time_check::check_w32time(request, response);
}

void CheckSystem::check_gpu(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    gpu_check::check_gpu(request, response);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to check GPU adapters: " + std::string(e.what()));
  }
}

void CheckSystem::check_vmware_guest(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    vmware_guest_check::check_vmware_guest(request, response);
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, "Failed to check VMware guest counters: " + std::string(e.what()));
  }
}

void CheckSystem::add_counter(std::string key, std::string query) { pdh_checker.add_counter(nscapi::settings_proxy::create(get_id(), get_core()), key, query); }
void CheckSystem::add_rrd_counter(std::string key, std::string query) {
  pdh_checker.add_rrd_counter(nscapi::settings_proxy::create(get_id(), get_core()), key, query);
}

// What to say about one entry of the collector's metrics hash. Most of them
// are configured PDH counters, described by whatever the operator wrote next
// to the counter; the three the collector adds itself are described here.
//
// A counter key is `pdh.<alias>` for a plain counter and
// `pdh.<alias>.<instance>` for one with instances, and an alias may itself
// contain dots, so trim a segment at a time from the right and take the first
// alias that matches.
pdh_thread::counter_meta meta_for(const pdh_thread::counter_meta_map &meta, const std::string &key) {
  pdh_thread::counter_meta builtin;
  if (key == "procs.handles") {
    builtin.help = "Open handles on the machine";
    return builtin;
  }
  if (key == "procs.threads") {
    builtin.help = "Threads on the machine";
    return builtin;
  }
  if (key == "procs.procs") {
    builtin.help = "Processes on the machine";
    return builtin;
  }
  if (key.compare(0, 4, "pdh.") != 0) return pdh_thread::counter_meta();
  std::string candidate = key.substr(4);
  while (!candidate.empty()) {
    const pdh_thread::counter_meta_map::const_iterator found = meta.find(candidate);
    if (found != meta.end()) return found->second;
    const std::string::size_type at = candidate.rfind('.');
    if (at == std::string::npos) break;
    candidate = candidate.substr(0, at);
  }
  return pdh_thread::counter_meta();
}

class add_visitor : public boost::static_visitor<> {
  PB::Metrics::MetricsBundle *b;
  const std::string &key;
  // Held by value: the visitor outlives nothing in particular and two short
  // strings are cheaper than reasoning about whose they are.
  const pdh_thread::counter_meta meta;
  // Set for a counter configured with instances, which publishes one key per
  // instance. Empty family means the key is the whole name, which is every
  // counter without them.
  const pdh_thread::dimension dims;

 public:
  add_visitor(PB::Metrics::MetricsBundle *b, const std::string &key, pdh_thread::counter_meta meta, pdh_thread::dimension dims)
      : b(b), key(key), meta(std::move(meta)), dims(std::move(dims)) {}
  // A PDH counter is whatever the operator pointed it at, so there is no
  // honest type to give it beyond gauge - and no help or unit either, unless
  // they said.
  void operator()(const long long &i) const { build().gauge(i); }
  void operator()(const std::string &s) const { build().info(s); }
  void operator()(const double &d) const { build().gauge(d); }

 private:
  nscapi::metrics::metric_builder build() const {
    // The instance is the *last* segment of a PDH key, so the key is spelled
    // out rather than composed from the family name - which is also why the
    // split has to be recorded where it is still known: a counter name can
    // itself contain dots.
    //
    // The dimension is `pdh_instance`, not `instance`: Prometheus attaches its
    // own `instance` label (the scrape target) to every sample, and under the
    // default `honor_labels: false` an exported one is renamed
    // `exported_instance`. A query written against `instance` would match the
    // host rather than the counter instance and quietly return nothing - and
    // the scenario page's own `by (instance)` examples do mean the host.
    if (dims.family.empty()) return nscapi::metrics::metric(b, key).help(meta.help).unit(meta.unit);
    return nscapi::metrics::metric(b, dims.family).key(key).label("pdh_instance", dims.instance).help(meta.help).unit(meta.unit);
  }
};
void CheckSystem::fetchFacts(const nscapi::facts::request &request, nscapi::facts::response &response) {
  if (facts_services_installed_.load()) {
    if (request.reason() == "startup") {
      response.error(service_facts::set_services, "Not collected during startup: services are read on the first scheduled round, or now with a manual refresh");
    } else {
      try {
        service_facts::publish(service_facts::gather(), std::time(nullptr), response);
      } catch (const std::exception &e) {
        response.error(service_facts::set_services, std::string("Failed to enumerate services: ") + e.what());
      }
    }
  }
  const bool want_os = facts_os_.load();
  const bool want_hardware = facts_hardware_.load();
  if (want_os || want_hardware) {
    // Read once and reported thereafter: what OS this is and what it runs on
    // does not change while the process does. The snapshot carries when it was
    // taken, so a consumer shows the age of the values rather than the age of
    // the round. `manual` re-reads, which is the escape hatch for a host that
    // genuinely did change underneath.
    host_facts::snapshot snap = facts_cache_.get(request.reason(), []() { return system_facts::gather(); });
    // The one value that changes without a reboot, and cheap to read.
    if (want_os) snap.values.zone = system_facts::read_timezone();
    host_facts::publish_facts(snap, want_os, want_hardware, response);
  }

  if (facts_network_interfaces_.load()) {
    // Every round, whatever its reason: unlike the OS and the hardware, the
    // network does change under a running process (a DHCP lease, a cable, a
    // VPN coming up), and reading it costs next to nothing.
    try {
      network_facts::publish(network_facts::gather(), std::time(nullptr), response);
    } catch (const std::exception &e) {
      // Named against the set rather than failing the round: the core keeps
      // the interfaces it already holds and reports why they are stale.
      response.error(network_facts::set_network, std::string("Failed to enumerate network interfaces: ") + e.what());
    }
  }

  if (facts_software_installed_.load()) {
    // Every round as well, and for the same reason: software is installed and
    // removed under a running agent, which is most of the point of having an
    // inventory. It is the most expensive set here - a walk of every Uninstall
    // key in three views - but a facts round is hourly by default and nothing
    // waits on it.
    try {
      software_facts::publish(software_facts::gather(), std::time(nullptr), response);
    } catch (const std::exception &e) {
      // The set keeps what the core already holds. An empty list would say
      // this host has no software installed, which is never what a hive we
      // could not read means.
      response.error(software_facts::set_software, std::string("Failed to enumerate installed software: ") + e.what());
    }
  }
}

void CheckSystem::fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response) {
  if (request.probe() == "host.software") {
    // The reader behind check_installed_software and software.installed.
    presence::describe_software(software_facts::gather(), response);
  } else if (request.probe() == "host.services") {
    // The SCM enumeration check_service uses, with the state.
    presence::describe_services(presence::services(), response);
  } else if (request.probe() == "pdh.counters") {
    // What /api/v2/metadata/counters used to answer (pdh --list --all
    // --no-instances): every counter of every object, as \object\counter.
    // Instances are left out on purpose - expanding them is what makes a full
    // listing slow, and the picker offers the counter, not every instance.
    const PDH::Enumerations::Objects objects = PDH::Enumerations::EnumObjects(false, true);
    for (const PDH::Enumerations::Object &obj : objects) {
      for (const std::string &counter : obj.counters) {
        response.record("\\" + obj.name + "\\" + counter).value("object", obj.name).value("counter", counter);
      }
    }
  }
}

void CheckSystem::fetchDiagnostics(PB::Diagnostics::DiagnosticsMessage *response) {
  // Cheap by contract: the collector ranked the processes on its own thread;
  // this copies the last result. Nothing while the section is off, which is
  // how the core learns it was switched off.
  const std::shared_ptr<pdh_thread> collector = get_collector();
  if (!collector) return;
  if (collector->diagnostics_processes) process_tables::add_sections(response, collector->get_process_tables());
  if (collector->diagnostics_services) service_tables::add_section(response, collector->get_service_problems());
}

void CheckSystem::fetchMetrics(PB::Metrics::MetricsMessage::Response *response) {
  using nscapi::metrics::core_label;
  using nscapi::metrics::describe;
  using nscapi::metrics::for_instance;
  using nscapi::metrics::instance_scope;
  using nscapi::metrics::metric;

  const std::shared_ptr<pdh_thread> collector = get_collector();
  if (!collector) return;
  // One copy for the whole round: a reload swapping the policy meanwhile
  // takes effect on the next one.
  const std::shared_ptr<const nscapi::metrics_level::policy> levels = metrics_levels_.get();
  if (!levels->publishes_anything()) return;

  PB::Metrics::MetricsBundle *bundle = response->add_bundles();
  bundle->set_key("system");
  metric(bundle, "refresh_interval").help("How often the background collector samples the system").unit("seconds").gauge(1);
  metric(bundle, "network_refresh_interval")
      .help("How often the background collector samples network adapters")
      .unit("seconds")
      .gauge(static_cast<long long>(collector->min_threshold_ + 2));
  if (levels->publishes("mem")) {
    try {
      PB::Metrics::MetricsBundle *mem = bundle->add_children();
      mem->set_key("mem");
      describe(mem, "Memory as reported by GlobalMemoryStatusEx");
      CheckMemory::memData mem_data = memoryChecker.getMemoryStatus();
      // Four families per section, and the `%` key already sanitises to
      // `_percent`, so declaring the unit adds a `# UNIT` line and renames
      // nothing.
      metric(mem, "commited.avail").help("Commit charge still available").unit("bytes").gauge(mem_data.commited.avail);
      metric(mem, "commited.total").help("Commit limit of the machine").unit("bytes").gauge(mem_data.commited.total);
      metric(mem, "commited.used").help("Commit charge in use").unit("bytes").gauge(mem_data.commited.total - mem_data.commited.avail);
      metric(mem, "commited.%")
          .help("Share of the commit limit still available")
          .unit("percent")
          .gauge(mem_data.commited.total == 0 ? 0 : (100 * mem_data.commited.avail) / mem_data.commited.total);
      metric(mem, "virtual.avail").help("Virtual address space still available to this process").unit("bytes").gauge(mem_data.virt.avail);
      metric(mem, "virtual.total").help("Virtual address space of this process").unit("bytes").gauge(mem_data.virt.total);
      metric(mem, "virtual.used").help("Virtual address space this process has used").unit("bytes").gauge(mem_data.virt.total - mem_data.virt.avail);
      metric(mem, "virtual.%")
          .help("Share of the virtual address space still available")
          .unit("percent")
          .gauge(mem_data.virt.total == 0 ? 0 : (100 * mem_data.virt.avail) / mem_data.virt.total);
      metric(mem, "page.avail").help("Page file space still available").unit("bytes").gauge(mem_data.page.avail);
      metric(mem, "page.total").help("Page file space in total").unit("bytes").gauge(mem_data.page.total);
      metric(mem, "page.used").help("Page file space in use").unit("bytes").gauge(mem_data.page.total - mem_data.page.avail);
      // Both of these used to divide the *commit charge* by the commit limit
      // while guarding on their own total, so they published the commit figure
      // under a page-file and a physical-memory name - and divided by zero
      // whenever a machine reported a page file or physical memory but no commit
      // limit. Each reads its own numbers now.
      metric(mem, "page.%")
          .help("Share of the page file still available")
          .unit("percent")
          .gauge(mem_data.page.total == 0 ? 0 : (100 * mem_data.page.avail) / mem_data.page.total);
      metric(mem, "physical.avail").help("Physical memory still available").unit("bytes").gauge(mem_data.phys.avail);
      metric(mem, "physical.total").help("Physical memory fitted in the machine").unit("bytes").gauge(mem_data.phys.total);
      metric(mem, "physical.used").help("Physical memory in use").unit("bytes").gauge(mem_data.phys.total - mem_data.phys.avail);
      metric(mem, "physical.%")
          .help("Share of physical memory still available")
          .unit("percent")
          .gauge(mem_data.phys.total == 0 ? 0 : (100 * mem_data.phys.avail) / mem_data.phys.total);
    } catch (CheckMemoryException &e) {
      NSC_LOG_ERROR("Failed to getch memory metrics: " + e.reason());
    }
  }

  if (levels->publishes("cpu")) {
    try {
      PB::Metrics::MetricsBundle *section = bundle->add_children();
      section->set_key("cpu");
      describe(section, "CPU time over the last 5 minutes, per core and totalled");

      std::map<std::string, windows::system_info::load_entry> vals = collector->get_cpu_load(5);
      typedef std::map<std::string, windows::system_info::load_entry>::value_type vt;
      for (vt v : vals) {
        // The key keeps Windows' `core 0` spelling; `core_label` reduces it to
        // the bare number so the label reads the same here as it does on Linux,
        // where the key is `core_0`.
        const instance_scope c = for_instance(section, v.first, "core", core_label(v.first));
        c.metric("idle").help("Share of CPU time spent idle").unit("percent").gauge(v.second.idle);
        c.metric("total").help("Share of CPU time spent doing anything but idling").unit("percent").gauge(v.second.user + v.second.kernel);
        c.metric("user").help("Share of CPU time spent in user space").unit("percent").gauge(v.second.user);
        c.metric("kernel").help("Share of CPU time spent in the kernel").unit("percent").gauge(v.second.kernel);
      }
    } catch (...) {
      NSC_LOG_ERROR("Failed to getch memory metrics: ");
    }
  }

  if (levels->publishes("pressure")) {
    try {
      // How much the system is waiting on something, next to how busy it is:
      // what tells a slow host from a merely busy one in a failure snapshot.
      // Each value is left out, not published as 0, while its counter cannot
      // be read.
      const pdh_thread::pressure_sample pressure = collector->get_pressure();
      if (pressure.has_processor_queue || pressure.has_page_faults) {
        PB::Metrics::MetricsBundle *section = bundle->add_children();
        section->set_key("pressure");
        describe(section, "How much the system is waiting: the processor's ready queue and page faults");
        if (pressure.has_processor_queue) {
          metric(section, "processor_queue_length")
              .help("Threads ready to run and waiting for a processor, at the last sample")
              .gauge(pressure.processor_queue);
        }
        // A per-second rate: no unit.
        if (pressure.has_page_faults) {
          metric(section, "page_faults_per_sec").help("Page faults per second, soft and hard").gauge(pressure.page_faults_per_sec);
        }
      }
    } catch (...) {
      NSC_LOG_ERROR("Failed to get pressure metrics");
    }
  }

  if (levels->publishes("uptime")) {
    try {
      PB::Metrics::MetricsBundle *section = bundle->add_children();
      section->set_key("uptime");
      describe(section, "How long the machine has been up");
      unsigned long long value = nscpGetTickCount64();
      if (value == 0) value = GetTickCount();
      value /= 1000;

      boost::posix_time::ptime now = nscp_time::now(timezone_);
      boost::posix_time::ptime epoch(boost::gregorian::date(1970, 1, 1));
      boost::posix_time::ptime boot = now - boost::posix_time::time_duration(0, 0, value);

      metric(section, "ticks.raw").help("Time since the machine booted").unit("seconds").gauge(value);
      // Historically the same number as ticks.raw, not the boot timestamp its
      // name suggests. Kept as it is because dashboards and Graphite trees read
      // the key; the help says what the value really is.
      metric(section, "boot.raw").help("Time since the machine booted, the same value as ticks.raw").unit("seconds").gauge(value);
      metric(section, "uptime").help("Time since the machine booted, human readable").info(str::format::itos_as_time(value * 1000));
      metric(section, "boot").help("When the machine booted, human readable").info(str::format::format_date(boot));
    } catch (...) {
      NSC_LOG_ERROR("Failed to getch memory metrics: ");
    }
  }

  if (levels->publishes("metrics")) {
    try {
      PB::Metrics::MetricsBundle *section = bundle->add_children();
      section->set_key("metrics");
      describe(section, "Performance counters the agent samples, plus the machine's handle, thread and process counts");

      const pdh_thread::counter_meta_map meta = collector->get_counter_meta();
      // A counter configured with instances publishes one key per instance. The
      // key stays exactly that; the label is what lets the instances of one
      // counter be queried as a family, which is the whole reason an operator
      // configures a wildcard counter in the first place.
      const pdh_thread::dimension_hash dimensions = collector->get_metric_dimensions();
      for (const pdh_thread::metrics_hash::value_type &e : collector->get_metrics()) {
        const pdh_thread::dimension_hash::const_iterator dim = dimensions.find(e.first);
        add_visitor adder(section, e.first, meta_for(meta, e.first), dim == dimensions.end() ? pdh_thread::dimension() : dim->second);
        boost::apply_visitor(adder, e.second);
      }
    } catch (...) {
      NSC_LOG_ERROR("Failed to getch memory metrics: ");
    }
  }

  if (levels->publishes("network")) {
    const auto net = collector->get_network();
    if (!net.empty()) {
      PB::Metrics::MetricsBundle *section = bundle->add_children();
      section->set_key("network");
      // One entry per adapter: see metrics_adapters() for why the collector's
      // list cannot be published as it is.
      const std::vector<const network_check::network_interface *> adapters = network_check::metrics_adapters(net);
      for (const network_check::network_interface *adapter : adapters) {
        adapter->build_metrics(section);
      }
      // system.network.total.*, after every adapter so the keys the section
      // had keep their places, and labelled nic="total" like the CPU
      // section's total. Summed over the same de-duplicated adapters, so an
      // adapter both WMI classes report is counted once.
      network_check::network_interface total;
      if (network_check::metrics_total(adapters, total)) total.build_rate_metrics(section);
    }
  }

  if (levels->publishes("temperature")) {
    const auto temps = collector->get_temperature();
    if (!temps.empty()) {
      PB::Metrics::MetricsBundle *section = bundle->add_children();
      section->set_key("temperature");
      for (const temperature_check::zones_type::value_type &v : temps) {
        v.build_metrics(section);
      }
    }
  }

  if (levels->publishes("cpu_frequency")) {
    try {
      const auto cpu_frequencies = collector->get_cpu_frequency();
      if (!cpu_frequencies.empty()) {
        PB::Metrics::MetricsBundle *section = bundle->add_children();
        section->set_key("cpu_frequency");
        for (const cpu_frequency_check::cpus_type::value_type &v : cpu_frequencies) {
          v.build_metrics(section);
        }
      }
    } catch (...) {
      NSC_LOG_ERROR("Failed to get CPU frequency metrics");
    }
  }

  if (levels->publishes("battery")) {
    try {
      const auto batteries = collector->get_battery();
      if (!batteries.empty()) {
        PB::Metrics::MetricsBundle *section = bundle->add_children();
        section->set_key("battery");
        for (const battery_check::batteries_type::value_type &v : batteries) {
          v.build_metrics(section);
        }
      }
    } catch (...) {
      NSC_LOG_ERROR("Failed to get battery metrics");
    }
  }

  if (levels->publishes("os_updates")) {
    try {
      const auto updates = collector->get_os_updates();
      if (updates.fetch_succeeded) {
        PB::Metrics::MetricsBundle *section = bundle->add_children();
        section->set_key("os_updates");
        updates.build_metrics(section);
      }
    } catch (...) {
      NSC_LOG_ERROR("Failed to get OS updates metrics");
    }
  }

  if (levels->publishes("process_history")) {
    try {
      const auto history = collector->get_process_history();
      if (!history.empty()) {
        PB::Metrics::MetricsBundle *section = bundle->add_children();
        section->set_key("process_history");
        describe(section, "Which processes the collector has seen since the agent started");
        long long running = 0;
        for (const process_history_check::process_record &rec : history) {
          rec.build_metrics(section);
          if (rec.currently_running) ++running;
        }
        metric(section, "count").help("Distinct executables seen since the agent started").gauge(static_cast<long long>(history.size()));
        metric(section, "running").help("Of those, the ones running right now").gauge(running);
        metric(section, "unique_processes").help("Distinct executables seen since the agent started").gauge(static_cast<long long>(history.size()));
      }
    } catch (...) {
      NSC_LOG_ERROR("Failed to get process history metrics");
    }
  }

  if (levels->publishes("realtime")) {
    try {
      const auto filter_counts = collector->get_realtime_filter_counts();
      if (!filter_counts.empty()) {
        PB::Metrics::MetricsBundle *section = bundle->add_children();
        section->set_key("realtime");
        describe(section, "How often each configured real-time filter has matched");
        for (const auto &e : filter_counts) {
          // `<alias>.fired` and `<alias>.errors`, both only growing while the
          // agent runs, so a scraper may rate() them to see how often a filter
          // is firing or failing.
          const bool errors = e.first.size() > 7 && e.first.compare(e.first.size() - 7, 7, ".errors") == 0;
          metric(section, e.first)
              .help(errors ? "Errors this real-time filter has hit since the agent was started"
                           : "Times this real-time filter has matched since the agent was started")
              .counter(e.second);
        }
      }
    } catch (...) {
      NSC_LOG_ERROR("Failed to get realtime filter metrics");
    }
  }

  // Off sections were skipped above, but a summary is cut down here, from what
  // the full section would have been: it can only remove, so it can never
  // publish a key full does not.
  nscapi::metrics_level::apply(*levels, bundle, metrics_summarisable);
}
