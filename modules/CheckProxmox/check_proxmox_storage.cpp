// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_proxmox_storage.hpp"

#include <boost/json.hpp>
#include <boost/optional.hpp>
#include <memory>
#include <nscapi/nscapi_program_options.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <str/xtos.hpp>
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

// What a usage keyword reads as when no node in scope reported the usage.
const char *const kNoUsage = "unknown";

// Owns its row outright: thresholds are evaluated after the payload it was
// grouped from has been released.
struct storage_obj {
  storage_row s;
  explicit storage_obj(storage_row s) : s(std::move(s)) {}

  std::string show() const { return s.label + " (" + s.state + ")"; }

  // The default detail line's usage phrase: a `%` sign only after a number.
  std::string usage() const { return s.reports_pct() ? str::xtos(s.used_pct()) + "% used" : std::string("usage unknown"); }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<storage_obj>> storage_context;
struct storage_obj_handler : public storage_context {
  storage_obj_handler() {
    using parsers::where::type_bool;
    using parsers::where::type_float;
    using parsers::where::type_int;
    using parsers::where::type_size;

    registry_.add_string_var("storage", [](auto o) { return o->s.name; }, "Storage name, as configured in Datacenter > Storage (storage.cfg)");
    registry_.add_string_var(
        "label", [](auto o) { return o->s.label; },
        "What the check calls the row: node/storage for a node-local storage (local exists on every node), the storage name for a shared one");
    registry_.add_string_var(
        "node", [](auto o) { return join_names(o->s.nodes); },
        "Node the storage is on; for a shared storage the nodes in scope that report it, comma separated");
    registry_
        .add_int_var(
            "nodes", type_int, [](auto o) { return static_cast<long long>(o->s.nodes.size()); },
            "Number of nodes in scope that report the storage (1 for a node-local storage)")
        .no_perf();
    registry_.add_string_var(
        "unavailable_on", [](auto o) { return join_names(o->s.unavailable); },
        "Nodes that report the storage but do not have it available, comma separated; empty when it is available everywhere");
    registry_.add_string_var(
        "type", [](auto o) { return o->s.type; }, "Storage type (the API's plugintype): dir, lvm, lvmthin, zfspool, nfs, cifs, rbd, cephfs, pbs, ...");
    registry_.add_string_var(
        "content", [](auto o) { return o->s.content; },
        "Content types the storage holds, comma separated: images, rootdir, iso, vztmpl, backup, snippets, ...");
    registry_.add_int_var(
                 "shared", type_bool, [](auto o) { return o->s.shared ? 1LL : 0LL; }, "True for a storage every node reaches (NFS, Ceph, ...)")
        .no_perf();
    registry_.add_string_var(
        "state", [](auto o) { return o->s.state; },
        "available when every node in scope that reports the storage has it available; otherwise the status another node gave (unknown when that node "
        "is offline or the storage is not active there)");
    // Usage comes from a node that has the storage available. When none in
    // scope does (every one offline, or the storage inactive everywhere), these
    // keywords are `unknown`: no threshold on them matches (state is what
    // flags the row) and they emit no performance data, rather than a 0 that
    // was never measured.
    typedef std::shared_ptr<storage_obj> obj;
    const auto usage = [](double (storage_row::*f)() const) {
      return [f](const obj &o) { return o->s.reports_pct() ? boost::optional<double>((o->s.*f)()) : boost::optional<double>(); };
    };
    registry_
        .add_optional_int_var(
            "used", type_size, [](const obj &o) { return o->s.have_usage ? boost::optional<long long>(o->s.used) : boost::optional<long long>(); },
            kNoUsage, "Space in use, in bytes (unknown when no node in scope has the storage available); thresholds take units, e.g. used > 500G")
        .add_int_perf("B", "", " used");
    registry_
        .add_optional_int_var(
            "size", type_size, [](const obj &o) { return o->s.have_usage ? boost::optional<long long>(o->s.size) : boost::optional<long long>(); },
            kNoUsage, "Size of the storage, in bytes (unknown when no node in scope has it available; thresholds take units)")
        .add_int_perf("B", "", " size");
    registry_
        .add_optional_int_var(
            "free", type_size, [](const obj &o) { return o->s.have_usage ? boost::optional<long long>(o->s.free()) : boost::optional<long long>(); },
            kNoUsage, "Free space, in bytes (unknown when no node in scope has the storage available; thresholds take units)")
        .add_int_perf("B", "", " free");
    registry_
        .add_optional_float_var("used_pct", usage(&storage_row::used_pct), nullptr, kNoUsage,
                                "Space in use, in % of the size (unknown when no node in scope has the storage available, or it reports no size)")
        .add_float_perf("%", "", " used pct");
    registry_
        .add_optional_float_var("free_pct", usage(&storage_row::free_pct), nullptr, kNoUsage,
                                "Free space, in % of the size (unknown when no node in scope has the storage available, or it reports no size)")
        .add_float_perf("%", "", " free pct");
    registry_.add_string_var("usage", [](auto o) { return o->usage(); },
                             "Space in use as text, e.g. '85% used', or 'usage unknown'. For the detail line; compare used_pct instead");
  }
};
typedef modern_filter::modern_filters<storage_obj, storage_obj_handler> storage_filter;

}  // namespace

void check_proxmox_storage(const settings &defaults, const PB::Commands::QueryRequestMessage::Request &request,
                           PB::Commands::QueryResponseMessage::Response *response, const fetcher_factory &make_fetcher,
                           const std::shared_ptr<failover_memory> &memory) {
  modern_filter::data_container data;
  modern_filter::cli_helper<storage_filter> filter_helper(request, response, data);
  int timeout = defaults.timeout;

  storage_filter filter;
  // A storage that is not available on a node in scope cannot take that
  // node's backups or disks: a warning (critical is left to a full disk,
  // since "unknown" is also what every storage of an offline node reports and
  // check_proxmox already alerts on the node). No storage at all is unknown:
  // every node has at least `local`, so an empty list means the token cannot
  // see storage (it lacks Datastore.Audit) or the filter matched nothing.
  filter_helper.add_options("used_pct > 80 or state != 'available'", "used_pct > 90", "", filter.get_filter_syntax(), "unknown");
  filter_helper.add_syntax("${status}: ${problem_list}", "${label}: ${state}, ${usage}", "${label}", "%(status): No storage found",
                           "%(status): All %(count) storage(s) are ok");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("timeout", po::value<int>(&timeout)->default_value(timeout), "Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number.")
    ;
  // clang-format on

  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(filter)) return;
  // Usage is what this check is about: always graph it.
  filter.add_manual_perf("used");
  filter.add_manual_perf("used_pct");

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
  if (!fetch_data(client, "/cluster/resources?type=storage", r, response)) return;
  std::vector<storage_entry> entries;
  if (!parse_storages(r, entries, error)) return fail(response, t, unexpected_answer(client, error));

  for (const storage_row &row : group_storages(entries, [&scope](const std::string &node) { return scope.contains(node); })) {
    filter.match(std::make_shared<storage_obj>(row));
  }
  filter_helper.post_process(filter);
}

}  // namespace pve_checks
