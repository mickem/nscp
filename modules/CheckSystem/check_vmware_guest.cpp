// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_vmware_guest.hpp"

#include <parsers/filter/cli_helper.hpp>
#include <str/format.hpp>

namespace vmware_guest_check {

using parsers::where::evaluation_context;
using parsers::where::type_int;
using parsers::where::type_size;

const char no_counters_message[] =
    "No VMware guest counters found (VM Processor, VM Memory): not a VMware guest, VMware Tools is not installed, or its counters cannot be read";

namespace {
typedef std::shared_ptr<vmware_guest> obj_type;

std::string human_bytes(const long long bytes, const evaluation_context &context) {
  return str::format::format_byte_units(bytes, context->get_number_format());
}

std::string human_limit_bytes(const long long bytes, const evaluation_context &context) {
  return bytes < 0 ? std::string("unlimited") : human_bytes(bytes, context);
}
}  // namespace

filter_obj_handler::filter_obj_handler() {
  // clang-format off
  registry_.add_string_var("name", [](obj_type o) { return o->name; }, "Always 'vmware': the guest is reported as one row")
      .add_string_var("host_info", [](obj_type o) { return o->host_info; },
                      "Whether the figures can be trusted: available; hidden (the counter sets exist but the host withholds its figures - "
                      "host processor speed, effective speed and mapped memory all read 0, as with tools.guestlib.enableHostInfo = FALSE - "
                      "so a 0 elsewhere proves nothing); partial (a counter set, or a counter the default thresholds need, did not resolve)")
      .add_string_var("missing_counters", [](obj_type o) { return o->missing_counters; },
                      "The counters that did not resolve, as 'VM Processor\\<counter>' / 'VM Memory\\<counter>', comma separated; empty when "
                      "all did");

  registry_.add_int_var("vcpus", type_int, [](obj_type o) { return o->vcpus; },
                        "Logical processors the guest sees (its vCPUs); cpu_stolen_pct is normalised by this").no_perf();
  registry_.add_float("cpu_load", [](obj_type o) { return o->cpu_load; },
                      "Load of the VM's vCPUs in percent as the host measures it (counter '% Processor Time' of 'VM Processor(_Total)')")
      .add_float_perf("%", "", "_cpu_load")
      .add_float("cpu_stolen_pct", [](obj_type o) { return o->cpu_stolen_pct; },
                 "CPU stolen time in percent of the vCPU time that passed: how long the vCPUs were ready to run but the host did not "
                 "schedule them, sampled over one second and divided by vcpus (the guest-side view of CPU ready). 0 when the counter "
                 "could not be read twice")
      .add_float_perf("%", "", "_cpu_stolen_pct")
      .add_float("cpu_stolen_rate", [](obj_type o) { return o->cpu_stolen_rate; },
                 "CPU stolen time in milliseconds per second of wall clock, over all vCPUs (not normalised)")
      .add_float_perf("", "", "_cpu_stolen_rate");
  registry_.add_int_var("cpu_stolen_ms", type_int, [](obj_type o) { return o->cpu_stolen_ms; },
                        "CPU stolen time accumulated since VMware Tools started counting, in milliseconds (counter 'CPU stolen time')").no_perf();
  registry_.add_int_var("cpu_effective_mhz", type_int, [](obj_type o) { return o->cpu_effective_mhz; },
                        "Effective speed of the VM's vCPUs in MHz (counter 'Effective VM Speed in MHz')")
      .add_int_perf("MHz", "", "_cpu_effective_mhz");
  registry_.add_int_var("cpu_host_mhz", type_int, [](obj_type o) { return o->cpu_host_mhz; },
                        "Clock speed of the host's processors in MHz (counter 'Host processor speed in MHz'); 0 when the host withholds it")
      .add_int_perf("MHz", "", "_cpu_host_mhz");
  registry_.add_int_var("cpu_limit", type_int, [](obj_type o) { return o->cpu_limit; },
                        "CPU limit the host applies to the VM in MHz; -1 when there is none (unlimited)")
      .add_int_perf("MHz", "", "_cpu_limit");
  registry_.add_int_var("cpu_reservation", type_int, [](obj_type o) { return o->cpu_reservation; },
                        "CPU reservation of the VM in MHz")
      .add_int_perf("MHz", "", "_cpu_reservation");
  registry_.add_int_var("cpu_shares", type_int, [](obj_type o) { return o->cpu_shares; }, "CPU shares of the VM").add_int_perf("", "", "_cpu_shares");

  registry_.add_int_var("memory_active", type_size, [](obj_type o) { return o->memory_active; },
                        "Memory the host estimates the guest is actively using, in bytes (supports size units, e.g. 'memory_active > 4G')")
      .add_int_perf("B", "", "_memory_active");
  registry_.add_int_var("memory_ballooned", type_size, [](obj_type o) { return o->memory_ballooned; },
                        "Memory the balloon driver has reclaimed from the guest for the host, in bytes: above 0 means the host is short of memory")
      .add_int_perf("B", "", "_memory_ballooned");
  registry_.add_int_var("memory_limit", type_size, [](obj_type o) { return o->memory_limit; },
                        "Memory limit the host applies to the VM, in bytes; -1 when there is none (unlimited)")
      .add_int_perf("B", "", "_memory_limit");
  registry_.add_int_var("memory_mapped", type_size, [](obj_type o) { return o->memory_mapped; },
                        "Guest memory backed by host memory, in bytes")
      .add_int_perf("B", "", "_memory_mapped");
  registry_.add_int_var("memory_overhead", type_size, [](obj_type o) { return o->memory_overhead; },
                        "Host memory spent on virtualisation overhead for the VM, in bytes")
      .add_int_perf("B", "", "_memory_overhead");
  registry_.add_int_var("memory_reservation", type_size, [](obj_type o) { return o->memory_reservation; },
                        "Memory reservation of the VM, in bytes")
      .add_int_perf("B", "", "_memory_reservation");
  registry_.add_int_var("memory_shared", type_size, [](obj_type o) { return o->memory_shared; },
                        "Guest memory shared with other VMs through transparent page sharing, in bytes")
      .add_int_perf("B", "", "_memory_shared");
  registry_.add_int_var("memory_shared_saved", type_size, [](obj_type o) { return o->memory_shared_saved; },
                        "Host memory saved by page sharing, in bytes")
      .add_int_perf("B", "", "_memory_shared_saved");
  registry_.add_int_var("memory_shares", type_int, [](obj_type o) { return o->memory_shares; }, "Memory shares of the VM (a share count, not a size)")
      .add_int_perf("", "", "_memory_shares");
  registry_.add_int_var("memory_swapped", type_size, [](obj_type o) { return o->memory_swapped; },
                        "Guest memory the host has swapped to disk, in bytes: above 0 means guest memory accesses can wait on the host's disk")
      .add_int_perf("B", "", "_memory_swapped");
  registry_.add_int_var("memory_target", type_size, [](obj_type o) { return o->memory_target; },
                        "Memory the host would like the VM to have (its balloon target), in bytes (counter 'Memory Target Size')")
      .add_int_perf("B", "", "_memory_target");
  registry_.add_int_var("memory_used", type_size, [](obj_type o) { return o->memory_used; },
                        "Memory the host has granted the VM and the guest is using, in bytes (counter 'Memory Used in MB')")
      .add_int_perf("B", "", "_memory_used");

  // Render the byte gauges human-readable; expressions keep comparing bytes.
  registry_.add_human_string_context("memory_active", [](obj_type o, evaluation_context c) { return human_bytes(o->memory_active, c); },
                                     "Active memory as a human-readable size")
      .add_human_string_context("memory_ballooned", [](obj_type o, evaluation_context c) { return human_bytes(o->memory_ballooned, c); },
                                "Ballooned memory as a human-readable size")
      .add_human_string_context("memory_limit", [](obj_type o, evaluation_context c) { return human_limit_bytes(o->memory_limit, c); },
                                "Memory limit as a human-readable size, or 'unlimited'")
      .add_human_string_context("memory_mapped", [](obj_type o, evaluation_context c) { return human_bytes(o->memory_mapped, c); },
                                "Mapped memory as a human-readable size")
      .add_human_string_context("memory_overhead", [](obj_type o, evaluation_context c) { return human_bytes(o->memory_overhead, c); },
                                "Overhead memory as a human-readable size")
      .add_human_string_context("memory_reservation", [](obj_type o, evaluation_context c) { return human_bytes(o->memory_reservation, c); },
                                "Memory reservation as a human-readable size")
      .add_human_string_context("memory_shared", [](obj_type o, evaluation_context c) { return human_bytes(o->memory_shared, c); },
                                "Shared memory as a human-readable size")
      .add_human_string_context("memory_shared_saved", [](obj_type o, evaluation_context c) { return human_bytes(o->memory_shared_saved, c); },
                                "Memory saved by sharing as a human-readable size")
      .add_human_string_context("memory_swapped", [](obj_type o, evaluation_context c) { return human_bytes(o->memory_swapped, c); },
                                "Swapped memory as a human-readable size")
      .add_human_string_context("memory_target", [](obj_type o, evaluation_context c) { return human_bytes(o->memory_target, c); },
                                "Balloon target as a human-readable size")
      .add_human_string_context("memory_used", [](obj_type o, evaluation_context c) { return human_bytes(o->memory_used, c); },
                                "Used memory as a human-readable size");
  // clang-format on
}

void check_vmware_guest_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                             const std::vector<vmware_guest> &guests) {
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);

  filter_type filter;
  // Any ballooning means the host is reclaiming memory; any host swapping
  // means guest memory accesses can wait on the host's disk. 5% steal per
  // vCPU is where VMware's CPU ready guidance starts to worry, 10% where
  // users notice. A guest whose host withholds its figures - or one where a
  // counter the thresholds need is missing - warns rather than reading as
  // healthy on a row of zeroes. Not a VMware guest at all is the empty state.
  filter_helper.add_options("host_info != 'available' or memory_ballooned > 0 or cpu_stolen_pct > 5", "memory_swapped > 0 or cpu_stolen_pct > 10", "",
                            filter.get_filter_syntax(), "unknown");
  filter_helper.add_syntax("${status}: ${list}",
                           "VMware guest: CPU stolen ${cpu_stolen_pct}%, ballooned ${memory_ballooned}, swapped ${memory_swapped}, host info "
                           "${host_info}",
                           "${name}", no_counters_message, "");
  filter_helper.set_default_perf_config("extra(cpu_load;cpu_stolen_pct;memory_ballooned;memory_swapped)");

  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(filter)) return;

  for (const vmware_guest &guest : guests) {
    const std::shared_ptr<vmware_guest> record(new vmware_guest(guest));
    filter.match(record);
  }

  filter_helper.post_process(filter);
}

void check_vmware_guest_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                             const guest_sample &sample) {
  check_vmware_guest_from(request, response, build_guests(sample));
}

}  // namespace vmware_guest_check
