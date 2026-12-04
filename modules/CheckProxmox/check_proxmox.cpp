// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_proxmox.hpp"

#include <boost/json.hpp>
#include <memory>
#include <nscapi/nscapi_program_options.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <string>

#include "pve_model.hpp"

namespace json = boost::json;
namespace po = boost::program_options;

namespace pve_checks {

namespace {

struct cluster_obj {
  std::string url, version, release, node, cluster, offline_nodes;
  bool clustered = false, quorate = true;
  long long nodes = 0, nodes_online = 0;

  std::string show() const { return cluster; }

  std::string get_url() const { return url; }
  std::string get_version() const { return version; }
  std::string get_release() const { return release; }
  std::string get_node() const { return node; }
  std::string get_cluster() const { return cluster; }
  std::string get_offline_nodes() const { return offline_nodes; }
  std::string get_cluster_state() const {
    if (!clustered) return "standalone node " + node;
    return "cluster " + cluster + (quorate ? " quorate" : " NOT quorate");
  }
  long long get_clustered() const { return clustered ? 1 : 0; }
  long long get_quorate() const { return quorate ? 1 : 0; }
  long long get_nodes() const { return nodes; }
  long long get_nodes_online() const { return nodes_online; }
  long long get_nodes_offline() const { return nodes - nodes_online; }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<cluster_obj>> cluster_context;
struct cluster_obj_handler : public cluster_context {
  cluster_obj_handler() {
    using parsers::where::type_bool;
    registry_
        .add_string_var("url", &cluster_obj::get_url,
                        "The API endpoint that answered (never the credential); with several `url`s, the first that could be reached")
        .add_string_var("version", &cluster_obj::get_version, "Proxmox VE version reported by /version (e.g. 9.0.3)")
        .add_string_var("release", &cluster_obj::get_release, "Proxmox VE release reported by /version (e.g. 9.0)")
        .add_string_var("node", &cluster_obj::get_node, "Name of the node that answered")
        .add_string_var("cluster", &cluster_obj::get_cluster, "Cluster name, or 'standalone' for a node that is not part of a cluster")
        .add_string_var("cluster_state", &cluster_obj::get_cluster_state,
                        "One-phrase summary: cluster <name> quorate, cluster <name> NOT quorate, or standalone node <name>")
        .add_string_var("offline_nodes", &cluster_obj::get_offline_nodes, "Names of the nodes the cluster reports offline, comma separated");
    registry_.add_int_var("clustered", type_bool, &cluster_obj::get_clustered, "True when the node is part of a cluster").no_perf();
    registry_.add_int_var("quorate", type_bool, &cluster_obj::get_quorate, "True when the cluster has quorum (always true for a standalone node)").no_perf();
    registry_.add_int_var("nodes", &cluster_obj::get_nodes, "Number of nodes in the cluster (1 when standalone)")
        .add_int_perf("", "", " nodes")
        .add_int_var("nodes_online", &cluster_obj::get_nodes_online, "Number of nodes the cluster reports online")
        .add_int_perf("", "", " nodes online")
        .add_int_var("nodes_offline", &cluster_obj::get_nodes_offline, "Number of nodes the cluster reports offline")
        .add_int_perf("", "", " nodes offline");
  }
};
typedef modern_filter::modern_filters<cluster_obj, cluster_obj_handler> cluster_filter;

}  // namespace

void check_proxmox(const settings &defaults, const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                   const fetcher_factory &make_fetcher, const std::shared_ptr<failover_memory> &memory) {
  modern_filter::data_container data;
  modern_filter::cli_helper<cluster_filter> filter_helper(request, response, data);
  int timeout = defaults.timeout;

  cluster_filter filter;
  // Losing quorum stops every write in the cluster (no guest can start, no
  // config can change): critical. A node down with quorum intact is a
  // warning - its guests are not running, or HA is moving them.
  filter_helper.add_options("nodes_offline > 0", "quorate = 0", "", filter.get_filter_syntax(), "unknown");
  filter_helper.add_syntax("${status}: ${list}", "Proxmox VE ${version} at ${url}: ${cluster_state}, ${nodes_online}/${nodes} nodes online", "${cluster}",
                           "%(status): No cluster information returned", "");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("timeout", po::value<int>(&timeout)->default_value(timeout), "Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number.")
    ;
  // clang-format on

  if (!filter_helper.parse_options()) return;
  if (!filter_helper.build_filter(filter)) return;
  // The node counts are what this check is about: always graph them, not only
  // when a threshold names them.
  filter.add_manual_perf("nodes_online");
  filter.add_manual_perf("nodes");

  target t;
  std::string error;
  if (!resolve_target(defaults, t, error)) return fail(response, error);
  if (!set_request_timeout(t, timeout, response)) return;
  fetcher fetch;
  if (!open_fetcher(make_fetcher, t, fetch, response)) return;
  api_client client(t, fetch, memory);

  const auto read_version = [&](version_info &out) {
    json::value v;
    if (!fetch_data(client, "/version", v, response)) return false;
    std::string why;
    if (parse_version(v, out, why)) return true;
    fail(response, t, "Unexpected answer from the Proxmox VE API at '" + client.current().address() + "': " + why);
    return false;
  };
  version_info version;
  if (!read_version(version)) return;
  const std::string version_from = client.current().address();

  json::value s;
  if (!fetch_data(client, "/cluster/status", s, response)) return;
  cluster_status status;
  if (!parse_cluster_status(s, status, error))
    return fail(response, t, "Unexpected answer from the Proxmox VE API at '" + client.current().address() + "': " + error);
  // The node that answered /version went away before /cluster/status and the
  // client failed over: ask the node that answered for its version too, so
  // url, version and node describe one server.
  if (client.current().address() != version_from && !read_version(version)) return;

  auto record = std::make_shared<cluster_obj>();
  record->url = client.current().address();
  record->version = version.version;
  record->release = version.release;
  record->node = status.local_node();
  record->clustered = status.clustered;
  record->cluster = status.clustered ? status.name : "standalone";
  record->quorate = status.quorate;
  record->nodes = static_cast<long long>(status.nodes.size());
  record->nodes_online = status.online();
  for (const cluster_node &n : status.nodes) {
    if (!n.online) record->offline_nodes += (record->offline_nodes.empty() ? "" : ",") + n.name;
  }

  filter.match(record);
  filter_helper.post_process(filter);
}

}  // namespace pve_checks
