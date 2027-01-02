// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckSystem.h"

#include <boost/date_time/gregorian/gregorian.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <boost/program_options.hpp>
#include <facts/host_facts.hpp>
#include <facts/network_facts.hpp>
#include <facts/service_facts.hpp>
#include <discovery/presence.hpp>
#include <facts/software_facts.hpp>
#include <fstream>
#include <locale>
#include <map>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscp_time.hpp>
#include <set>
#include <str/format.hpp>
#include <vector>

#include "check_battery.h"
#include "check_cpu.h"
#include "check_cpu_frequency.h"
#include "check_cpu_utilization.h"
#include "check_hardware.h"
#include "check_hostname.h"
#include "check_installed_software.h"
#include "check_kernel_memory.h"
#include "check_kernel_stats.h"
#include "check_load.h"
#include "check_memory.h"
#include "check_network.h"
#include "check_os_updates.h"
#include "check_os_version.h"
#include "check_pagefile.h"
#include "check_pending_reboot.h"
#include "check_pressure.h"
#include "check_process.h"
#include "check_process_history.h"
#include "check_sensors.h"
#include "check_service.h"
#include "check_swap_io.h"
#include "check_temperature.h"
#include "check_uptime.h"
#include "collector_source.h"
#include "pressure.h"
#include "system_facts.h"
#include "system_metrics.h"

namespace sh = nscapi::settings_helper;
namespace po = boost::program_options;

namespace {

// One key per child bundle fetchMetrics publishes under `system`, named after
// the bundle ([/settings/system/unix/metrics]).
// clang-format off
const nscapi::metrics_level::section_key metrics_sections[] = {
  {"cpu", "CPU METRICS",
   "Level for system.cpu, CPU time over the last 5 minutes per core and in total, and the time spent in each mode (user, nice, system, idle "
   "and, on Linux, iowait, irq, softirq and steal) since boot. summary keeps the total row (system.cpu.total.*) and drops the per-core rows."},
  {"mem", "MEMORY METRICS",
   "Level for system.mem, physical, cached and swap memory. It has no per-instance samples, so summary is the same as full."},
  {"pressure", "PRESSURE METRICS",
   "Level for system.pressure, pressure stall information per resource (cpu, memory, io) and major page faults. The resources are different "
   "things rather than instances that add up, so summary is the same as full."},
  {"uptime", "UPTIME METRICS",
   "Level for system.uptime, time since boot and, on Linux, when the machine booted. It has no per-instance samples, so summary is the same "
   "as full."},
  {"cpu_frequency", "CPU FREQUENCY METRICS",
   "Level for system.cpu_frequency, the clock frequency of each core. There is no aggregate to keep, so summary is the same as full."},
  {"temperature", "TEMPERATURE METRICS",
   "Level for system.temperature, the temperature of each thermal zone. There is no aggregate to keep, so summary is the same as full."},
  {"battery", "BATTERY METRICS",
   "Level for system.battery, the state of each battery and the mains. There is no aggregate to keep, so summary is the same as full."},
  {"network", "NETWORK METRICS",
   "Level for system.network, traffic per interface plus system.network.total.{received,sent,total}: the traffic entering and leaving the host, counted "
   "once. That is the sum over the interfaces backed by a device of their own (a NIC, physical or a hypervisor's): a bond, bridge, VLAN, veth "
   "pair or tunnel carries bytes one of those has already counted, and the loopback's never leave the host. A host with no such interface (a "
   "container) sums every interface except the loopback instead. The total is published at full and at summary; summary keeps only it and drops "
   "the per-interface rows. It is left out when the loopback is the only interface, and when an interface is itself named total."},
  {"process_history", "PROCESS HISTORY METRICS",
   "Level for system.process_history (published only while 'process history' is on). summary keeps the count and running totals and drops the "
   "per-executable rows."},
  {"load", "LOAD AVERAGE METRICS",
   "Level for system.load, the load average over 1, 5 and 15 minutes. It has no per-instance samples, so summary is the same as full."},
  {"kernel", "KERNEL COUNTER METRICS",
   "Level for system.kernel, what /proc/stat counts for the whole system: context switches, forks, interrupts, and the tasks running and "
   "blocked (Linux only). It has no per-instance samples, so summary is the same as full."},
  {"meminfo", "MEMINFO METRICS",
   "Level for system.meminfo, every line of /proc/meminfo under the kernel's own name for it (Linux only). It has no per-instance samples, "
   "so summary is the same as full."},
  {"os", "OPERATING SYSTEM METRICS",
   "Level for system.os, the kernel (name, release, build, architecture, host name) and the distribution, as strings. It has no per-instance "
   "samples, so summary is the same as full."},
};
// clang-format on

// The sections whose summary drops per-instance samples. Every other section
// has no aggregate to fall back on, and summary publishes it in full.
const std::set<std::string> metrics_summarisable = {"cpu", "network", "process_history"};

}  // namespace

/**
 * New version of the load call.
 * Start the background collector thread and let it run until unloadModule() is called.
 * @return true
 */
bool CheckSystem::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode) {
  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
  settings.set_alias("system", alias, "unix");
  std::map<std::string, std::string> service_tags;
  bool facts_os = false;
  bool facts_hardware = false;
  bool facts_network_interfaces = false;
  bool facts_software_installed = false;
  bool facts_services_installed = false;
  bool diagnostics_services = false;
  bool diagnostics_errors = false;

  // Start the CPU collector thread. On a reload the previous collector is
  // still running; stop it before it is replaced. Publish the replacement
  // atomically and configure it through the local copy: a check running right
  // now holds its own reference to whichever instance it read, so the old one
  // dies when that check returns rather than under it.
  if (const std::shared_ptr<pdh_thread> previous = std::atomic_load(&collector_)) previous->stop();
  const std::shared_ptr<pdh_thread> fresh = std::make_shared<pdh_thread>();
  std::atomic_store(&collector_, fresh);
  fresh->set_core(get_core(), get_id());
  fresh->set_path(settings.alias().get_settings_path("real-time/cpu"), settings.alias().get_settings_path("real-time/memory"),
                  settings.alias().get_settings_path("real-time/process"));
  fresh->set_settings_path(settings.alias().get_settings_path(""));

  // clang-format off
  settings.alias().add_path_to_settings()
    ("Unix system", "Section for system checks and system settings")

    ("real-time/cpu", sh::fun_values_path([this, fresh] (auto key, auto value) { fresh->add_realtime_cpu_filter(nscapi::settings_proxy::create(get_id(), get_core()), key, value); }),
        "Realtime cpu filters", "A set of filters to use in real-time mode",
        "FILTER", "For more configuration options add a dedicated section")

    ("real-time/memory", sh::fun_values_path([this, fresh] (auto key, auto value) { fresh->add_realtime_mem_filter(nscapi::settings_proxy::create(get_id(), get_core()), key, value); }),
        "Realtime memory filters", "A set of filters to use in real-time mode",
        "FILTER", "For more configuration options add a dedicated section")

    ("real-time/process", sh::fun_values_path([this, fresh] (auto key, auto value) { fresh->add_realtime_proc_filter(nscapi::settings_proxy::create(get_id(), get_core()), key, value); }),
        "Realtime process filters", "A set of filters to use in real-time mode",
        "FILTER", "For more configuration options add a dedicated section")

    ("service-tags", sh::string_map_path(&service_tags),
        "Service tags", "Services to surface as host tags: each key is a systemd unit name (a launchd label on macOS) and each value the tag to publish. When the service exists and is active (running, on macOS) the tag is published as <tag>=enabled (removed otherwise). Example: postgresql=postgres",
        "UNIT", "The tag to publish when this unit is active")
    ;

  settings.alias().add_key_to_settings()
    .add_string("default buffer length", sh::string_key(&fresh->default_buffer_size, "1h"),
        "Default buffer time", "Used to define the default size of range buffer checks (ie. CPU).")
    .add_bool("process history", sh::bool_key(&fresh->process_history_enabled, false),
        "Track process history", "Enable tracking of process history for use with the check_process_history and check_process_history_new commands.")
    ;
  // clang-format on

  // clang-format off
  settings.alias().add_key_to_settings("diagnostics")
    .add_bool("processes", sh::bool_key(&fresh->diagnostics_processes, false),
        "PROCESS TABLES",
        "Produce the processes.top_cpu and processes.top_memory diagnostics tables: the processes using the most CPU over the last second and "
        "the ones with the largest resident memory, with their name, pid, CPU share, working set and private (unshared) memory - never their "
        "command line. Kept with a failed check and served on /api/v2/diagnostics while [/settings/core/failed checks] capture diagnostics is "
        "on. Turns on the sampling it needs: the collector reads /proc/<pid>/stat and statm of every process once a second while this is on, "
        "and nothing while it is off. Linux only; on macOS the tables report that they are not supported.")
    .add_bool("services", sh::bool_key(&diagnostics_services, false),
        "SERVICES IN TROUBLE",
        "Produce the services.problems and services.events diagnostics tables. services.problems lists the systemd services that failed, are "
        "waiting to be restarted, were restarted automatically (NRestarts) or whose last run did not succeed, with their state, exit status, "
        "executable (ExecStart's path, never its arguments), user, start time and restart count; it is re-read every 30 seconds with two bounded "
        "systemctl calls, which read the services that look troubled every time and every running one (for its restart count) every five "
        "minutes. services.events holds the service manager's journal messages for a unit that failed, exited or is being restarted, "
        "with when, the service, and the message. Kept with a failed check and served on /api/v2/diagnostics while [/settings/core/failed checks] "
        "capture diagnostics is on. Run on a thread of its own, the journal read every 10 seconds from where the last read stopped; at start the "
        "events are filled from the last ten minutes. Needs systemd: a host without it produces neither table.")
    .add_bool("errors", sh::bool_key(&diagnostics_errors, false),
        "JOURNAL ERRORS",
        "Produce the eventlog.errors diagnostics table: the last journal entries at priority err or worse, with when, the unit that wrote them "
        "(or kernel), the syslog identifier, the level and the message - which programs fill with whatever they like. Kept with a failed check "
        "and served on /api/v2/diagnostics while [/settings/core/failed checks] capture diagnostics is on. Read with journalctl every 10 seconds "
        "on a thread of its own, the last 50 kept; at start it is filled from the last ten minutes. The agent must be able to read the system "
        "journal (root, or the adm or systemd-journal group). Needs systemd: a host without it produces no table.")
    ;

  settings.alias().add_key_to_settings("facts")
    .add_bool("os", sh::bool_key(&facts_os, false),
        "OS FACTS",
        "Collect the `os` fact set: the OS family, the distribution and its release, the kernel version and build, the CPU architecture, whether the host is "
        "virtualized, the DNS domain it is in and the time zone. Cheap - every value is read from uname, /etc/os-release and /sys/class/dmi/id (uname and sysctl "
        "on macOS), and nothing is collected while this is off.")

    .add_bool("hardware", sh::bool_key(&facts_hardware, false),
        "HARDWARE FACTS",
        "Collect the `hardware` fact set: the system manufacturer and model as the firmware reports them (/sys/class/dmi/id; Apple and hw.model on macOS), the number of online "
        "processors and the installed memory in whole GB, and on Linux the SMBIOS system UUID (`smbios_uuid`), the key that joins this host to its "
        "virtual machine record on a hypervisor. The UUID is read from the SMBIOS table, which only root may read, and never inside a container, "
        "which would see its host's. A host whose kernel exposes no DMI - a container, a board without SMBIOS - reports the "
        "sizes and omits the vendor, model and UUID.")

    .add_bool(network_facts::id_interfaces, sh::bool_key(&facts_network_interfaces, false),
        "NETWORK INTERFACES FACTS",
        "Collect the `network.interfaces` fact set: one record per network interface except the loopback - its kernel name (the record id, the same "
        "value check_network calls `name`), the hardware address, the link state, the negotiated speed and the IPv4 and IPv6 addresses on it. No "
        "traffic counters: those are monitoring, and live in check_network. Cheap - read from /sys/class/net (the kernel's interface list on macOS) and getifaddrs, nothing forks - and "
        "re-read every facts round, because addresses change with a DHCP lease.")

    .add_bool(service_facts::id_installed, sh::bool_key(&facts_services_installed, false),
        "INSTALLED SERVICES FACTS",
        "Collect services.installed: installed systemd service units (including disabled units and templates), plus loaded instances and transient "
        "services. Names match check_service, without .service. Records contain name, description and native startup type, never state, process "
        "metrics, accounts or command lines. Runs bounded systemctl queries every facts round except startup. Failures retain the previous "
        "inventory; Linux hosts without systemd report an error. Not yet supported on macOS. Limited to 2500 records with a truncation error.")

    .add_bool(software_facts::id_installed, sh::bool_key(&facts_software_installed, false),
        "INSTALLED SOFTWARE FACTS",
        "Collect the `software.installed` fact set: one record per installed package - its name (the record id, the same value "
        "check_installed_software calls `name`), version, maintainer, architecture, install date and size. The list comes from the host's own package "
        "manager (dpkg, rpm or pacman; on macOS the installer receipts, application bundles and Homebrew, read without forking), through the same "
        "query check_installed_software runs, so it costs one forked query per facts round - hourly "
        "by default. The largest set there is: a package list runs to thousands of records, and it is truncated (with an error saying so) past the "
        "point where it would not fit the facts document.")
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

  // Cache the configured timezone (issue #365). Mirrors the per-module
  // pattern used elsewhere (e.g. WEBServer "allowed hosts").
  settings.alias()
      .add_parent("/settings/default")
      .add_key_to_settings()
      .add_string("timezone", sh::string_key(&timezone_, "local"), "Timezone",
                  "Timezone used to render dates such as boot time. Accepts 'local' (default), 'utc', or any POSIX TZ string parseable by Boost.Date_time "
                  "(e.g. 'MST-07' or 'EST-05EDT,M3.2.0,M11.1.0').",
                  true);

  settings.register_all();
  settings.notify();

  fresh->add_samples(nscapi::settings_proxy::create(get_id(), get_core()));

  // The collector above is stopped and replaced on every load, a reload
  // included, so it has to be started again here or check_cpu and check_memory
  // read an empty collector until the service is restarted.
  if (mode != NSCAPI::dontStart) {
    fresh->start();
  }

  // The systemd diagnostics run on a thread of their own; a reload stops the
  // running one before its replacement (or none) is published, so a section
  // switched off is absent from the next round.
  if (const std::shared_ptr<systemd_diagnostics::collector> previous = std::atomic_load(&diagnostics_)) previous->stop();
  std::shared_ptr<systemd_diagnostics::collector> diagnostics;
  if (diagnostics_services || diagnostics_errors) diagnostics = std::make_shared<systemd_diagnostics::collector>(diagnostics_services, diagnostics_errors);
  std::atomic_store(&diagnostics_, diagnostics);
  if (diagnostics && mode != NSCAPI::dontStart) diagnostics->start();

  // Which fact sets fetchFacts builds is configuration, so it is re-read on
  // every load, a reload included - turning a set off has to take effect
  // without a restart, and the core drops a set a producer stops returning.
  facts_os_.store(facts_os);
  facts_hardware_.store(facts_hardware);
  facts_network_interfaces_.store(facts_network_interfaces);
  facts_software_installed_.store(facts_software_installed);
  facts_services_installed_.store(facts_services_installed);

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

    // Publish one tag per configured [/settings/system/unix/service-tags]
    // entry (service -> tag): <tag>=enabled when the service is active,
    // removed otherwise so stopped services clear their tag on the next load.
    // A single bulk query (`systemctl show`, `launchctl print system`)
    // answers every mapping at once, rather than forking per service on the
    // startup path.
    std::vector<std::string> units;
    for (const auto &entry : service_tags) {
      if (!entry.first.empty() && !entry.second.empty()) units.push_back(entry.first);
    }
    const std::set<std::string> active = checks::check_svc_filter::active_units(units);
    for (const auto &entry : service_tags) {
      if (entry.first.empty() || entry.second.empty()) continue;
      get_core()->set_tag(entry.second, active.count(entry.first) ? "enabled" : "");
    }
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
  if (collector) {
    collector->stop();
    std::atomic_store(&collector_, std::shared_ptr<pdh_thread>());
  }
  if (const std::shared_ptr<systemd_diagnostics::collector> diagnostics = std::atomic_load(&diagnostics_)) {
    diagnostics->stop();
    std::atomic_store(&diagnostics_, std::shared_ptr<systemd_diagnostics::collector>());
  }
  return true;
}

void CheckSystem::check_service(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  checks::check_service(request, response);
}
void CheckSystem::check_memory(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_memory::check_memory(get_collector(), request, response);
}
void CheckSystem::check_process(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_proc::check_process(request, response);
}
void CheckSystem::check_cpu(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  checks::check_cpu(get_collector(), request, response);
}
void CheckSystem::check_load(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  load_check::check_load(request, response);
}
void CheckSystem::check_cpu_utilization(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  cpu_utilization_check::check_cpu_utilization(request, response);
}
void CheckSystem::check_kernel_stats(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  kernel_stats_check::check_kernel_stats(request, response);
}
void CheckSystem::check_swap_io(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  swap_io_check::check_swap_io(request, response);
}
void CheckSystem::check_pressure(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  pressure_check::check_pressure(request, response);
}
void CheckSystem::check_uptime(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  checks::check_uptime(request, response, timezone_);
}
void CheckSystem::check_pagefile(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_page::check_pagefile(get_collector(), request, response);
}
void CheckSystem::check_os_version(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  os_version::check_os_version(request, response);
}
void CheckSystem::check_os_updates(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  os_updates::check_os_updates(request, response);
}
void CheckSystem::check_installed_software(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  installed_software::check_installed_software(request, response);
}
void CheckSystem::check_hostname(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  hostname_check::check_hostname(request, response);
}
void CheckSystem::check_pending_reboot(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  pending_reboot_check::check_pending_reboot(request, response);
}
void CheckSystem::check_hardware(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  hardware_check::check(request, response);
}
void CheckSystem::check_kernel_memory(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  kernel_memory_check::check_kernel_memory(request, response);
}
void CheckSystem::check_cpu_frequency(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  cpu_frequency_check::check_cpu_frequency(request, response);
}
void CheckSystem::check_temperature(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  temperature_check::check_temperature(request, response);
}
void CheckSystem::check_sensors(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  sensors_check::check_sensors(request, response);
}
void CheckSystem::check_battery(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  battery_check::check_battery(request, response);
}
void CheckSystem::check_network(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  network_check::check_network(get_collector(), request, response);
}
void CheckSystem::check_process_history(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  process_history_check::check_process_history(get_collector(), request, response);
}
void CheckSystem::check_process_history_new(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  process_history_check::check_process_history_new(get_collector(), request, response);
}

void CheckSystem::fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response) {
  if (request.probe() == "host.software") {
    // The package-manager reader behind check_installed_software and
    // software.installed.
    presence::describe_software(software_facts::gather(), response);
  } else if (request.probe() == "host.services") {
    // The systemd units check_service reads (launchd on macOS), with state.
    presence::describe_services(presence::services(), response);
  }
}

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
    const host_facts::snapshot snap = facts_cache_.get(request.reason(), []() { return system_facts::gather(); });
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
    // Every round as well, and for the same reason: packages are installed and
    // removed under a running agent, which is most of the point of having an
    // inventory. It is the most expensive set here - one forked package
    // manager query - but a facts round is hourly by default and nothing waits
    // on it.
    try {
      software_facts::publish(software_facts::gather(), std::time(nullptr), response);
    } catch (const std::exception &e) {
      // The set keeps what the core already holds. An empty list would say
      // this host has no software installed, which is never what a failed
      // package query means.
      response.error(software_facts::set_software, std::string("Failed to enumerate installed software: ") + e.what());
    }
  }
}

void CheckSystem::fetchDiagnostics(PB::Diagnostics::DiagnosticsMessage *response) {
  // Cheap by contract: the collector ranked the processes on its own thread;
  // this copies the last result. Nothing while the section is off, which is
  // how the core learns it was switched off.
  const std::shared_ptr<pdh_thread> collector = get_collector();
  if (collector && collector->diagnostics_processes) process_tables::add_sections(response, collector->get_process_tables());
  // The services and journal tables: what the diagnostics thread last read.
  if (const std::shared_ptr<systemd_diagnostics::collector> diagnostics = std::atomic_load(&diagnostics_)) diagnostics->add_sections(response);
}

void CheckSystem::fetchMetrics(PB::Metrics::MetricsMessage::Response *response) {
  using nscapi::metrics::core_label;
  using nscapi::metrics::describe;
  using nscapi::metrics::for_instance;
  using nscapi::metrics::instance_scope;
  using nscapi::metrics::metric;

  // One copy for the whole round: a reload swapping the policy meanwhile
  // takes effect on the next one.
  const std::shared_ptr<const nscapi::metrics_level::policy> levels = metrics_levels_.get();
  if (!levels->publishes_anything()) return;

  PB::Metrics::MetricsBundle *bundle = response->add_bundles();
  bundle->set_key("system");
  metric(bundle, "refresh_interval").help("How often the background collector samples the system").unit("seconds").gauge(1);

  const std::shared_ptr<pdh_thread> collector_ = get_collector();
  if (!collector_) return;

  // The lines of /proc/stat that are not a CPU row, read once for the two
  // sections that publish them. Empty where the platform has no such table.
  system_metrics::kernel_sample kernel;
  if (levels->publishes("uptime") || levels->publishes("kernel")) {
    try {
      kernel = system_metrics::read_kernel_sample();
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to read the kernel counters: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to read the kernel counters");
    }
  }

  if (levels->publishes("cpu")) {
    // CPU metrics: system.cpu.<core>.{idle,user,kernel,total}
    try {
      PB::Metrics::MetricsBundle *cpu = bundle->add_children();
      cpu->set_key("cpu");
      describe(cpu, "CPU time over the last 5 minutes, per core and totalled");
      if (collector_->has_cpu_data()) {
        const auto vals = collector_->get_cpu_load(5);
        for (const auto &v : vals) {
          const load_entry &load = v.second;
          std::string name = v.first;
          // Normalize "core 0" -> "core_0" (web UI prefers underscore-separated keys)
          std::replace(name.begin(), name.end(), ' ', '_');
          // The key keeps that per-core spelling; the label carries the core on
          // its own, so `sum by (core)` has something to group on and the Windows
          // `core 0` / Linux `core_0` split stays out of the label value.
          const instance_scope c = for_instance(cpu, name, "core", core_label(name));
          c.metric("idle").help("Share of CPU time spent idle").unit("percent").gauge(load.idle);
          c.metric("user").help("Share of CPU time spent in user space").unit("percent").gauge(load.user);
          c.metric("kernel").help("Share of CPU time spent in the kernel").unit("percent").gauge(load.kernel);
          c.metric("total").help("Share of CPU time spent doing anything but idling").unit("percent").gauge(load.user + load.kernel);
        }
        // The same time as counters, for rate(). There is no total on macOS,
        // where each core's count wraps on its own.
        const std::map<std::string, collector_source::cpu_times> cpu_times = collector_source::read_cpu_times();
        for (const collector_calc::cpu_seconds &s : collector_calc::to_cpu_seconds(cpu_times, collector_source::ticks_per_second())) {
          const std::string name = s.core < 0 ? "total" : "core_" + std::to_string(s.core);
          const instance_scope c = for_instance(cpu, name, "core", core_label(name));
          c.metric("user_seconds").help("CPU time spent in user space since boot").unit("seconds").counter(s.user);
          c.metric("kernel_seconds").help("CPU time spent in the kernel since boot").unit("seconds").counter(s.kernel);
          c.metric("idle_seconds").help("CPU time spent idle since boot, not counting the time spent waiting for I/O").unit("seconds").counter(s.idle);
        }
        // And mode by mode, with nothing added up: system.cpu.<core>.time.<mode>
        system_metrics::build_cpu_time_metrics(cpu, system_metrics::to_cpu_mode_seconds(cpu_times, collector_source::ticks_per_second(), &cpu_time_held_));
      }
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch cpu metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch cpu metrics");
    }
  }

  if (levels->publishes("mem")) {
    // Memory metrics: system.mem.{physical,cached,swap}.{total,avail,used,%}
    try {
      PB::Metrics::MetricsBundle *mem = bundle->add_children();
      mem->set_key("mem");
      describe(mem, "Memory as the kernel accounts for it");
      if (collector_->has_memory_data()) {
        const memory_info m = collector_->get_memory(1);
        auto add_mem_section = [&](const std::string &prefix, unsigned long long total, unsigned long long avail) {
          const unsigned long long used = total > avail ? total - avail : 0;
          metric(mem, prefix + ".total").help("Total " + prefix + " memory").unit("bytes").gauge(total);
          metric(mem, prefix + ".avail").help("Free " + prefix + " memory").unit("bytes").gauge(avail);
          metric(mem, prefix + ".used").help("Used " + prefix + " memory").unit("bytes").gauge(used);
          // The key already ends in `%`, which sanitises to `_percent`, so the
          // unit adds a `# UNIT` line without renaming anything.
          metric(mem, prefix + ".%").help("Share of " + prefix + " memory in use").unit("percent").gauge(str::format::calc_pct_round(used, total));
        };
        add_mem_section("physical", m.physical.total, m.physical.free);
        add_mem_section("cached", m.cached.total, m.cached.free);
        add_mem_section("swap", m.swap.total, m.swap.free);
        swap_io_check::swap_sample swapped;
        std::string swap_error;
        if (swap_io_check::read_swap_sample(swapped, swap_error)) {
          metric(mem, "swap.in").help("Bytes swapped in since boot").unit("bytes").counter(swapped.counters.pswpin * swapped.page_size);
          metric(mem, "swap.out").help("Bytes swapped out since boot").unit("bytes").counter(swapped.counters.pswpout * swapped.page_size);
        }
      }
      // States only some kernels track (Darwin: wired and compressed). Read
      // live rather than averaged, like the other gauges above, and absent
      // where the kernel has no such state rather than reported as 0.
      for (const auto &extra : collector_source::read_memory_extras()) {
        if (extra.first == "wired") {
          metric(mem, "wired").help("Memory the kernel has wired down and cannot page out").unit("bytes").gauge(extra.second);
        } else if (extra.first == "compressed") {
          metric(mem, "compressed").help("Memory held in compressed form by the memory compressor").unit("bytes").gauge(extra.second);
        }
      }
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch memory metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch memory metrics");
    }
  }

  if (levels->publishes("pressure")) {
    // Pressure metrics: system.pressure.<resource>.{some,full}_{avg10,avg60,avg300,stall_seconds}
    // and system.pressure.major_faults. Read live: the kernel already averages
    // the stall figures, and a source this kernel does not have is left out.
    try {
      pressure::build_pressure_metrics(bundle, pressure::read_pressure());
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch pressure metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch pressure metrics");
    }
  }

  if (levels->publishes("uptime")) {
    // Uptime metrics: system.uptime.{uptime,boot,ticks.raw,boot.raw}
    try {
      PB::Metrics::MetricsBundle *up = bundle->add_children();
      up->set_key("uptime");
      describe(up, "How long the machine has been up");
      double uptime_secs = 0;
      std::string uptime_error;
      if (checks::read_uptime_seconds(uptime_secs, uptime_error)) {
        const auto value = static_cast<unsigned long long>(uptime_secs);
        const boost::posix_time::ptime now = nscp_time::now(timezone_);
        const boost::posix_time::ptime boot = now - boost::posix_time::time_duration(0, 0, static_cast<long>(value));
        metric(up, "ticks.raw").help("Time since the machine booted").unit("seconds").gauge(value);
        // Historically the same number as ticks.raw, not the boot timestamp its
        // name suggests. Kept as it is because dashboards and Graphite trees read
        // the key; the help says what the value really is.
        metric(up, "boot.raw").help("Time since the machine booted, the same value as ticks.raw").unit("seconds").gauge(value);
        metric(up, "uptime").help("Time since the machine booted, human readable").info(str::format::itos_as_time(value * 1000));
        metric(up, "boot").help("When the machine booted, human readable").info(str::format::format_date(boot));
      }
      // The kernel's own record of the boot, which does not move by a second
      // between two readings the way "now minus the uptime" does.
      if (kernel.boot_time) {
        metric(up, "boot_time").help("When the machine booted, in seconds since the Unix epoch").unit("seconds").gauge(kernel.boot_time.value());
      }
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch uptime metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch uptime metrics");
    }
  }

  if (levels->publishes("cpu_frequency")) {
    // CPU frequency metrics: system.cpu_frequency.<core>.{current_mhz,max_mhz,frequency_pct}
    try {
      cpu_frequency_check::build_cpu_frequency_metrics(bundle);
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch cpu frequency metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch cpu frequency metrics");
    }
  }

  if (levels->publishes("temperature")) {
    // Temperature metrics: system.temperature.<sensor>.temperature
    try {
      temperature_check::build_temperature_metrics(bundle);
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch temperature metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch temperature metrics");
    }
  }

  if (levels->publishes("battery")) {
    // Battery metrics: system.battery.<name>.{charge,health,status}
    try {
      battery_check::build_battery_metrics(bundle);
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch battery metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch battery metrics");
    }
  }

  if (levels->publishes("network")) {
    // Network metrics: system.network.<iface>.{received,sent,total,status}
    try {
      if (collector_) network_check::build_network_metrics(bundle, collector_->get_network());
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch network metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch network metrics");
    }
  }

  if (levels->publishes("process_history")) {
    // Process history metrics: system.process_history.{<exe>.*,count,running}
    try {
      if (collector_ && collector_->has_process_history()) process_history_check::build_process_history_metrics(bundle, collector_->get_process_history());
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch process history metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch process history metrics");
    }
  }

  if (levels->publishes("load")) {
    // Load average metrics: system.load.{load1,load5,load15}
    try {
      system_metrics::load_sample load;
      if (system_metrics::read_load(load)) system_metrics::build_load_metrics(bundle, load);
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch load metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch load metrics");
    }
  }

  if (levels->publishes("kernel")) {
    // Kernel counter metrics: system.kernel.{context_switches,forks,interrupts,procs_running,procs_blocked}
    try {
      system_metrics::build_kernel_metrics(bundle, kernel);
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch kernel metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch kernel metrics");
    }
  }

  if (levels->publishes("meminfo")) {
    // Meminfo metrics: system.meminfo.<Name>
    try {
      system_metrics::build_meminfo_metrics(bundle, system_metrics::read_meminfo());
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch meminfo metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch meminfo metrics");
    }
  }

  if (levels->publishes("os")) {
    // Operating system metrics: system.os.{sysname,release,version,machine,nodename,distribution,...}
    try {
      system_metrics::uname_info identity;
      system_metrics::read_uname(identity);
      system_metrics::build_os_metrics(bundle, identity, os_version::read_os_release());
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to fetch os metrics: ") + e.what());
    } catch (...) {
      NSC_LOG_ERROR("Failed to fetch os metrics");
    }
  }

  // Off sections were skipped above, but a summary is cut down here, from what
  // the full section would have been: it can only remove, so it can never
  // publish a key full does not.
  nscapi::metrics_level::apply(*levels, bundle, metrics_summarisable);
}
