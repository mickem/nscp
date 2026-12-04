// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_proxmox_nodes.hpp"

#include <boost/json.hpp>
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

// Owns its node record outright: thresholds are evaluated after the payload
// it was parsed from has been released.
struct node_obj {
  node_resource n;
  explicit node_obj(node_resource n) : n(std::move(n)) {}

  std::string show() const { return n.name + " (" + n.state + ")"; }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<node_obj>> node_context;
struct node_obj_handler : public node_context {
  node_obj_handler() {
    using parsers::where::type_bool;
    using parsers::where::type_float;
    using parsers::where::type_int;
    using parsers::where::type_size;

    registry_.add_string_var("node", [](auto o) { return o->n.name; }, "Node name");
    registry_.add_string_var("state", [](auto o) { return o->n.state; }, "The API's status of the node: online, offline or unknown");
    registry_.add_int_var("online", type_bool, [](auto o) { return o->n.online() ? 1LL : 0LL; }, "True when the node is online").no_perf();
    registry_
        .add_numbers(
            "cpu", type_float, [](auto o) { return static_cast<long long>(o->n.cpu_pct()); }, [](auto o) { return o->n.cpu_pct(); },
            "CPU in use, in % of all the node's logical CPUs (0 when the node is not online)")
        .add_float_perf("%", "", " cpu");
    registry_.add_int_var("cpus", type_int, [](auto o) { return o->n.cpus; }, "Logical CPUs of the node (the API's maxcpu)").no_perf();
    registry_
        .add_int_var(
            "memory", type_size, [](auto o) { return o->n.memory; }, "Memory in use, in bytes (0 when not online); thresholds take units, e.g. memory > 48G")
        .add_int_perf("B", "", " memory");
    registry_.add_int_var(
                 "memory_max", type_size, [](auto o) { return o->n.memory_max; }, "Memory of the node, in bytes (thresholds take units)")
        .add_int_perf("B", "", " memory max");
    registry_
        .add_numbers(
            "memory_pct", type_float, [](auto o) { return static_cast<long long>(o->n.memory_pct()); }, [](auto o) { return o->n.memory_pct(); },
            "Memory in use, in % of memory_max")
        .add_float_perf("%", "", " memory pct");
    registry_.add_int_var(
                 "disk", type_size, [](auto o) { return o->n.disk; }, "Root file system in use, in bytes (0 when not online; thresholds take units)")
        .add_int_perf("B", "", " disk");
    registry_.add_int_var(
                 "disk_max", type_size, [](auto o) { return o->n.disk_max; }, "Size of the root file system, in bytes (thresholds take units)")
        .add_int_perf("B", "", " disk max");
    registry_
        .add_numbers(
            "disk_pct", type_float, [](auto o) { return static_cast<long long>(o->n.disk_pct()); }, [](auto o) { return o->n.disk_pct(); },
            "Root file system in use, in % of disk_max")
        .add_float_perf("%", "", " disk pct");
    registry_
        .add_int_var(
            "uptime", parsers::where::type_custom_int_1, [](auto o) { return o->n.uptime; },
            "Seconds since the node booted (0 when not online); takes durations, e.g. uptime < 10m")
        .add_int_perf("s", "", " uptime");
    registry_.add_converter(parsers::where::type_custom_int_1, &duration_keyword::parse_duration<std::shared_ptr<node_obj>>);
  }
};
typedef modern_filter::modern_filters<node_obj, node_obj_handler> node_filter;

}  // namespace

void check_proxmox_nodes(const settings &defaults, const PB::Commands::QueryRequestMessage::Request &request,
                         PB::Commands::QueryResponseMessage::Response *response, const fetcher_factory &make_fetcher,
                         const std::shared_ptr<failover_memory> &memory) {
  modern_filter::data_container data;
  modern_filter::cli_helper<node_filter> filter_helper(request, response, data);
  int timeout = defaults.timeout;

  node_filter filter;
  // A node that is not online runs none of its guests: critical. Memory and
  // the root file system filling up are the slow failures worth a warning
  // first. CPU is left out of the defaults: the API's figure is a short
  // sample, and a busy hypervisor is not by itself a fault.
  filter_helper.add_options("memory_pct > 90 or disk_pct > 80", "online = 0 or disk_pct > 90", "", filter.get_filter_syntax(), "unknown");
  filter_helper.add_syntax("${status}: ${problem_list}", "${node}: ${state}, memory ${memory_pct}%, root fs ${disk_pct}%", "${node}",
                           "%(status): No nodes found", "%(status): All %(count) nodes are fine");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("timeout", po::value<int>(&timeout)->default_value(timeout), "Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number.")
    ;
  // clang-format on

  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(filter)) return;
  filter.add_manual_perf("cpu");
  filter.add_manual_perf("memory");
  filter.add_manual_perf("disk");

  target t;
  std::string error;
  if (!resolve_target(defaults, t, error)) return fail(response, error);
  if (!set_request_timeout(t, timeout, response)) return;
  fetcher fetch;
  if (!open_fetcher(make_fetcher, t, fetch, response)) return;
  api_client client(t, fetch, memory);

  node_scope scope;
  if (!fetch_scope(client, defaults, scope, response)) return;

  json::value r;
  if (!fetch_data(client, "/cluster/resources?type=node", r, response)) return;
  std::vector<node_resource> nodes;
  if (!parse_nodes(r, nodes, error)) return fail(response, t, unexpected_answer(client, error));

  for (const node_resource &n : nodes) {
    if (scope.contains(n.name)) filter.match(std::make_shared<node_obj>(n));
  }
  filter_helper.post_process(filter);
}

}  // namespace pve_checks
