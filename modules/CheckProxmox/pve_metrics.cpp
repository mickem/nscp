// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "pve_metrics.hpp"

#include <algorithm>
#include <boost/json.hpp>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/nscapi_metrics_level.hpp>

#include "pve_facts.hpp"
#include "pve_query.hpp"
#include "pve_scope.hpp"

namespace pve_metrics {

const std::size_t max_guests = pve_facts::max_records;

namespace {

bool fetch_resources(pve_checks::api_client &client, const char *type, boost::json::value &out, std::string &error) {
  return pve_checks::fetch_data(client, std::string("/cluster/resources?type=") + type, out, error);
}

}  // namespace

bool gather(pve_checks::api_client &client, const pve_checks::settings &defaults, snapshot &out, std::string &error) {
  out = snapshot();
  boost::json::value v;
  if (!pve_checks::fetch_data(client, "/version", v, error)) return false;
  if (!pve_checks::parse_version(v, out.version, error)) {
    error = pve_checks::unexpected_answer(client, error);
    return false;
  }
  // The cluster entry (quorum, node count) is published whatever the scope,
  // and the node names resolve the scope: one request either way.
  if (!pve_checks::fetch_cluster_status(client, out.status, error)) return false;
  pve_checks::node_scope scope;
  if (!pve_checks::resolve_node_scope(defaults.node, defaults.local_hostname, out.status.names(), scope, error)) return false;

  boost::json::value r;
  std::vector<pve_checks::node_resource> nodes;
  if (!fetch_resources(client, "node", r, error)) return false;
  if (!pve_checks::parse_nodes(r, nodes, error)) {
    error = pve_checks::unexpected_answer(client, error);
    return false;
  }
  for (const pve_checks::node_resource &n : nodes) {
    if (scope.contains(n.name)) out.nodes.push_back(n);
  }

  std::vector<pve_checks::guest> guests;
  if (!fetch_resources(client, "vm", r, error)) return false;
  if (!pve_checks::parse_guests(r, guests, error)) {
    error = pve_checks::unexpected_answer(client, error);
    return false;
  }
  for (const pve_checks::guest &g : guests) {
    // A template never runs: as a series it would only ever say "stopped".
    if (g.is_template || !scope.contains(g.node)) continue;
    out.guests.push_back(g);
  }
  // By VMID, so the cap keeps the same guests from one walk to the next
  // whatever order the API listed them in.
  std::sort(out.guests.begin(), out.guests.end(), [](const pve_checks::guest &a, const pve_checks::guest &b) { return a.vmid < b.vmid; });

  std::vector<pve_checks::storage_entry> entries;
  if (!fetch_resources(client, "storage", r, error)) return false;
  if (!pve_checks::parse_storages(r, entries, error)) {
    error = pve_checks::unexpected_answer(client, error);
    return false;
  }
  out.storages = pve_checks::group_storages(entries, [&scope](const std::string &node) { return scope.contains(node); });
  return true;
}

bool node_totals(const std::vector<pve_checks::node_resource> &nodes, node_total &out) {
  out = node_total();
  double busy = 0.0;
  long long busy_cpus = 0;
  for (const pve_checks::node_resource &n : nodes) {
    if (nscapi::metrics_level::is_aggregate_label(n.name)) return false;
    if (n.cpus > 0) {
      out.has_cpus = true;
      out.cpus += n.cpus;
    }
    if (!n.reports_usage()) continue;
    out.has_usage = true;
    out.memory_used += n.memory;
    out.memory_total += n.memory_max;
    out.rootfs_used += n.disk;
    out.rootfs_total += n.disk_max;
    if (n.cpus > 0) {
      busy += n.cpu * static_cast<double>(n.cpus);
      busy_cpus += n.cpus;
    }
  }
  if (busy_cpus > 0) {
    out.has_cpu = true;
    out.cpu_pct = pve_checks::cpu_percent(busy / static_cast<double>(busy_cpus));
  }
  return out.has_cpus || out.has_usage;
}

bool guest_totals(const std::vector<pve_checks::guest> &guests, guest_total &out) {
  out = guest_total();
  for (const pve_checks::guest &g : guests) {
    if (g.vcpus > 0) {
      out.has_vcpus = true;
      out.vcpus += g.vcpus;
    }
    if (g.memory_max > 0) {
      out.has_memory_max = true;
      out.memory_max += g.memory_max;
    }
    if (g.disk_max > 0) {
      out.has_disk_max = true;
      out.disk_max += g.disk_max;
    }
    if (g.reports_usage()) {
      out.has_usage = true;
      out.memory_used += g.memory;
    }
  }
  return out.has_vcpus || out.has_memory_max || out.has_disk_max || out.has_usage;
}

const std::set<std::string> &summarisable_sections() {
  // The cluster section is already the aggregate (its per-type guest counts
  // are the only labelled values, and they are not instances), and storage
  // has no total that is safe to add: see the `storage` key's description.
  static const std::set<std::string> sections = {"node", "guest"};
  return sections;
}

namespace {

using nscapi::metrics::describe;
using nscapi::metrics::for_instance;
using nscapi::metrics::metric;

void publish_cluster(PB::Metrics::MetricsBundle *cluster, const snapshot &s) {
  describe(cluster, "The Proxmox VE cluster");
  const pve_checks::cluster_status &st = s.status;
  // A standalone node is trivially quorate and a cluster of one.
  metric(cluster, "quorate").help("1 when the cluster has quorum (always 1 for a standalone node), else 0").gauge(st.quorate ? 1 : 0);
  metric(cluster, "nodes").help("Nodes in the cluster").gauge(static_cast<long long>(st.nodes.size()));
  metric(cluster, "nodes_online").help("Nodes of the cluster that are online").gauge(st.online());
  metric(cluster, "version").help("Proxmox VE version of the node that answered").info(s.version.version);
  metric(cluster, "release").help("Proxmox VE release of the node that answered").info(s.version.release);
  if (st.clustered) metric(cluster, "cluster").help("Cluster name").info(st.name);

  const char *const types[] = {"qemu", "lxc"};
  for (const char *type : types) {
    long long total = 0;
    long long running = 0;
    for (const pve_checks::guest &g : s.guests) {
      if (g.type != type) continue;
      ++total;
      if (g.state == "running") ++running;
    }
    metric(cluster, "guests").instance(type).label("type", type).help("Guests on the nodes in scope, templates excluded").gauge(total);
    metric(cluster, "guests_running").instance(type).label("type", type).help("Guests on the nodes in scope that are running").gauge(running);
  }
  const long long unpublished = s.guests.size() > max_guests ? static_cast<long long>(s.guests.size() - max_guests) : 0;
  metric(cluster, "guests_unpublished")
      .help("Guests in scope beyond the first 2500 by VMID, which get no series of their own (they are still in the guest counts)")
      .gauge(unpublished);
}

// proxmox.node.total.*, labelled node="total": each family the sum of the
// samples published for it above, and the CPU share recomputed from the sums.
// Every node has a root file system of its own, so nothing is counted twice.
// Left out when a node is itself named total, whose rows a summary then keeps.
void publish_node_total(PB::Metrics::MetricsBundle *bundle, const snapshot &s) {
  node_total t;
  if (!node_totals(s.nodes, t)) return;
  const auto node = for_instance(bundle, "total", "node");
  if (t.has_cpus) node.metric("cpus").help("Logical CPUs of the node").gauge(t.cpus);
  if (!t.has_usage) return;
  if (t.has_cpu) node.metric("cpu").help("CPU in use, across all logical CPUs of the node").unit("percent").gauge(t.cpu_pct);
  node.metric("memory_used").help("Memory in use").unit("bytes").gauge(t.memory_used);
  node.metric("memory_total").help("Memory of the node").unit("bytes").gauge(t.memory_total);
  node.metric("rootfs_used").help("Space used on the root file system").unit("bytes").gauge(t.rootfs_used);
  node.metric("rootfs_total").help("Size of the root file system").unit("bytes").gauge(t.rootfs_total);
}

void publish_nodes(PB::Metrics::MetricsBundle *bundle, const snapshot &s) {
  describe(bundle, "A Proxmox VE node");
  for (const pve_checks::node_resource &n : s.nodes) {
    const auto node = for_instance(bundle, n.name, "node");
    node.metric("online").help("1 when the node is online, else 0").gauge(n.online() ? 1 : 0);
    if (n.cpus > 0) node.metric("cpus").help("Logical CPUs of the node").gauge(n.cpus);
    // A node that is not online reports no usage (or a stale one), and a 0
    // would claim an idle, empty node: leave the series out instead.
    if (!n.reports_usage()) continue;
    node.metric("cpu").help("CPU in use, across all logical CPUs of the node").unit("percent").gauge(n.cpu_pct());
    node.metric("memory_used").help("Memory in use").unit("bytes").gauge(n.memory);
    node.metric("memory_total").help("Memory of the node").unit("bytes").gauge(n.memory_max);
    node.metric("rootfs_used").help("Space used on the root file system").unit("bytes").gauge(n.disk);
    node.metric("rootfs_total").help("Size of the root file system").unit("bytes").gauge(n.disk_max);
    node.metric("uptime").help("Seconds since the node started").unit("seconds").gauge(n.uptime);
  }
  publish_node_total(bundle, s);
}

void publish_guests(PB::Metrics::MetricsBundle *bundle, const snapshot &s) {
  describe(bundle, "A Proxmox VE guest (QEMU virtual machine or LXC container)");
  const std::size_t count = (std::min)(s.guests.size(), max_guests);
  for (std::size_t i = 0; i < count; ++i) {
    const pve_checks::guest &g = s.guests[i];
    const std::string vmid = std::to_string(g.vmid);
    const auto guest = [&](const char *name) {
      return for_instance(bundle, vmid, "vmid").metric(name).label("name", g.name).label("node", g.node).label("type", g.type);
    };
    guest("state").help("State of the guest: running, stopped, paused, or unknown while its node is offline").info(g.state);
    if (g.vcpus > 0) guest("vcpus").help("Virtual CPUs allocated to the guest").gauge(g.vcpus);
    if (g.memory_max > 0) guest("memory_max").help("Memory allocated to the guest").unit("bytes").gauge(g.memory_max);
    if (g.disk_max > 0) guest("disk_max").help("Size of the guest's root disk").unit("bytes").gauge(g.disk_max);
    // A guest whose node is offline is "unknown": the API has nothing on what
    // it is doing, and a 0 would say it is stopped and idle.
    if (!g.reports_usage()) continue;
    guest("running").help("1 when the guest is running, else 0").gauge(g.state == "running" ? 1 : 0);
    guest("cpu").help("CPU in use, as a share of the guest's virtual CPUs").unit("percent").gauge(g.cpu_pct());
    guest("memory_used").help("Memory the guest uses").unit("bytes").gauge(g.memory);
    guest("uptime").help("Seconds since the guest started (0 when it is not running)").unit("seconds").gauge(g.uptime);
  }
  // proxmox.guest.total.*, labelled vmid="total" (a VMID is a number, so no
  // guest can be named that): what is allocated to every guest in scope, and
  // the memory they use. Guests past the publishing limit are in it, as they
  // are in the per-type counts. No CPU share: a stopped guest's vCPUs would
  // weigh it down, and the running ones' alone are not what the family means.
  guest_total t;
  if (!guest_totals(s.guests, t)) return;
  const auto total = for_instance(bundle, "total", "vmid");
  if (t.has_vcpus) total.metric("vcpus").help("Virtual CPUs allocated to the guest").gauge(t.vcpus);
  if (t.has_memory_max) total.metric("memory_max").help("Memory allocated to the guest").unit("bytes").gauge(t.memory_max);
  if (t.has_disk_max) total.metric("disk_max").help("Size of the guest's root disk").unit("bytes").gauge(t.disk_max);
  if (t.has_usage) total.metric("memory_used").help("Memory the guest uses").unit("bytes").gauge(t.memory_used);
}

void publish_storage(PB::Metrics::MetricsBundle *bundle, const snapshot &s) {
  describe(bundle, "A Proxmox VE storage; a shared storage once, a node-local one per node");
  for (const pve_checks::storage_row &row : s.storages) {
    const std::string node = row.shared || row.nodes.empty() ? std::string() : row.nodes.front();
    const auto storage = [&](const char *name) { return for_instance(bundle, row.label, "storage", row.name).metric(name).label("node", node); };
    storage("available").help("1 when the storage is available on every node in scope that has it, else 0").gauge(row.state == "available" ? 1 : 0);
    // No node had it available: there is no usage to report, and a 0 would
    // claim an empty storage.
    if (!row.have_usage) continue;
    storage("used").help("Space used on the storage").unit("bytes").gauge(row.used);
    storage("total").help("Size of the storage").unit("bytes").gauge(row.size);
  }
}

}  // namespace

void publish(const publication &what, PB::Metrics::MetricsMessage::Response *response, const nscapi::metrics_level::policy &levels) {
  if (!levels.publishes_anything()) return;
  PB::Metrics::MetricsBundle *bundle = response->add_bundles();
  bundle->set_key("proxmox");
  describe(bundle, "Proxmox VE, read through its API");
  metric(bundle, "up").help("1 when the last walk of the Proxmox VE API succeeded and is at most three metrics intervals old, else 0").gauge(what.up ? 1 : 0);
  if (what.last_success_age >= 0) {
    metric(bundle, "last_success_age").help("Seconds since the last walk of the Proxmox VE API that succeeded").unit("seconds").gauge(what.last_success_age);
  }
  if (what.data == nullptr) return;
  PB::Metrics::MetricsBundle *cluster = bundle->add_children();
  cluster->set_key("cluster");
  publish_cluster(cluster, *what.data);
  PB::Metrics::MetricsBundle *nodes = bundle->add_children();
  nodes->set_key("node");
  publish_nodes(nodes, *what.data);
  PB::Metrics::MetricsBundle *guests = bundle->add_children();
  guests->set_key("guest");
  publish_guests(guests, *what.data);
  PB::Metrics::MetricsBundle *storage = bundle->add_children();
  storage->set_key("storage");
  publish_storage(storage, *what.data);
  nscapi::metrics_level::apply(levels, bundle, summarisable_sections());
}

}  // namespace pve_metrics
