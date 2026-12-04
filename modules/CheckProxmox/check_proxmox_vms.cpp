// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_proxmox_vms.hpp"

#include <boost/json.hpp>
#include <boost/optional.hpp>
#include <check/duration_keyword.hpp>
#include <memory>
#include <nscapi/nscapi_program_options.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <string>
#include <utility>
#include <vector>

#include "pve_model.hpp"
#include "pve_query.hpp"
#include "pve_scope.hpp"

namespace json = boost::json;
namespace po = boost::program_options;

namespace pve_checks {

namespace {

// What a usage or size keyword reads as when the API reported none.
const char *const kNoUsage = "unknown";

// Owns its guest record outright: thresholds are evaluated after the payload
// it was parsed from has been released.
struct guest_obj {
  guest g;
  explicit guest_obj(guest g) : g(std::move(g)) {}

  std::string show() const { return g.label() + " (" + g.state + ")"; }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<guest_obj>> guest_context;
struct guest_obj_handler : public guest_context {
  guest_obj_handler() {
    using parsers::where::type_bool;
    using parsers::where::type_float;
    using parsers::where::type_int;
    using parsers::where::type_size;

    registry_.add_string_var("vm", [](auto o) { return o->g.label(); }, "Guest name (the VMID when the guest has no name)");
    registry_.add_int_var("vmid", type_int, [](auto o) { return o->g.vmid; }, "Numeric guest id (VMID)").no_perf();
    registry_.add_string_var("id", [](auto o) { return o->g.id; }, "Resource id as the API names it: qemu/<vmid> or lxc/<vmid>");
    registry_.add_string_var("type", [](auto o) { return o->g.type; }, "qemu for a virtual machine, lxc for a container");
    registry_.add_string_var("node", [](auto o) { return o->g.node; }, "Node the guest is on");
    registry_.add_string_var(
        "state", [](auto o) { return o->g.state; },
        "The API's status of the guest: running or stopped; unknown when its node is offline; missing for a vm= name the API "
        "did not return (the guest does not exist, or the token may not see it)");
    registry_.add_string_var(
        "lock", [](auto o) { return o->g.lock; },
        "Lock held on the guest's configuration (backup, migrate, snapshot, rollback, clone, create, disk, ...); empty when unlocked");
    registry_.add_string_var(
        "ha_state", [](auto o) { return o->g.ha_state; },
        "HA manager state of the guest (started, stopped, disabled, ignored, error, fence, freeze, migrate, relocate, recovery, ...); "
        "empty when the guest is not HA-managed");
    registry_.add_int_var("template", type_bool, [](auto o) { return o->g.is_template ? 1LL : 0LL; }, "True for a template").no_perf();
    registry_.add_string_var("tags", [](auto o) { return o->g.tags; }, "Tags, as the API gives them: separated by ';'");
    registry_.add_string_var("pool", [](auto o) { return o->g.pool; }, "Resource pool the guest belongs to; empty when none");
    registry_.add_int_var("required", type_bool, [](auto o) { return o->g.required ? 1LL : 0LL; }, "True when the guest was named in vm=").no_perf();
    // Usage is unknown for a guest whose node is offline (state unknown) and
    // for a vm= name the API did not return (state missing); the sizes are
    // unknown when the API does not report them. Such keywords match no
    // threshold and emit no performance data, rather than a 0 that was never
    // measured. A stopped guest does report: it uses nothing.
    typedef std::shared_ptr<guest_obj> obj;
    const auto none_int = boost::optional<long long>();
    registry_
        .add_optional_float_var(
            "cpu", [](const obj &o) { return o->g.reports_usage() ? boost::optional<double>(o->g.cpu_pct()) : boost::optional<double>(); }, nullptr,
            kNoUsage, "CPU in use, in % of the guest's allocated vCPUs (100 = all of them busy; 0 when stopped; unknown when its node is offline)")
        .add_float_perf("%", "", " cpu");
    registry_.add_int_var("vcpus", type_int, [](auto o) { return o->g.vcpus; }, "vCPUs allocated to the guest (the API's maxcpu)").no_perf();
    registry_
        .add_optional_int_var(
            "memory", type_size, [none_int](const obj &o) { return o->g.reports_usage() ? boost::optional<long long>(o->g.memory) : none_int; },
            kNoUsage, "Memory in use, in bytes (0 when stopped; unknown when its node is offline); thresholds take units, e.g. memory > 4G")
        .add_int_perf("B", "", " memory");
    registry_
        .add_optional_int_var(
            "memory_max", type_size, [none_int](const obj &o) { return o->g.memory_max > 0 ? boost::optional<long long>(o->g.memory_max) : none_int; },
            kNoUsage, "Memory allocated to the guest, in bytes (unknown when the API does not report it; thresholds take units)")
        .add_int_perf("B", "", " memory max");
    registry_
        .add_optional_float_var(
            "memory_pct",
            [](const obj &o) {
              return o->g.reports_usage() && o->g.memory_max > 0 ? boost::optional<double>(o->g.memory_pct()) : boost::optional<double>();
            },
            nullptr, kNoUsage, "Memory in use, in % of memory_max (unknown when either is)")
        .add_float_perf("%", "", " memory pct");
    registry_
        .add_optional_int_var(
            "disk", type_size, [none_int](const obj &o) { return o->g.reports_usage() ? boost::optional<long long>(o->g.disk) : none_int; },
            kNoUsage,
            "Root disk in use, in bytes - reported for containers; the API reports 0 for a VM; unknown when its node is offline (thresholds take units)")
        .add_int_perf("B", "", " disk");
    registry_
        .add_optional_int_var(
            "disk_max", type_size, [none_int](const obj &o) { return o->g.disk_max > 0 ? boost::optional<long long>(o->g.disk_max) : none_int; },
            kNoUsage, "Size of the guest's root disk, in bytes (unknown when the API does not report it; thresholds take units)")
        .add_int_perf("B", "", " disk max");
    registry_
        .add_optional_int_var(
            "uptime", parsers::where::type_custom_int_1,
            [none_int](const obj &o) { return o->g.reports_usage() ? boost::optional<long long>(o->g.uptime) : none_int; }, kNoUsage,
            "Seconds since the guest was started (0 when stopped; unknown when its node is offline); takes durations, e.g. uptime < 10m")
        .add_int_perf("s", "", " uptime");
    registry_.add_converter(parsers::where::type_custom_int_1, &duration_keyword::parse_duration<std::shared_ptr<guest_obj>>);
  }
};
typedef modern_filter::modern_filters<guest_obj, guest_obj_handler> guest_filter;

// vm= asks about a guest; a filter that drops it means the question cannot
// be answered, which is not the same as "all is well".
std::string excluded_by_filter(const std::vector<std::string> &labels) {
  std::string names;
  for (const std::string &l : labels) names += (names.empty() ? "" : ", ") + l;
  return "The filter excludes " + std::string(labels.size() == 1 ? "a guest" : "guests") + " named in vm= (" + names +
         "), so the check cannot report on " + (labels.size() == 1 ? "it" : "them") + ": widen `filter` or drop the name from vm=";
}

}  // namespace

void check_proxmox_vms(const settings &defaults, const PB::Commands::QueryRequestMessage::Request &request,
                       PB::Commands::QueryResponseMessage::Response *response, const fetcher_factory &make_fetcher,
                       const std::shared_ptr<failover_memory> &memory) {
  modern_filter::data_container data;
  modern_filter::cli_helper<guest_filter> filter_helper(request, response, data);
  int timeout = defaults.timeout;
  std::vector<std::string> required;

  guest_filter filter;
  // Conservative by default. The resource list carries no "should be
  // running" (onboot lives in each guest's config), so a stopped guest is
  // only an alert when it was named in vm=. A lock (a backup in progress) is
  // normal and its age is not in this answer, so it raises nothing. What is
  // flagged: guests on an offline node (state unknown) and HA trouble, and
  // the HA manager's own error state as critical. Templates are left out of
  // a listing, but not when named in vm=: naming one is asking about it.
  filter_helper.add_options("state = 'unknown' or ha_state = 'fence' or ha_state = 'recovery'",
                            "state = 'missing' or ha_state = 'error' or (required = 1 and state != 'running')", "template = 0 or required = 1",
                            filter.get_filter_syntax(), "ok");
  filter_helper.add_syntax("${status}: ${problem_list}", "${vm}: ${state}", "${vm}", "%(status): No guests found", "%(status): All %(count) guest(s) are ok");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("vm", po::value<std::vector<std::string>>(&required), "Name or VMID of a guest that must exist (repeatable). Only the named guests take part in the check, looked up across the whole cluster whatever the `node` setting says (so a migrated guest is still found); a name the API does not return gets state 'missing', and a named guest that is not running is critical with the default thresholds.")
    ("timeout", po::value<int>(&timeout)->default_value(timeout), "Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number.")
    ;
  // clang-format on

  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(filter)) return;
  filter.add_manual_perf("cpu");
  filter.add_manual_perf("memory");

  target t;
  std::string error;
  if (!resolve_target(defaults, t, error)) return fail(response, error);
  if (!set_request_timeout(t, timeout, response)) return;
  fetcher fetch;
  if (!open_fetcher(make_fetcher, t, fetch, response)) return;
  api_client client(t, fetch, memory);

  // vm= looks cluster-wide, so the scope (and its request) is only needed
  // for the plain listing.
  required_names wanted(required);
  node_scope scope;
  if (wanted.empty() && !fetch_scope(client, defaults, scope, response)) return;

  json::value r;
  if (!fetch_data(client, "/cluster/resources?type=vm", r, response)) return;
  std::vector<guest> guests;
  if (!parse_guests(r, guests, error)) return fail(response, t, unexpected_answer(client, error));

  // A named guest the filter drops would be neither reported nor missing,
  // and the check would go green on "No guests found": collected instead,
  // and refused below.
  std::vector<std::string> excluded;
  for (guest &g : guests) {
    if (!wanted.empty()) {
      if (!wanted.claim(g.name, std::to_string(g.vmid))) continue;
      g.required = true;
    } else if (!scope.contains(g.node)) {
      continue;
    }
    const std::string label = g.label();
    if (!filter.match(std::make_shared<guest_obj>(std::move(g))).matched_filter && !wanted.empty()) excluded.push_back(label);
  }

  // A named guest the API did not return is synthesised so it shows up (and
  // trips the default critical) instead of silently disappearing.
  wanted.for_each_missing([&filter, &excluded](const std::string &name) {
    guest g;
    g.name = name;
    g.state = "missing";
    g.required = true;
    if (!filter.match(std::make_shared<guest_obj>(g)).matched_filter) excluded.push_back(name + " (missing)");
  });

  if (!excluded.empty()) return fail(response, t, excluded_by_filter(excluded));

  filter_helper.post_process(filter);
}

}  // namespace pve_checks
