// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckHyperV.h"

#include <chrono>
#include <ctime>
#include <map>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <str/utf8.hpp>
#include <string>
#include <vector>
#include <win/com_helpers.hpp>
#include <win/pdh/pdh_interface.hpp>
#include <win/pdh/pdh_object_gather.hpp>
#include <win/wmi/wmi_query.hpp>

#include "check_hyperv_host.hpp"
#include "check_hyperv_internal.hpp"
#include "check_hyperv_switches.hpp"
#include "check_hyperv_vms.hpp"
#include "hyperv_facts.hpp"

namespace sh = nscapi::settings_helper;

namespace {
// How long fetchMetrics leaves the host counters alone after they failed to
// resolve. Resolving two objects that do not exist walks every counter-name
// fallback, and a host without the role never grows them.
const std::chrono::minutes kHostRetryBackoff(5);
}  // namespace

bool CheckHyperV::loadModuleEx(const std::string &alias, NSCAPI::moduleLoadMode) {
  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
  settings.set_alias("hyperv", alias);

  bool vm_metrics = false;
  // clang-format off
  settings.alias().add_key_to_settings()
    .add_bool("vm metrics", sh::bool_key(&vm_metrics, false),
        "VIRTUAL MACHINE METRICS",
        "Publish per-virtual-machine metrics in the `hyperv` metrics bundle: state, running, heartbeat, uptime, cpu_load, memory_assigned, "
        "vcpus and snapshots for every VM, plus vms.total and vms.running. They come from a background thread that walks the "
        "root\\virtualization\\v2 WMI namespace once a minute (the queries check_hyperv_vms runs), whether or not anything reads the "
        "metrics, so it is off by default and no thread is started while it is off. The host counters (vms.health_ok, "
        "vms.health_critical, logical_processors, virtual_processors, partitions) are published either way: they are one local PDH "
        "sample per metrics interval and are not read again for five minutes on a host where they do not exist.")
    ;
  // clang-format on

  bool facts_vms = false;
  // clang-format off
  settings.alias().add_key_to_settings("facts")
    .add_bool(hyperv_facts::id_vms, sh::bool_key(&facts_vms, false),
        "HYPER-V VMS FACTS",
        "Collect the `hyperv.vms` fact set: one record per virtual machine on this host - its name (the record id, the same value "
        "check_hyperv_vms calls `vm`), its GUID, generation and configuration version, the configured processors and memory, whether dynamic "
        "memory is on, how many checkpoints it has, its Hyper-V Replica role and its BIOS GUID as `smbios_uuid` (the key that joins the record "
        "to the agent running inside the guest). Not its state, heartbeat, load or assigned memory: that is "
        "monitoring, and it lives in check_hyperv_vms. Re-read every facts round with the same WMI queries the check runs, because VMs are "
        "created, reconfigured and removed while the agent runs. Nothing is collected while this is off.")
    ;
  // clang-format on

  // [/settings/hyperv/metrics]: the bundle has no sections - the host
  // counters and the per-VM rows sit side by side - so only the module-wide
  // level, which a summary applies by label.
  nscapi::metrics_level::settings_values metrics_levels;
  // clang-format off
  settings.alias().add_key_to_settings("metrics")
    .add_string("default", sh::string_key(&metrics_levels.default_value, "full"), nscapi::metrics_level::default_key_title(),
        nscapi::metrics_level::whole_key_description(
            "Summary keeps the host counters (vms.health_ok, vms.health_critical, logical_processors, virtual_processors, partitions) and "
            "the VM counts (vms.total, vms.running), and drops the per-virtual-machine rows (labelled vm=, except a VM named total, whose "
            "label reads as an aggregate); it is a strict subset of full - no key moves. The host counters are read and the `vm metrics` "
            "walk goes on at every level, off included: to stop the walk turn `vm metrics` off."))
    ;
  // clang-format on

  settings.register_all();
  settings.notify();

  // Swapped whole, on every load: the metrics thread keeps whichever policy
  // it took for the rest of its round.
  std::vector<std::string> metrics_errors;
  metrics_levels_.set(nscapi::metrics_level::make_policy(metrics_levels, settings.alias().get_settings_path("metrics"), metrics_errors));
  for (const std::string &e : metrics_errors) NSC_LOG_ERROR(e);

  // Which fact sets fetchFacts builds is configuration, so it is re-read on
  // every load, a reload included: the core drops a set a producer stops
  // returning, and that is what turning it off means.
  facts_vms_.store(facts_vms);
  // The same goes for the VM walk, which also owns a thread: off stops the
  // one a previous load started (and drops its snapshot, so nothing stale is
  // published); on lets the next fetchMetrics start it, once.
  vms_.set_enabled(vm_metrics);
  return true;
}
bool CheckHyperV::unloadModule() {
  vms_.set_enabled(false);
  return true;
}

vm_refresher::snapshot CheckHyperV::walk_vms(const long long counted_vms, const threads::stop_signal &stop) {
  const com_helper::mta_scope com;
  vm_refresher::snapshot next;
  try {
    // A signal mid-walk throws wmi_impl::wmi_aborted, a threads::stop_requested
    // the refresher ends its thread on.
    next.vms = check_hyperv::check_hyperv_internal::build_records(check_hyperv::fetch_vm_rows(stop.native_handle()));
    next.usable = check_hyperv::vms_hidden_from_caller(next.vms.size(), counted_vms).empty();
  } catch (const wmi_impl::wmi_exception &) {
    // No role or a stopped service; the check reports it where it is visible.
    next.vms.clear();
    next.usable = false;
  }
  return next;
}

void CheckHyperV::fetchFacts(const nscapi::facts::request &request, nscapi::facts::response &response) {
  if (!facts_vms_.load()) return;
  // The startup round runs on the boot thread, and every producer after this
  // one in the round waits for it. The first query into the virtualization
  // namespace starts the Hyper-V management provider when it is not already
  // up, which on a host whose VMMS is stopped takes long enough to hold the
  // rest of the inventory (and the service start) hostage - the same reason
  // CheckSystem reads nothing over WMI in a round. So the set is claimed at
  // startup and collected on the first scheduled, reload or manual round,
  // which run on their own threads.
  if (request.reason() == "startup") {
    response.error(hyperv_facts::set_hyperv,
                   "Not collected during startup: the virtual machines are read on the first scheduled round, or now with a manual refresh");
    return;
  }
  // Every other round, whatever its reason: VMs come and go while the
  // process runs, and reading them costs what one check_hyperv_vms costs.
  const com_helper::mta_scope com;
  try {
    const std::vector<check_hyperv::check_hyperv_internal::vm_record> vms = check_hyperv::check_hyperv_internal::build_records(check_hyperv::fetch_vm_rows());
    // An empty list here would tell the server the host has no VMs; when it
    // has some this account cannot see, say that instead and keep the last
    // list the core holds.
    if (vms.empty()) {
      const std::string hidden = check_hyperv::vms_hidden_from_caller(0, check_hyperv::counted_vms_or(-1));
      if (!hidden.empty()) return response.error(hyperv_facts::set_hyperv, hidden);
    }
    hyperv_facts::publish(vms, std::time(nullptr), response);
  } catch (const wmi_impl::wmi_exception &e) {
    // Named against the set rather than failing the round: the core keeps
    // the VMs it already holds and reports why they are stale. On a host
    // without the role that is the standing answer, every round, which is
    // what an enabled set that cannot be collected is supposed to say.
    const std::string unavailable = check_hyperv::hyperv_unavailable(e);
    if (!unavailable.empty()) {
      response.error(hyperv_facts::set_hyperv, "Hyper-V virtual machines not available: " + unavailable);
    } else {
      response.error(hyperv_facts::set_hyperv, "Failed to query Hyper-V virtual machines: " + e.reason());
    }
  } catch (const std::exception &e) {
    response.error(hyperv_facts::set_hyperv, "Failed to query Hyper-V virtual machines: " + utf8::utf8_from_native(e.what()));
  }
}

void CheckHyperV::check_hyperv_host(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_hyperv::check_hyperv_host(request, response);
}
void CheckHyperV::check_hyperv_cpu(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_hyperv::check_hyperv_cpu(request, response);
}
void CheckHyperV::check_hyperv_vms(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_hyperv::check_hyperv_vms(request, response);
}
void CheckHyperV::check_hyperv_switches(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_hyperv::check_hyperv_switches(request, response);
}

// The host counters are one PDH sample, read every metrics interval whatever
// `vm metrics` says: two local counter objects, no WMI. The virtual machines
// are the last snapshot vm_refresher took on its own thread, and only when
// `vm metrics` is on: nothing on this thread, which collects every module's
// metrics, waits on the virtualization namespace. The first interval (and any
// before the first walk finishes) publishes the host only. On a host without
// the role the counters fail, nothing is published and no log noise is made;
// the lookup is retried after a backoff, and the refresher is only started
// once the counters have been read, so an enabled module on the wrong host
// neither resolves missing counters every interval nor connects to a missing
// namespace in the background.
void CheckHyperV::fetchMetrics(PB::Metrics::MetricsMessage::Response *response) {
  using check_hyperv::check_hyperv_internal::vm_record;
  using nscapi::metrics::describe;
  using nscapi::metrics::for_instance;
  using nscapi::metrics::metric;
  using PDH::value_of;

  // One copy for the whole round. The level only decides what is published:
  // the counters are read and the walk is started below at every level.
  const std::shared_ptr<const nscapi::metrics_level::policy> levels = metrics_levels_.get();

  std::map<std::string, double> host;
  bool have_host = false;
  const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
  if (now >= host_retry_at_) {
    try {
      host = check_hyperv::fetch_host_counters();
      have_host = true;
    } catch (const PDH::pdh_exception &) {
      // Not a Hyper-V host (or the hypervisor is not running): nothing to
      // publish, and not worth resolving again for a while.
      host_retry_at_ = now + kHostRetryBackoff;
    }
  }

  // The count the walk uses to vouch for an empty list is the one just read,
  // so the refresher does not sample PDH a second time on its own thread.
  // A no-op while `vm metrics` is off, and get() is then null.
  if (have_host) vms_.ensure_started(check_hyperv::counted_vms(host));
  const std::shared_ptr<const vm_refresher::snapshot> snap = vms_.get();
  const bool have_vms = snap && snap->usable;
  if (!have_host && !have_vms) return;

  const int first = response->bundles_size();
  PB::Metrics::MetricsBundle *bundle = response->add_bundles();
  bundle->set_key("hyperv");
  describe(bundle, "Hyper-V host and virtual machines");

  if (have_host) {
    metric(bundle, "vms.health_ok").help("Virtual machines whose health is ok").gauge(static_cast<long long>(value_of(host, "Health Ok")));
    metric(bundle, "vms.health_critical").help("Virtual machines whose health is critical").gauge(static_cast<long long>(value_of(host, "Health Critical")));
    metric(bundle, "logical_processors").help("Logical processors the hypervisor manages").gauge(static_cast<long long>(value_of(host, "Logical Processors")));
    metric(bundle, "virtual_processors")
        .help("Virtual processors allocated to running partitions")
        .gauge(static_cast<long long>(value_of(host, "Virtual Processors")));
    metric(bundle, "partitions").help("Running partitions including the root partition").gauge(static_cast<long long>(value_of(host, "Partitions")));
  }

  if (have_vms) {
    const std::vector<vm_record> &vms = snap->vms;
    // Hyper-V does not keep VM names unique and a VM can have none, so the
    // instance is the id the facts give the VM: its name, with the GUID
    // appended when the name is shared, or the GUID alone when it is empty.
    const std::vector<std::string> ids = hyperv_facts::record_ids(vms);
    long long running = 0;
    for (std::size_t i = 0; i < vms.size(); ++i) {
      const vm_record &vm = vms[i];
      if (vm.is_running()) ++running;
      const auto scope = for_instance(bundle, ids[i], "vm");
      scope.metric("state").help("Power state of the virtual machine").info(vm.state());
      scope.metric("running").help("1 when the virtual machine is running, else 0").gauge(vm.is_running() ? 1 : 0);
      scope.metric("heartbeat").help("Guest heartbeat status").info(vm.heartbeat);
      scope.metric("uptime").help("Seconds since the virtual machine was started").unit("seconds").gauge(vm.uptime_seconds);
      scope.metric("cpu_load").help("Average load of the virtual processors").unit("percent").gauge(vm.cpu_load);
      scope.metric("memory_assigned").help("Memory assigned to the virtual machine").unit("bytes").gauge(vm.memory_assigned);
      scope.metric("vcpus").help("Configured virtual processors").gauge(vm.vcpus);
      scope.metric("snapshots").help("Checkpoints the virtual machine has").gauge(vm.snapshots);
    }
    metric(bundle, "vms.total").help("Virtual machines on the host").gauge(static_cast<long long>(vms.size()));
    metric(bundle, "vms.running").help("Virtual machines that are running").gauge(running);
  }

  // summary keeps what carries no vm= label: the host counters and the two
  // VM counts, which are the aggregate the per-VM rows already have.
  nscapi::metrics_level::apply_whole(levels->default_level(), response, first);
}
