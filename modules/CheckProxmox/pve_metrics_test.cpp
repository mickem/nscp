// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The `proxmox` metrics: the walk against canned API answers, the bundle it
// publishes (keys, labels, types, units), the staleness rule, and the
// refresher thread's lifecycle.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "pve_metrics.hpp"
#include "pve_metrics_refresher.hpp"
#include "pve_payloads.hpp"

namespace {

const char *const SECRET = "5f0c3a8e-9d1b-4c7e-a2f6-1b8d0e4c9a77";

struct fake_cluster {
  std::map<std::string, std::string> routes;
  std::map<std::string, std::pair<long, std::string>> errors;
  std::vector<std::string> requests;

  fake_cluster() {
    routes["/version"] = pve_payloads::version();
    routes["/cluster/status"] = pve_payloads::cluster_status_pve3_offline();
    routes["/cluster/resources?type=vm"] = pve_payloads::cluster_resources_vm();
    routes["/cluster/resources?type=node"] = pve_payloads::cluster_resources_node();
    routes["/cluster/resources?type=storage"] = pve_payloads::cluster_resources_storage();
  }

  pve_checks::fetcher fetcher() {
    return [this](const pve_checks::endpoint &, const std::string &path) -> std::string {
      requests.push_back(path);
      const auto err = errors.find(path);
      if (err != errors.end()) throw pve_checks::pve_http_error(err->second.first, err->second.second);
      const auto it = routes.find(path);
      if (it == routes.end()) throw pve_checks::pve_http_error(501, "not implemented");
      return it->second;
    };
  }
};

pve_checks::settings configured(const std::string &node = "*") {
  pve_checks::settings s;
  s.url = "https://pve1.example.com:8006";
  s.token_id = "nscp@pve!monitoring";
  s.token_secret = SECRET;
  s.node = node;
  s.local_hostname = "monitor01";
  return s;
}

bool walk(fake_cluster &api, const pve_checks::settings &s, pve_metrics::snapshot &out, std::string &error) {
  pve_checks::target t;
  EXPECT_TRUE(pve_checks::resolve_target(s, t, error)) << error;
  pve_checks::api_client client(t, api.fetcher(), std::make_shared<pve_checks::failover_memory>());
  return pve_metrics::gather(client, s, out, error);
}

// The published bundle, with lookups by child bundle and key.
struct published {
  PB::Metrics::MetricsMessage::Response response;

  const PB::Metrics::MetricsBundle &root() const { return response.bundles(0); }
  const PB::Metrics::MetricsBundle *child(const std::string &key) const {
    for (const PB::Metrics::MetricsBundle &c : root().children()) {
      if (c.key() == key) return &c;
    }
    return nullptr;
  }
  static const PB::Metrics::Metric *in(const PB::Metrics::MetricsBundle *b, const std::string &key) {
    if (b == nullptr) return nullptr;
    for (const PB::Metrics::Metric &m : b->value()) {
      if (m.key() == key) return &m;
    }
    return nullptr;
  }
  const PB::Metrics::Metric *at(const std::string &bundle, const std::string &key) const { return in(bundle.empty() ? &root() : child(bundle), key); }
  double gauge(const std::string &bundle, const std::string &key) const {
    const PB::Metrics::Metric *m = at(bundle, key);
    if (m == nullptr) throw std::runtime_error("no metric " + bundle + "/" + key);
    if (!m->has_gauge_value()) throw std::runtime_error("not a gauge: " + bundle + "/" + key);
    return m->gauge_value().value();
  }
  std::string info(const std::string &bundle, const std::string &key) const {
    const PB::Metrics::Metric *m = at(bundle, key);
    if (m == nullptr || !m->has_string_value()) throw std::runtime_error("no string metric " + bundle + "/" + key);
    return m->string_value().value();
  }
  static std::map<std::string, std::string> labels(const PB::Metrics::Metric *m) {
    std::map<std::string, std::string> out;
    if (m == nullptr) return out;
    for (const auto &d : m->dims()) out[d.key()] = d.value();
    return out;
  }
};

published publish_snapshot(const pve_metrics::snapshot *data, bool up = true, long long age = 5) {
  pve_metrics::publication p;
  p.data = data;
  p.up = up;
  p.last_success_age = age;
  published out;
  pve_metrics::publish(p, &out.response);
  return out;
}

pve_metrics::snapshot walked(const std::string &node = "*") {
  fake_cluster api;
  pve_metrics::snapshot snap;
  std::string error;
  EXPECT_TRUE(walk(api, configured(node), snap, error)) << error;
  return snap;
}

}  // namespace

// --- the walk -------------------------------------------------------------------

TEST(PveMetricsGather, ReadsTheFiveEndpointsAndScopesNothingWithStar) {
  fake_cluster api;
  pve_metrics::snapshot snap;
  std::string error;
  ASSERT_TRUE(walk(api, configured("*"), snap, error)) << error;
  EXPECT_EQ(api.requests, (std::vector<std::string>{"/version", "/cluster/status", "/cluster/resources?type=node", "/cluster/resources?type=vm",
                                                    "/cluster/resources?type=storage"}));
  EXPECT_EQ(snap.version.version, "9.0.3");
  EXPECT_EQ(snap.nodes.size(), 3u);
  // Templates are not guests here: 9000 is left out; the rest sorted by VMID.
  std::vector<long long> vmids;
  for (const auto &g : snap.guests) vmids.push_back(g.vmid);
  EXPECT_EQ(vmids, (std::vector<long long>{100, 101, 102, 200, 201, 300}));
  EXPECT_EQ(snap.storages.size(), 8u);  // ceph-vm, nfs-backup once; local, local-lvm per node
}

TEST(PveMetricsGather, TheNodeSettingScopesNodesGuestsAndStorage) {
  const pve_metrics::snapshot snap = walked("pve2");
  ASSERT_EQ(snap.nodes.size(), 1u);
  EXPECT_EQ(snap.nodes[0].name, "pve2");
  std::vector<long long> vmids;
  for (const auto &g : snap.guests) vmids.push_back(g.vmid);
  EXPECT_EQ(vmids, (std::vector<long long>{200, 201}));
  std::vector<std::string> labels;
  for (const auto &r : snap.storages) labels.push_back(r.label);
  EXPECT_EQ(labels, (std::vector<std::string>{"ceph-vm", "pve2/local", "pve2/local-lvm", "nfs-backup"}));
  // The cluster entry is the whole cluster's whatever the scope.
  EXPECT_EQ(snap.status.nodes.size(), 3u);
}

TEST(PveMetricsGather, AFailedRequestFailsTheWalkWithTheChecksWordingAndNoSecret) {
  fake_cluster api;
  api.errors["/cluster/resources?type=vm"] = std::make_pair(403L, std::string("Permission check failed (/vms, VM.Audit)"));
  pve_metrics::snapshot snap;
  std::string error;
  EXPECT_FALSE(walk(api, configured("*"), snap, error));
  EXPECT_NE(error.find("denied GET /cluster/resources?type=vm"), std::string::npos) << error;
  EXPECT_EQ(error.find(SECRET), std::string::npos);
}

TEST(PveMetricsGather, AnUnexpectedAnswerFailsTheWalkWithTheChecksWording) {
  const std::string at = "Unexpected answer from the Proxmox VE API at 'https://pve1.example.com:8006': ";
  const std::pair<const char *, const char *> cases[] = {
      {"/version", "/version: no version reported"},
      {"/cluster/resources?type=node", "/cluster/resources: expected a list"},
      {"/cluster/resources?type=vm", "/cluster/resources: expected a list"},
      {"/cluster/resources?type=storage", "/cluster/resources: expected a list"},
  };
  for (const auto &c : cases) {
    fake_cluster api;
    api.routes[c.first] = std::string(c.first) == "/version" ? R"({"data":{"release":"9.0"}})" : R"({"data":{}})";
    pve_metrics::snapshot snap;
    std::string error;
    EXPECT_FALSE(walk(api, configured("*"), snap, error)) << c.first;
    EXPECT_EQ(error, at + c.second) << c.first;
    EXPECT_EQ(api.requests.back(), c.first) << "the walk stops at the answer it cannot read";
  }
}

TEST(PveMetricsGather, AFailedRequestAtEachStepFailsTheWalk) {
  for (const char *path : {"/version", "/cluster/status", "/cluster/resources?type=node", "/cluster/resources?type=storage"}) {
    fake_cluster api;
    api.errors[path] = std::make_pair(403L, std::string("Permission check failed"));
    pve_metrics::snapshot snap;
    std::string error;
    EXPECT_FALSE(walk(api, configured("*"), snap, error)) << path;
    EXPECT_NE(error.find(std::string("denied GET ") + path), std::string::npos) << path << ": " << error;
  }
}

TEST(PveMetricsGather, ANodeSettingThatIsNotANodeFailsTheWalk) {
  fake_cluster api;
  pve_metrics::snapshot snap;
  std::string error;
  EXPECT_FALSE(walk(api, configured("pve9"), snap, error));
  EXPECT_NE(error.find("'pve9' is not a node of this cluster"), std::string::npos) << error;
}

// --- the bundle -------------------------------------------------------------------

TEST(PveMetricsPublish, UpAndAgeAtTheTopWithTheirUnits) {
  const pve_metrics::snapshot snap = walked();
  const published p = publish_snapshot(&snap, true, 42);
  ASSERT_EQ(p.response.bundles_size(), 1);
  EXPECT_EQ(p.root().key(), "proxmox");
  EXPECT_EQ(p.gauge("", "up"), 1);
  EXPECT_EQ(p.gauge("", "last_success_age"), 42);
  EXPECT_EQ(p.at("", "last_success_age")->unit(), "seconds");
  EXPECT_EQ(p.at("", "up")->unit(), "");
}

TEST(PveMetricsPublish, TheCluster) {
  const pve_metrics::snapshot snap = walked();
  const published p = publish_snapshot(&snap);
  EXPECT_EQ(p.gauge("cluster", "quorate"), 1);
  EXPECT_EQ(p.gauge("cluster", "nodes"), 3);
  EXPECT_EQ(p.gauge("cluster", "nodes_online"), 2);
  EXPECT_EQ(p.info("cluster", "version"), "9.0.3");
  EXPECT_EQ(p.info("cluster", "release"), "9.0");
  EXPECT_EQ(p.info("cluster", "cluster"), "prod");
  // Templates excluded: 100, 101, 102, 300 are VMs, 200 and 201 containers.
  EXPECT_EQ(p.gauge("cluster", "qemu.guests"), 4);
  EXPECT_EQ(p.gauge("cluster", "qemu.guests_running"), 2);
  EXPECT_EQ(p.gauge("cluster", "lxc.guests"), 2);
  EXPECT_EQ(p.gauge("cluster", "lxc.guests_running"), 1);
  EXPECT_EQ(published::labels(p.at("cluster", "qemu.guests")), (std::map<std::string, std::string>{{"type", "qemu"}}));
  EXPECT_EQ(p.at("cluster", "qemu.guests")->alias(), "guests");
  EXPECT_EQ(p.gauge("cluster", "guests_unpublished"), 0);
}

TEST(PveMetricsPublish, AStandaloneNodeHasNoClusterName) {
  fake_cluster api;
  api.routes["/cluster/status"] = pve_payloads::cluster_status_standalone();
  api.routes["/cluster/resources?type=node"] = R"json({"data":[{"cpu":0.1,"disk":1,"maxcpu":4,"maxdisk":2,"maxmem":4,"mem":2,"node":"pve","status":"online","type":"node","uptime":5}]})json";
  api.routes["/cluster/resources?type=vm"] = R"json({"data":[]})json";
  api.routes["/cluster/resources?type=storage"] = R"json({"data":[]})json";
  pve_metrics::snapshot snap;
  std::string error;
  ASSERT_TRUE(walk(api, configured("*"), snap, error)) << error;
  const published p = publish_snapshot(&snap);
  EXPECT_EQ(p.gauge("cluster", "quorate"), 1);
  EXPECT_EQ(p.gauge("cluster", "nodes"), 1);
  EXPECT_EQ(p.at("cluster", "cluster"), nullptr);
  // No guests is a true 0, and it is published as one.
  EXPECT_EQ(p.gauge("cluster", "qemu.guests"), 0);
}

TEST(PveMetricsPublish, NodesAreLabelledAndAnOfflineNodeReportsNoUsage) {
  const pve_metrics::snapshot snap = walked();
  const published p = publish_snapshot(&snap);
  EXPECT_EQ(p.gauge("node", "pve1.online"), 1);
  EXPECT_NEAR(p.gauge("node", "pve1.cpu"), 4.12, 0.001);
  EXPECT_EQ(p.at("node", "pve1.cpu")->unit(), "percent");
  EXPECT_EQ(p.at("node", "pve1.cpu")->alias(), "cpu");
  EXPECT_EQ(published::labels(p.at("node", "pve1.cpu")), (std::map<std::string, std::string>{{"node", "pve1"}}));
  EXPECT_EQ(p.gauge("node", "pve1.memory_used"), 21474836480.0);
  EXPECT_EQ(p.gauge("node", "pve1.memory_total"), 68719476736.0);
  EXPECT_EQ(p.at("node", "pve1.memory_total")->unit(), "bytes");
  EXPECT_EQ(p.gauge("node", "pve1.rootfs_used"), 12000000000.0);
  EXPECT_EQ(p.gauge("node", "pve1.rootfs_total"), 100000000000.0);
  EXPECT_EQ(p.gauge("node", "pve1.uptime"), 1209600);
  EXPECT_EQ(p.at("node", "pve1.uptime")->unit(), "seconds");
  EXPECT_EQ(p.gauge("node", "pve1.cpus"), 16);
  EXPECT_EQ(p.at("node", "pve1.cpus")->unit(), "");

  EXPECT_EQ(p.gauge("node", "pve3.online"), 0);
  EXPECT_EQ(p.gauge("node", "pve3.cpus"), 8);
  for (const char *name : {"cpu", "memory_used", "memory_total", "rootfs_used", "rootfs_total", "uptime"}) {
    EXPECT_EQ(p.at("node", std::string("pve3.") + name), nullptr) << name << " would be a 0 that is not true";
  }
}

TEST(PveMetricsPublish, GuestsAreKeyedByVmidAndLabelledWithNameNodeAndType) {
  const pve_metrics::snapshot snap = walked();
  const published p = publish_snapshot(&snap);
  const PB::Metrics::Metric *cpu = p.at("guest", "100.cpu");
  ASSERT_NE(cpu, nullptr);
  EXPECT_EQ(cpu->alias(), "cpu");
  EXPECT_EQ(cpu->unit(), "percent");
  EXPECT_EQ(cpu->gauge_value().value(), 25.12) << "rounded to two decimals, not 25.119999999999997";
  EXPECT_EQ(published::labels(cpu), (std::map<std::string, std::string>{{"vmid", "100"}, {"name", "web01"}, {"node", "pve1"}, {"type", "qemu"}}));
  // The label order is the order a scraper sees, and it must not move.
  ASSERT_EQ(cpu->dims_size(), 4);
  EXPECT_EQ(cpu->dims(0).key(), "vmid");
  EXPECT_EQ(cpu->dims(3).key(), "type");

  EXPECT_EQ(p.info("guest", "100.state"), "running");
  EXPECT_EQ(p.gauge("guest", "100.running"), 1);
  EXPECT_EQ(p.gauge("guest", "100.memory_used"), 4294967296.0);
  EXPECT_EQ(p.gauge("guest", "100.memory_max"), 8589934592.0);
  EXPECT_EQ(p.gauge("guest", "100.disk_max"), 34359738368.0);
  EXPECT_EQ(p.gauge("guest", "100.uptime"), 86400);
  EXPECT_EQ(p.gauge("guest", "100.vcpus"), 4);
  EXPECT_EQ(p.at("guest", "100.vcpus")->unit(), "");
  EXPECT_EQ(p.gauge("guest", "101.running"), 0);
  EXPECT_EQ(published::labels(p.at("guest", "200.running"))["type"], "lxc");

  // A template has no series at all.
  for (const PB::Metrics::Metric &m : p.child("guest")->value()) EXPECT_NE(m.key().rfind("9000.", 0), 0u) << m.key();
  // A guest on an offline node: its state and what it was given, nothing it
  // is doing.
  EXPECT_EQ(p.info("guest", "300.state"), "unknown");
  EXPECT_EQ(p.at("guest", "300.running"), nullptr);
  EXPECT_EQ(p.at("guest", "300.cpu"), nullptr);
  EXPECT_EQ(p.at("guest", "300.memory_max"), nullptr);  // not reported for it either
}

TEST(PveMetricsPublish, StorageIsKeyedLikeTheCheckAndOnlyNodeLocalStorageHasANode) {
  const pve_metrics::snapshot snap = walked();
  const published p = publish_snapshot(&snap);
  // Shared, unknown on the offline pve3: not available, its usage from pve1.
  EXPECT_EQ(p.gauge("storage", "ceph-vm.available"), 0);
  EXPECT_EQ(p.gauge("storage", "ceph-vm.used"), 4000000000000.0);
  EXPECT_EQ(p.gauge("storage", "ceph-vm.total"), 10000000000000.0);
  EXPECT_EQ(p.at("storage", "ceph-vm.used")->unit(), "bytes");
  EXPECT_EQ(published::labels(p.at("storage", "ceph-vm.used")), (std::map<std::string, std::string>{{"storage", "ceph-vm"}}));

  EXPECT_EQ(p.gauge("storage", "pve2/local.available"), 1);
  EXPECT_EQ(p.gauge("storage", "pve2/local.used"), 85000000000.0);
  EXPECT_EQ(published::labels(p.at("storage", "pve2/local.used")), (std::map<std::string, std::string>{{"storage", "local"}, {"node", "pve2"}}));
  // Unknown everywhere it exists: no usage to report.
  EXPECT_EQ(p.gauge("storage", "pve3/local.available"), 0);
  EXPECT_EQ(p.at("storage", "pve3/local.used"), nullptr);
}

TEST(PveMetricsPublish, EveryMetricHasHelpAndEveryNumberIsAGaugeWithAKnownUnit) {
  const pve_metrics::snapshot snap = walked();
  const published p = publish_snapshot(&snap);
  std::vector<const PB::Metrics::MetricsBundle *> bundles{&p.root()};
  for (const PB::Metrics::MetricsBundle &c : p.root().children()) bundles.push_back(&c);
  int seen = 0;
  for (const PB::Metrics::MetricsBundle *b : bundles) {
    EXPECT_FALSE(b->desc().empty()) << b->key();
    for (const PB::Metrics::Metric &m : b->value()) {
      ++seen;
      EXPECT_FALSE(m.desc().empty()) << b->key() << "/" << m.key();
      EXPECT_TRUE(m.has_gauge_value() || m.has_string_value()) << m.key() << ": nothing here only grows";
      const std::string unit = m.unit();
      EXPECT_TRUE(unit.empty() || unit == "bytes" || unit == "seconds" || unit == "percent") << m.key() << ": " << unit;
      // Labelled metrics name their family; unlabelled ones are their key.
      EXPECT_EQ(m.dims_size() > 0, !m.alias().empty()) << m.key();
    }
  }
  EXPECT_GT(seen, 50);
}

TEST(PveMetricsPublish, WithoutUsableDataOnlyUpAndTheAge) {
  const published stale = publish_snapshot(nullptr, false, 600);
  EXPECT_EQ(stale.root().children_size(), 0);
  ASSERT_EQ(stale.root().value_size(), 2);
  EXPECT_EQ(stale.gauge("", "up"), 0);
  EXPECT_EQ(stale.gauge("", "last_success_age"), 600);

  // Never succeeded: no age, which would be a number with nothing behind it.
  const published never = publish_snapshot(nullptr, false, -1);
  ASSERT_EQ(never.root().value_size(), 1);
  EXPECT_EQ(never.gauge("", "up"), 0);
}

TEST(PveMetricsPublish, GuestsBeyondTheLimitAreCountedButGetNoSeries) {
  pve_metrics::snapshot snap;
  for (std::size_t i = 0; i < pve_metrics::max_guests + 3; ++i) {
    pve_checks::guest g;
    g.vmid = static_cast<long long>(100 + i);
    g.type = "qemu";
    g.node = "pve1";
    g.state = "running";
    snap.guests.push_back(g);
  }
  const published p = publish_snapshot(&snap);
  EXPECT_EQ(p.gauge("cluster", "qemu.guests"), static_cast<double>(pve_metrics::max_guests + 3));
  EXPECT_EQ(p.gauge("cluster", "guests_unpublished"), 3);
  int running = 0;
  for (const PB::Metrics::Metric &m : p.child("guest")->value()) {
    if (m.alias() == "running") ++running;
  }
  EXPECT_EQ(running, static_cast<int>(pve_metrics::max_guests));
  EXPECT_NE(p.at("guest", std::to_string(100 + pve_metrics::max_guests - 1) + ".running"), nullptr);
  EXPECT_EQ(p.at("guest", std::to_string(100 + pve_metrics::max_guests) + ".running"), nullptr);
}

// --- totals and levels ([/settings/proxmox/metrics]) -------------------------------

namespace {

using nscapi::metrics_level::level;
using nscapi::metrics_level::policy;

published publish_at(const pve_metrics::snapshot *data, const policy &levels) {
  pve_metrics::publication p;
  p.data = data;
  p.up = true;
  p.last_success_age = 5;
  published out;
  pve_metrics::publish(p, &out.response, levels);
  return out;
}

std::vector<std::string> keys_of(const PB::Metrics::MetricsBundle *b) {
  std::vector<std::string> out;
  if (b == nullptr) return out;
  for (const PB::Metrics::Metric &m : b->value()) out.push_back(m.key());
  return out;
}

pve_checks::node_resource node(const std::string &name, const std::string &state, long long cpus, double cpu, long long mem, long long mem_max, long long disk,
                               long long disk_max) {
  pve_checks::node_resource n;
  n.name = name;
  n.state = state;
  n.cpus = cpus;
  n.cpu = cpu;
  n.memory = mem;
  n.memory_max = mem_max;
  n.disk = disk;
  n.disk_max = disk_max;
  return n;
}

}  // namespace

TEST(PveMetricsTotals, TheNodesAddUpAndTheCpuShareIsRecomputedFromTheSums) {
  const pve_metrics::snapshot snap = walked();
  const published p = publish_snapshot(&snap);
  // pve1 and pve2 are online with 16 CPUs each; the offline pve3 counts its
  // 8 CPUs and nothing it is doing.
  EXPECT_EQ(p.gauge("node", "total.cpus"), 16 + 16 + 8);
  EXPECT_NEAR(p.gauge("node", "total.cpu"), (0.0412 * 16 + 0.3518 * 16) / 32 * 100, 0.001);
  EXPECT_EQ(p.gauge("node", "total.memory_used"), 21474836480.0 + 63350767616.0);
  EXPECT_EQ(p.gauge("node", "total.memory_total"), 2 * 68719476736.0);
  EXPECT_EQ(p.gauge("node", "total.rootfs_used"), 12000000000.0 + 30000000000.0);
  EXPECT_EQ(p.gauge("node", "total.rootfs_total"), 2 * 100000000000.0);
  EXPECT_EQ(p.at("node", "total.online"), nullptr) << "a sum of 1/0 flags is a count, not the family it would join";
  EXPECT_EQ(p.at("node", "total.uptime"), nullptr);
  // One more sample of each family, labelled like the CPU section's total.
  const PB::Metrics::Metric *m = p.at("node", "total.memory_used");
  EXPECT_EQ(published::labels(m), (std::map<std::string, std::string>{{"node", "total"}}));
  EXPECT_EQ(m->alias(), "memory_used");
  EXPECT_EQ(m->unit(), p.at("node", "pve1.memory_used")->unit());
  EXPECT_EQ(m->desc(), p.at("node", "pve1.memory_used")->desc());
  EXPECT_EQ(p.at("node", "total.cpu")->unit(), "percent");
}

// A CPU share is not added up: 50% of 4 CPUs and 0% of 12 is 12.5%, not 50%.
TEST(PveMetricsTotals, TheCpuShareIsWeightedByEachNodesCpus) {
  pve_metrics::node_total t;
  ASSERT_TRUE(pve_metrics::node_totals({node("a", "online", 4, 0.5, 1, 2, 3, 4), node("b", "online", 12, 0.0, 10, 20, 30, 40)}, t));
  EXPECT_DOUBLE_EQ(t.cpu_pct, 12.5);
  EXPECT_EQ(t.cpus, 16);
  EXPECT_EQ(t.memory_used, 11);
  EXPECT_EQ(t.memory_total, 22);
  EXPECT_EQ(t.rootfs_used, 33);
  EXPECT_EQ(t.rootfs_total, 44);
}

TEST(PveMetricsTotals, NoNodeTotalOfNothingOrOverANodeNamedTotal) {
  pve_metrics::node_total t;
  EXPECT_FALSE(pve_metrics::node_totals({}, t));
  EXPECT_FALSE(pve_metrics::node_totals({node("a", "online", 4, 0.5, 1, 2, 3, 4), node("total", "online", 4, 0.5, 1, 2, 3, 4)}, t));
  // Only offline nodes without a CPU count: nothing they publish to add up.
  EXPECT_FALSE(pve_metrics::node_totals({node("a", "offline", 0, 0, 0, 0, 0, 0)}, t));
  // Offline with a count: the CPUs, and no usage.
  ASSERT_TRUE(pve_metrics::node_totals({node("a", "offline", 8, 0, 0, 0, 0, 0)}, t));
  EXPECT_EQ(t.cpus, 8);
  EXPECT_FALSE(t.has_usage);
  EXPECT_FALSE(t.has_cpu);

  pve_metrics::snapshot snap;
  snap.nodes = {node("pve1", "online", 4, 0.5, 1, 2, 3, 4), node("total", "online", 4, 0.5, 1, 2, 3, 4)};
  const published p = publish_snapshot(&snap);
  // The node named total keeps its own rows, and nothing is added under them.
  EXPECT_EQ(p.gauge("node", "total.cpus"), 4);
}

TEST(PveMetricsTotals, TheGuestsAddUpWhatTheyAreGivenAndWhatTheyUse) {
  const pve_metrics::snapshot snap = walked();
  const published p = publish_snapshot(&snap);
  // Templates excluded: 100, 101, 102, 200, 201 report what they are given;
  // 300 (its node offline) reports nothing.
  EXPECT_EQ(p.gauge("guest", "total.vcpus"), 4 + 8 + 2 + 2 + 1);
  EXPECT_EQ(p.gauge("guest", "total.memory_max"), 8589934592.0 + 17179869184.0 + 4294967296.0 + 2147483648.0 + 1073741824.0);
  EXPECT_EQ(p.gauge("guest", "total.disk_max"), 34359738368.0 + 107374182400.0 + 53687091200.0 + 8589934592.0 + 8589934592.0);
  // Stopped guests use nothing; 300 is not known to use anything.
  EXPECT_EQ(p.gauge("guest", "total.memory_used"), 4294967296.0 + 1073741824.0 + 104857600.0);
  for (const char *name : {"state", "running", "cpu", "uptime"}) EXPECT_EQ(p.at("guest", std::string("total.") + name), nullptr) << name;
  const PB::Metrics::Metric *m = p.at("guest", "total.vcpus");
  EXPECT_EQ(published::labels(m), (std::map<std::string, std::string>{{"vmid", "total"}}));
  EXPECT_EQ(m->alias(), "vcpus");
  EXPECT_EQ(m->desc(), p.at("guest", "100.vcpus")->desc());
}

TEST(PveMetricsTotals, GuestsPastThePublishingLimitAreInTheTotal) {
  pve_metrics::snapshot snap;
  for (std::size_t i = 0; i < pve_metrics::max_guests + 3; ++i) {
    pve_checks::guest g;
    g.vmid = static_cast<long long>(100 + i);
    g.type = "qemu";
    g.node = "pve1";
    g.state = "running";
    g.vcpus = 2;
    snap.guests.push_back(g);
  }
  const published p = publish_snapshot(&snap);
  EXPECT_EQ(p.gauge("guest", "total.vcpus"), 2.0 * static_cast<double>(pve_metrics::max_guests + 3));
}

TEST(PveMetricsTotals, TheTotalsComeAfterEveryInstanceSoNoKeyMoves) {
  const pve_metrics::snapshot snap = walked();
  const published p = publish_snapshot(&snap);
  for (const char *section : {"node", "guest"}) {
    const std::vector<std::string> keys = keys_of(p.child(section));
    bool in_total = false;
    for (const std::string &k : keys) {
      const bool total = k.rfind("total.", 0) == 0;
      EXPECT_TRUE(total || !in_total) << section << ": " << k << " after the total";
      in_total = in_total || total;
    }
    EXPECT_TRUE(in_total) << section;
  }
  // Storage and the cluster get none.
  for (const char *section : {"storage", "cluster"}) {
    for (const std::string &k : keys_of(p.child(section))) EXPECT_NE(k.rfind("total.", 0), 0u) << section << ": " << k;
  }
}

TEST(PveMetricsLevels, TheDefaultPolicyIsFull) {
  const pve_metrics::snapshot snap = walked();
  EXPECT_EQ(publish_at(&snap, policy()).response.SerializeAsString(), publish_snapshot(&snap).response.SerializeAsString());
}

TEST(PveMetricsLevels, SummaryKeepsTheTotalsTheClusterAndTheStorageAndIsASubsetOfFull) {
  const pve_metrics::snapshot snap = walked();
  const published full = publish_snapshot(&snap);
  const published summary = publish_at(&snap, policy(level::summary));
  EXPECT_EQ(keys_of(&summary.root()), keys_of(&full.root())) << "up and the age stay";
  EXPECT_EQ(keys_of(summary.child("node")),
            (std::vector<std::string>{"total.cpus", "total.cpu", "total.memory_used", "total.memory_total", "total.rootfs_used", "total.rootfs_total"}));
  EXPECT_EQ(keys_of(summary.child("guest")), (std::vector<std::string>{"total.vcpus", "total.memory_max", "total.disk_max", "total.memory_used"}));
  // No safe total: published in full.
  EXPECT_EQ(keys_of(summary.child("storage")), keys_of(full.child("storage")));
  EXPECT_EQ(keys_of(summary.child("cluster")), keys_of(full.child("cluster")));
  for (const char *section : {"cluster", "node", "guest", "storage"}) {
    for (const std::string &k : keys_of(summary.child(section))) {
      const PB::Metrics::Metric *in_full = full.at(section, k);
      ASSERT_NE(in_full, nullptr) << section << ": " << k;
      EXPECT_EQ(summary.at(section, k)->SerializeAsString(), in_full->SerializeAsString()) << section << ": " << k;
    }
  }
}

TEST(PveMetricsLevels, OffDropsASectionAndAllOffPublishesNothing) {
  const pve_metrics::snapshot snap = walked();
  const published no_guests = publish_at(&snap, policy(level::full, {{"guest", level::off}}));
  EXPECT_EQ(no_guests.child("guest"), nullptr);
  ASSERT_NE(no_guests.child("node"), nullptr);
  EXPECT_NE(no_guests.at("node", "pve1.cpu"), nullptr);

  pve_metrics::publication p;
  p.data = &snap;
  p.up = true;
  PB::Metrics::MetricsMessage::Response none;
  pve_metrics::publish(p, &none, policy(level::off));
  EXPECT_EQ(none.bundles_size(), 0);

  // Off with one section back on: that section, and the loose up/age.
  const published only_cluster = publish_at(&snap, policy(level::off, {{"cluster", level::full}}));
  ASSERT_EQ(only_cluster.root().children_size(), 1);
  EXPECT_EQ(only_cluster.root().children(0).key(), "cluster");
  EXPECT_EQ(only_cluster.gauge("", "up"), 1);
}

// --- staleness ---------------------------------------------------------------------

TEST(PveMetricsStaleness, NothingIsUpBeforeAWalkHasSucceeded) {
  pve_metrics_refresher::status s;
  const auto p = pve_metrics_refresher::publication_of(s, std::chrono::steady_clock::now(), std::chrono::seconds(180));
  EXPECT_FALSE(p.up);
  EXPECT_LT(p.last_success_age, 0);
  EXPECT_EQ(p.data, nullptr);
}

TEST(PveMetricsStaleness, TheLastGoodWalkStandsForThreeIntervalsThenOnlyUpAndAgeRemain) {
  pve_metrics_refresher::status s;
  const auto now = std::chrono::steady_clock::now();
  s.good = std::make_shared<pve_metrics::snapshot>();
  s.good_at = now - std::chrono::seconds(30);
  s.attempted = true;
  s.last_ok = true;
  auto p = pve_metrics_refresher::publication_of(s, now, std::chrono::seconds(180));
  EXPECT_TRUE(p.up);
  EXPECT_EQ(p.last_success_age, 30);
  EXPECT_EQ(p.data, s.good.get());

  // The latest walk failed: still the last good numbers, but up says so.
  s.last_ok = false;
  s.good_at = now - std::chrono::seconds(180);
  p = pve_metrics_refresher::publication_of(s, now, std::chrono::seconds(180));
  EXPECT_FALSE(p.up);
  EXPECT_EQ(p.data, s.good.get());

  s.good_at = now - std::chrono::seconds(181);
  p = pve_metrics_refresher::publication_of(s, now, std::chrono::seconds(180));
  EXPECT_FALSE(p.up);
  EXPECT_EQ(p.last_success_age, 181);
  EXPECT_EQ(p.data, nullptr);
}

// A walk that hangs, or a thread that died, produces no failure: the last
// walk stays "ok". up must still drop with the data, or an alert on up == 0
// never fires.
TEST(PveMetricsStaleness, ASuccessTooOldToStandForTheClusterIsNotUp) {
  pve_metrics_refresher::status s;
  const auto now = std::chrono::steady_clock::now();
  s.good = std::make_shared<pve_metrics::snapshot>();
  s.attempted = true;
  s.last_ok = true;
  s.good_at = now - std::chrono::seconds(181);
  const auto p = pve_metrics_refresher::publication_of(s, now, std::chrono::seconds(180));
  EXPECT_FALSE(p.silent);
  EXPECT_FALSE(p.up);
  EXPECT_EQ(p.last_success_age, 181);
  EXPECT_EQ(p.data, nullptr);
}

TEST(PveMetricsStaleness, AFirstWalkThatNeverFinishesIsReportedDownAfterTheWindow) {
  pve_metrics_refresher::status s;
  const auto now = std::chrono::steady_clock::now();
  EXPECT_TRUE(pve_metrics_refresher::publication_of(s, now, std::chrono::seconds(180)).silent) << "not started: nothing to say";

  s.started = true;
  s.started_at = now - std::chrono::seconds(30);
  EXPECT_TRUE(pve_metrics_refresher::publication_of(s, now, std::chrono::seconds(180)).silent) << "the first walk may still be running";

  s.started_at = now - std::chrono::seconds(181);
  const auto p = pve_metrics_refresher::publication_of(s, now, std::chrono::seconds(180));
  EXPECT_FALSE(p.silent);
  EXPECT_FALSE(p.up);
  EXPECT_LT(p.last_success_age, 0) << "no success, so no age";
  EXPECT_EQ(p.data, nullptr);
}

// --- the refresher thread ------------------------------------------------------------

namespace {

// Polls `cond` for up to five seconds.
template <class Cond>
bool eventually(Cond cond) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < deadline) {
    if (cond()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return cond();
}

struct recorder {
  std::atomic<int> walks{0};
  std::atomic<int> problems{0};
  std::atomic<int> recoveries{0};
  std::atomic<int> deaths{0};
};

std::shared_ptr<pve_metrics_refresher> make_refresher(recorder &r, pve_metrics_refresher::walk_fn walk, int interval_seconds = 60) {
  return std::make_shared<pve_metrics_refresher>(
      std::chrono::seconds(interval_seconds), walk, [&r](const std::string &) { ++r.deaths; },
      [&r](const bool problem, const std::string &) { problem ? ++r.problems : ++r.recoveries; });
}

}  // namespace

TEST(PveMetricsRefresher, StartsOnceWalksAtOnceAndStopsWithoutWaitingForTheInterval) {
  recorder r;
  auto refresher = make_refresher(r, [&r](pve_metrics::snapshot &out, std::string &, const std::function<bool()> &) {
    ++r.walks;
    out.version.version = "9.0.3";
    return true;
  });
  EXPECT_FALSE(refresher->running());
  EXPECT_FALSE(refresher->get().attempted);
  refresher->ensure_started();
  refresher->ensure_started();
  ASSERT_TRUE(eventually([&]() { return refresher->get().walks == 1; }));
  const pve_metrics_refresher::status s = refresher->get();
  EXPECT_TRUE(s.attempted);
  EXPECT_TRUE(s.last_ok);
  ASSERT_TRUE(s.good);
  EXPECT_EQ(s.good->version.version, "9.0.3");
  EXPECT_TRUE(refresher->running());

  // The next walk is a minute away; stop does not wait for it.
  const auto before = std::chrono::steady_clock::now();
  refresher->stop();
  EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(2));
  EXPECT_FALSE(refresher->running());
  EXPECT_EQ(r.walks.load(), 1);  // one thread, one walk
  EXPECT_EQ(r.deaths.load(), 0);

  // Stopped is final: a fetchMetrics racing a reload cannot bring it back.
  refresher->ensure_started();
  EXPECT_FALSE(refresher->running());
  EXPECT_EQ(r.walks.load(), 1);
}

TEST(PveMetricsRefresher, AReloadsReplacementStartsAfresh) {
  recorder r;
  const auto walk = [&r](pve_metrics::snapshot &, std::string &, const std::function<bool()> &) {
    ++r.walks;
    return true;
  };
  auto first = make_refresher(r, walk);
  first->ensure_started();
  ASSERT_TRUE(eventually([&]() { return first->get().walks == 1; }));
  first->stop();
  auto second = make_refresher(r, walk);
  EXPECT_FALSE(second->get().attempted);  // nothing carried over
  second->ensure_started();
  ASSERT_TRUE(eventually([&]() { return second->get().walks == 1; }));
  EXPECT_EQ(r.walks.load(), 2);
  second.reset();  // the destructor stops and joins
  EXPECT_EQ(r.deaths.load(), 0);
}

TEST(PveMetricsRefresher, AFailedWalkKeepsTheLastGoodOneAndIsLoggedOncePerOutage) {
  recorder r;
  std::atomic<bool> fail{false};
  auto refresher = make_refresher(
      r,
      [&](pve_metrics::snapshot &out, std::string &error, const std::function<bool()> &) {
        ++r.walks;
        if (fail.load()) {
          error = "HTTP 401";
          return false;
        }
        out.version.version = "9.0.3";
        return true;
      },
      1);
  refresher->ensure_started();
  ASSERT_TRUE(eventually([&]() { return refresher->get().walks >= 1; }));
  fail = true;
  ASSERT_TRUE(eventually([&]() { return refresher->get().walks >= 3; }));
  const pve_metrics_refresher::status s = refresher->get();
  EXPECT_FALSE(s.last_ok);
  ASSERT_TRUE(s.good);
  EXPECT_EQ(s.good->version.version, "9.0.3");
  // The refresher publishes a walk's status before it logs about it, so the
  // log line is waited for rather than read the moment the status shows.
  EXPECT_TRUE(eventually([&]() { return r.problems.load() == 1; }));
  EXPECT_EQ(r.problems.load(), 1);
  fail = false;
  ASSERT_TRUE(eventually([&]() { return refresher->get().last_ok; }));
  EXPECT_TRUE(eventually([&]() { return r.recoveries.load() == 1; }));
  EXPECT_EQ(r.recoveries.load(), 1);
  refresher->stop();
}

TEST(PveMetricsRefresher, AnExceptionFromTheWalkIsAFailedWalkNotADeadThread) {
  recorder r;
  auto refresher = make_refresher(
      r,
      [&r](pve_metrics::snapshot &, std::string &, const std::function<bool()> &) -> bool {
        ++r.walks;
        throw std::runtime_error("boom");
      },
      1);
  refresher->ensure_started();
  ASSERT_TRUE(eventually([&]() { return refresher->get().walks >= 2; }));
  EXPECT_FALSE(refresher->get().last_ok);
  EXPECT_EQ(r.deaths.load(), 0);
  EXPECT_TRUE(refresher->running());
  refresher->stop();
}

TEST(PveMetricsRefresher, StopEndsAWalkInFlightAtItsNextCheck) {
  recorder r;
  std::atomic<bool> in_walk{false};
  auto refresher = make_refresher(r, [&](pve_metrics::snapshot &, std::string &error, const std::function<bool()> &stopping) {
    in_walk = true;
    // A walk checks between requests; this one has nothing but checks.
    while (!stopping()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    error = "stopping";
    return false;
  });
  refresher->ensure_started();
  ASSERT_TRUE(eventually([&]() { return in_walk.load(); }));
  const auto before = std::chrono::steady_clock::now();
  refresher->stop();
  EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(2));
  // The interrupted walk is not a result.
  EXPECT_FALSE(refresher->get().attempted);
  EXPECT_EQ(r.problems.load(), 0);
}

TEST(PveMetricsRefresher, ALoggerThatThrowsCostsTheLineNotTheThread) {
  std::atomic<int> walks{0};
  std::atomic<int> deaths{0};
  auto refresher = std::make_shared<pve_metrics_refresher>(
      std::chrono::seconds(1),
      [&walks](pve_metrics::snapshot &, std::string &error, const std::function<bool()> &) {
        ++walks;
        error = "HTTP 503";
        return false;
      },
      [&deaths](const std::string &) { ++deaths; }, [](const bool, const std::string &) { throw std::runtime_error("log sink gone"); });
  refresher->ensure_started();
  ASSERT_TRUE(eventually([&]() { return walks.load() >= 2; })) << "the walk after the throwing log line still ran";
  EXPECT_EQ(deaths.load(), 0);
  EXPECT_TRUE(refresher->running());
  refresher->stop();
}

// A body that dies (anything but a std::exception escapes the walk) is
// reported by the guard and started again by the next ensure_started, at
// most once per interval.
TEST(PveMetricsRefresher, ADeadThreadIsStartedAgain) {
  recorder r;
  std::atomic<bool> die{true};
  auto refresher = make_refresher(
      r,
      [&](pve_metrics::snapshot &out, std::string &, const std::function<bool()> &) -> bool {
        ++r.walks;
        if (die.exchange(false)) throw 42;
        out.version.version = "9.0.3";
        return true;
      },
      1);
  refresher->ensure_started();
  ASSERT_TRUE(eventually([&]() { return r.deaths.load() == 1; }));
  ASSERT_TRUE(eventually([&]() { return !refresher->running(); }));
  refresher->ensure_started();
  EXPECT_EQ(refresher->get().restarts, 0) << "not within the interval of the last start";
  ASSERT_TRUE(eventually([&]() {
    refresher->ensure_started();
    return refresher->get().last_ok;
  }));
  EXPECT_EQ(refresher->get().restarts, 1);
  EXPECT_TRUE(refresher->running());
  EXPECT_GE(r.walks.load(), 2);
  refresher->stop();
  EXPECT_FALSE(refresher->running());
}
