// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The payload parsing and the node-scope resolution, against canned API
// answers: no agent, no HTTP.

#include "pve_model.hpp"

#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <string>
#include <vector>

#include "pve_payloads.hpp"
#include "pve_scope.hpp"

namespace {

boost::json::value data_of(const char *payload) { return boost::json::parse(payload).as_object().at("data"); }

}  // namespace

// --- /version -----------------------------------------------------------------

TEST(PveModel, VersionIsRead) {
  pve_checks::version_info v;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_version(data_of(pve_payloads::version()), v, error)) << error;
  EXPECT_EQ(v.version, "9.0.3");
  EXPECT_EQ(v.release, "9.0");
  EXPECT_EQ(v.repoid, "9f36c4b1ad5d8f6b");
}

TEST(PveModel, VersionWithoutAVersionIsRefused) {
  pve_checks::version_info v;
  std::string error;
  EXPECT_FALSE(pve_checks::parse_version(boost::json::parse(R"({"release":"9.0"})"), v, error));
  EXPECT_EQ(error, "/version: no version reported");
  EXPECT_FALSE(pve_checks::parse_version(boost::json::parse("[]"), v, error));
}

// --- /cluster/status ------------------------------------------------------------

TEST(PveModel, ClusterStatusWithAnOfflineNode) {
  pve_checks::cluster_status s;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_cluster_status(data_of(pve_payloads::cluster_status_pve3_offline()), s, error)) << error;
  EXPECT_TRUE(s.clustered);
  EXPECT_EQ(s.name, "prod");
  EXPECT_TRUE(s.quorate);
  EXPECT_EQ(s.config_version, 7);
  EXPECT_EQ(s.expected_nodes, 3);
  ASSERT_EQ(s.nodes.size(), 3u);
  EXPECT_EQ(s.online(), 2);
  EXPECT_EQ(s.local_node(), "pve1");
  EXPECT_EQ(s.nodes[2].name, "pve3");
  EXPECT_FALSE(s.nodes[2].online);
  EXPECT_EQ(s.nodes[1].ip, "10.0.0.12");
  EXPECT_EQ(s.nodes[1].nodeid, 2);
  EXPECT_EQ(s.names(), (std::vector<std::string>{"pve1", "pve2", "pve3"}));
}

TEST(PveModel, ClusterWithoutQuorum) {
  pve_checks::cluster_status s;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_cluster_status(data_of(pve_payloads::cluster_status_no_quorum()), s, error)) << error;
  EXPECT_TRUE(s.clustered);
  EXPECT_FALSE(s.quorate);
  EXPECT_EQ(s.online(), 1);
}

TEST(PveModel, StandaloneNodeIsNotAnError) {
  pve_checks::cluster_status s;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_cluster_status(data_of(pve_payloads::cluster_status_standalone()), s, error)) << error;
  EXPECT_FALSE(s.clustered);
  EXPECT_TRUE(s.name.empty());
  EXPECT_TRUE(s.quorate) << "a standalone node is trivially quorate";
  ASSERT_EQ(s.nodes.size(), 1u);
  EXPECT_EQ(s.online(), 1);
  EXPECT_EQ(s.local_node(), "pve");
}

TEST(PveModel, FlagsAreReadInEveryFormPveUses) {
  // 0/1 integers are the documented form; booleans and strings are accepted
  // so a release that changes the encoding does not flip every flag to false.
  pve_checks::cluster_status s;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_cluster_status(boost::json::parse(R"([
      {"type":"cluster","name":"c","quorate":true},
      {"type":"node","name":"a","online":"1","local":true},
      {"type":"node","name":"b","online":false},
      {"type":"node","name":"c"}])"),
                                               s, error))
      << error;
  EXPECT_TRUE(s.quorate);
  EXPECT_TRUE(s.nodes[0].online);
  EXPECT_TRUE(s.nodes[0].local);
  EXPECT_FALSE(s.nodes[1].online);
  EXPECT_FALSE(s.nodes[2].online) << "a remote node without the flag is not assumed online";
}

TEST(PveModel, ALocalNodeWithoutAnOnlineFlagAnsweredSoItIsOnline) {
  pve_checks::cluster_status s;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_cluster_status(boost::json::parse(R"([{"type":"node","name":"pve","local":1}])"), s, error)) << error;
  EXPECT_EQ(s.online(), 1);
}

TEST(PveModel, ClusterStatusMustListNodes) {
  pve_checks::cluster_status s;
  std::string error;
  EXPECT_FALSE(pve_checks::parse_cluster_status(boost::json::parse(R"([{"type":"cluster","name":"c","quorate":1}])"), s, error));
  EXPECT_EQ(error, "/cluster/status: no node entries");
  EXPECT_FALSE(pve_checks::parse_cluster_status(boost::json::parse("{}"), s, error));
  EXPECT_EQ(error, "/cluster/status: expected a list");
}

// --- /cluster/resources?type=vm -------------------------------------------------

TEST(PveModel, GuestsAreRead) {
  std::vector<pve_checks::guest> guests;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_guests(data_of(pve_payloads::cluster_resources_vm()), guests, error)) << error;
  ASSERT_EQ(guests.size(), 7u);

  const pve_checks::guest &web = guests[0];
  EXPECT_EQ(web.id, "qemu/100");
  EXPECT_EQ(web.vmid, 100);
  EXPECT_EQ(web.name, "web01");
  EXPECT_EQ(web.type, "qemu");
  EXPECT_EQ(web.node, "pve1");
  EXPECT_EQ(web.state, "running");
  EXPECT_EQ(web.ha_state, "started");
  EXPECT_EQ(web.tags, "prod;web");
  EXPECT_EQ(web.pool, "production");
  EXPECT_FALSE(web.is_template);
  EXPECT_EQ(web.vcpus, 4);
  EXPECT_NEAR(web.cpu_pct(), 25.12, 0.0001);
  EXPECT_EQ(web.memory, 4294967296LL);
  EXPECT_EQ(web.memory_max, 8589934592LL);
  EXPECT_DOUBLE_EQ(web.memory_pct(), 50.0);
  EXPECT_EQ(web.disk_max, 34359738368LL);
  EXPECT_EQ(web.uptime, 86400);
  EXPECT_TRUE(web.lock.empty());

  EXPECT_EQ(guests[2].lock, "backup");
  EXPECT_TRUE(guests[3].is_template);
  EXPECT_EQ(guests[4].type, "lxc");
  EXPECT_EQ(guests[4].disk, 1073741824LL);
  EXPECT_EQ(guests[5].ha_state, "error");

  // A guest on an offline node comes with little more than its identity.
  const pve_checks::guest &legacy = guests[6];
  EXPECT_EQ(legacy.state, "unknown");
  EXPECT_EQ(legacy.memory_max, 0);
  EXPECT_DOUBLE_EQ(legacy.memory_pct(), 0.0) << "no division by a zero memory_max";
}

TEST(PveModel, NonGuestEntriesAreSkipped) {
  std::vector<pve_checks::guest> guests;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_guests(boost::json::parse(R"([
      {"id":"node/pve1","type":"node","node":"pve1","status":"online"},
      {"id":"storage/pve1/local","type":"storage","node":"pve1"},
      {"id":"lxc/105","type":"lxc","vmid":"105","node":"pve1","status":"running"}])"),
                                       guests, error));
  ASSERT_EQ(guests.size(), 1u);
  EXPECT_EQ(guests[0].vmid, 105) << "a vmid sent as a string is still read";
  EXPECT_EQ(guests[0].label(), "105") << "a guest without a name is shown by its vmid";
}

TEST(PveModel, AGuestWithoutAnIdGetsOneFromTypeAndVmid) {
  pve_checks::guest g;
  ASSERT_TRUE(pve_checks::parse_guest(boost::json::parse(R"({"type":"qemu","vmid":123})").as_object(), g));
  EXPECT_EQ(g.id, "qemu/123");
}

// --- node scope -----------------------------------------------------------------

namespace {
const std::vector<std::string> kNodes = {"pve1", "pve2", "pve3"};
}

TEST(PveScope, EmptyMeansThisHostWhenItIsAClusterNode) {
  pve_checks::node_scope scope;
  std::string error;
  ASSERT_TRUE(pve_checks::resolve_node_scope("", "PVE2.example.com", kNodes, scope, error)) << error;
  EXPECT_FALSE(scope.all);
  EXPECT_EQ(scope.nodes, std::vector<std::string>{"pve2"}) << "the cluster's spelling, matched on the short name, case-insensitively";
  EXPECT_EQ(scope.how, "node pve2 (this host)");
  EXPECT_TRUE(scope.contains("pve2"));
  EXPECT_FALSE(scope.contains("pve1"));
}

TEST(PveScope, EmptyMeansEveryNodeWhenTheAgentIsElsewhere) {
  pve_checks::node_scope scope;
  std::string error;
  ASSERT_TRUE(pve_checks::resolve_node_scope("", "monitor01", kNodes, scope, error)) << error;
  EXPECT_TRUE(scope.all);
  EXPECT_EQ(scope.how, "all nodes");
  EXPECT_TRUE(scope.contains("pve3"));
  // An unknown host name (the lookup failed) is "elsewhere" too.
  ASSERT_TRUE(pve_checks::resolve_node_scope("", "", kNodes, scope, error)) << error;
  EXPECT_TRUE(scope.all);
}

TEST(PveScope, StarIsEveryNodeAndNeedsNoNodeList) {
  EXPECT_FALSE(pve_checks::scope_needs_node_list(" * "));
  EXPECT_TRUE(pve_checks::scope_needs_node_list(""));
  EXPECT_TRUE(pve_checks::scope_needs_node_list("pve1"));
  pve_checks::node_scope scope;
  std::string error;
  ASSERT_TRUE(pve_checks::resolve_node_scope("*", "pve1", kNodes, scope, error)) << error;
  EXPECT_TRUE(scope.all);
}

TEST(PveScope, ExplicitNodesAreCheckedAgainstTheCluster) {
  pve_checks::node_scope scope;
  std::string error;
  ASSERT_TRUE(pve_checks::resolve_node_scope("pve1, PVE3", "pve2", kNodes, scope, error)) << error;
  EXPECT_FALSE(scope.all);
  EXPECT_EQ(scope.nodes, (std::vector<std::string>{"pve1", "pve3"}));
  EXPECT_EQ(scope.how, "nodes pve1, pve3");
  EXPECT_FALSE(scope.contains("pve2"));

  EXPECT_FALSE(pve_checks::resolve_node_scope("pve1,pve9", "pve2", kNodes, scope, error));
  EXPECT_EQ(error,
            "Invalid `node` under [/settings/proxmox]: 'pve9' is not a node of this cluster (nodes: pve1, pve2, pve3). Leave it empty for this host "
            "(or every node when the agent is not on one), or use * for every node");
}

// --- /cluster/resources?type=node ---------------------------------------------

TEST(PveModel, NodesAreReadAndAnOfflineNodeHasNoUsage) {
  std::vector<pve_checks::node_resource> nodes;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_nodes(data_of(pve_payloads::cluster_resources_node()), nodes, error)) << error;
  ASSERT_EQ(nodes.size(), 3u);
  EXPECT_EQ(nodes[0].name, "pve1");
  EXPECT_TRUE(nodes[0].online());
  EXPECT_EQ(nodes[0].cpus, 16);
  EXPECT_NEAR(nodes[0].cpu_pct(), 4.12, 0.001);
  EXPECT_NEAR(nodes[0].memory_pct(), 31.25, 0.001);
  EXPECT_NEAR(nodes[0].disk_pct(), 12.0, 0.001);
  EXPECT_EQ(nodes[0].uptime, 1209600);
  EXPECT_EQ(nodes[2].name, "pve3");
  EXPECT_EQ(nodes[2].state, "offline");
  EXPECT_FALSE(nodes[2].online());
  EXPECT_EQ(nodes[2].cpus, 8);
  EXPECT_EQ(nodes[2].memory_max, 0);
  EXPECT_EQ(nodes[2].memory_pct(), 0.0);
  EXPECT_TRUE(nodes[0].reports_usage());
  EXPECT_FALSE(nodes[2].reports_usage());
}

TEST(PveModel, CpuPercentIsRoundedToTwoDecimals) {
  // 0.2512 * 100 is 25.119999999999997 in a double; the published value is
  // the double nearest 25.12, which prints as 25.12.
  EXPECT_EQ(pve_checks::cpu_percent(0.2512), 25.12);
  EXPECT_EQ(pve_checks::cpu_percent(0.0312), 3.12);
  EXPECT_EQ(pve_checks::cpu_percent(0.0021), 0.21);
  EXPECT_EQ(pve_checks::cpu_percent(0.123456), 12.35);
  EXPECT_EQ(pve_checks::cpu_percent(0.0), 0.0);
  EXPECT_EQ(pve_checks::cpu_percent(1.0), 100.0);
}

TEST(PveModel, AGuestReportsUsageUnlessItsStateIsUnknownOrMissing) {
  pve_checks::guest g;
  for (const char *state : {"running", "stopped", "paused"}) {
    g.state = state;
    EXPECT_TRUE(g.reports_usage()) << state;
  }
  for (const char *state : {"unknown", "missing", ""}) {
    g.state = state;
    EXPECT_FALSE(g.reports_usage()) << state;
  }
}

TEST(PveModel, NodeListSkipsOtherResourcesAndRefusesANonList) {
  std::vector<pve_checks::node_resource> nodes;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_nodes(data_of(pve_payloads::cluster_resources_vm()), nodes, error)) << error;
  EXPECT_TRUE(nodes.empty());
  EXPECT_FALSE(pve_checks::parse_nodes(boost::json::parse("{}"), nodes, error));
  EXPECT_EQ(error, "/cluster/resources: expected a list");
}

// --- /cluster/resources?type=storage ------------------------------------------

namespace {
std::vector<pve_checks::storage_entry> prod_storage() {
  std::vector<pve_checks::storage_entry> out;
  std::string error;
  EXPECT_TRUE(pve_checks::parse_storages(data_of(pve_payloads::cluster_resources_storage()), out, error)) << error;
  return out;
}
const pve_checks::storage_row *row_named(const std::vector<pve_checks::storage_row> &rows, const std::string &label) {
  for (const auto &r : rows) {
    if (r.label == label) return &r;
  }
  return nullptr;
}
}  // namespace

TEST(PveModel, StorageEntriesAreRead) {
  const auto entries = prod_storage();
  ASSERT_EQ(entries.size(), 12u);
  EXPECT_EQ(entries[0].name, "ceph-vm");
  EXPECT_EQ(entries[0].node, "pve1");
  EXPECT_EQ(entries[0].type, "rbd");
  EXPECT_EQ(entries[0].content, "images,rootdir");
  EXPECT_TRUE(entries[0].shared);
  EXPECT_TRUE(entries[0].available());
  EXPECT_EQ(entries[0].used, 4000000000000LL);
  EXPECT_EQ(entries[0].size, 10000000000000LL);
  EXPECT_FALSE(entries[1].shared);
  EXPECT_EQ(entries[8].state, "unknown");
}

TEST(PveModel, ASharedStorageIsOneRowANodeLocalOneIsOnePerNode) {
  const auto rows = pve_checks::group_storages(prod_storage(), [](const std::string &) { return true; });
  std::vector<std::string> labels;
  for (const auto &r : rows) labels.push_back(r.label);
  EXPECT_EQ(labels, (std::vector<std::string>{"ceph-vm", "pve1/local", "pve1/local-lvm", "nfs-backup", "pve2/local", "pve2/local-lvm", "pve3/local",
                                              "pve3/local-lvm"}));

  const auto *ceph = row_named(rows, "ceph-vm");
  ASSERT_NE(ceph, nullptr);
  EXPECT_EQ(ceph->nodes, (std::vector<std::string>{"pve1", "pve2", "pve3"}));
  EXPECT_EQ(ceph->unavailable, std::vector<std::string>{"pve3"});
  EXPECT_EQ(ceph->state, "unknown") << "not available on every node that reports it";
  EXPECT_EQ(ceph->used, 4000000000000LL) << "usage from a node that has it available";
  EXPECT_NEAR(ceph->used_pct(), 40.0, 0.001);
  EXPECT_NEAR(ceph->free_pct(), 60.0, 0.001);
  EXPECT_EQ(ceph->free(), 6000000000000LL);

  const auto *pve3 = row_named(rows, "pve3/local");
  ASSERT_NE(pve3, nullptr);
  EXPECT_EQ(pve3->state, "unknown");
  EXPECT_EQ(pve3->size, 0);
  EXPECT_EQ(pve3->used_pct(), 0.0);
}

TEST(PveModel, StorageScopeDropsOtherNodesSoASharedStorageCanBeAvailable) {
  const auto rows = pve_checks::group_storages(prod_storage(), [](const std::string &n) { return n == "pve1" || n == "pve2"; });
  ASSERT_EQ(rows.size(), 6u);
  const auto *nfs = row_named(rows, "nfs-backup");
  ASSERT_NE(nfs, nullptr);
  EXPECT_EQ(nfs->state, "available");
  EXPECT_EQ(nfs->nodes, (std::vector<std::string>{"pve1", "pve2"}));
  EXPECT_TRUE(nfs->unavailable.empty());
  EXPECT_NEAR(nfs->used_pct(), 87.5, 0.001);
  EXPECT_EQ(row_named(rows, "pve3/local"), nullptr);
}

TEST(PveModel, StorageAvailableOnALaterNodeTakesItsUsage) {
  std::vector<pve_checks::storage_entry> entries;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_storages(boost::json::parse(R"([
    {"type":"storage","storage":"nfs","node":"a","shared":1,"status":"unknown"},
    {"type":"storage","storage":"nfs","node":"b","shared":1,"status":"available","disk":10,"maxdisk":40},
    {"type":"node","node":"a"},
    {"type":"storage","node":"c"}
  ])"),
                                         entries, error))
      << error;
  ASSERT_EQ(entries.size(), 2u) << "a node entry and a storage without a name are skipped";
  const auto rows = pve_checks::group_storages(entries, [](const std::string &) { return true; });
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].state, "unknown");
  EXPECT_EQ(rows[0].unavailable, std::vector<std::string>{"a"});
  EXPECT_EQ(rows[0].used, 10);
  EXPECT_EQ(rows[0].size, 40);
  EXPECT_EQ(pve_checks::join_names(rows[0].nodes), "a,b");
}

// --- tolerant field reading -------------------------------------------------------

TEST(PveModel, FlagsInEveryJsonEncodingAndAnythingElseIsFalse) {
  const boost::json::object o = boost::json::parse(R"({"b":true,"i":1,"i0":0,"u":18446744073709551615,"d":1.0,"d0":0.0,
      "s1":"1","st":"true","s0":"0","sy":"yes","n":null,"a":[1]})")
                                    .as_object();
  EXPECT_TRUE(pve_checks::get_flag(o, "b"));
  EXPECT_TRUE(pve_checks::get_flag(o, "i"));
  EXPECT_FALSE(pve_checks::get_flag(o, "i0"));
  EXPECT_TRUE(pve_checks::get_flag(o, "u")) << "a value only uint64 can hold";
  EXPECT_TRUE(pve_checks::get_flag(o, "d"));
  EXPECT_FALSE(pve_checks::get_flag(o, "d0"));
  EXPECT_TRUE(pve_checks::get_flag(o, "s1"));
  EXPECT_TRUE(pve_checks::get_flag(o, "st"));
  EXPECT_FALSE(pve_checks::get_flag(o, "s0"));
  EXPECT_FALSE(pve_checks::get_flag(o, "sy")) << "only the spellings PVE uses";
  EXPECT_FALSE(pve_checks::get_flag(o, "n"));
  EXPECT_FALSE(pve_checks::get_flag(o, "a"));
  EXPECT_FALSE(pve_checks::get_flag(o, "absent"));
}

TEST(PveModel, NumbersInEveryJsonEncoding) {
  const boost::json::object o = boost::json::parse(R"({"d":0.25,"i":-3,"u":18446744073709551615,"s":"7","bad":"seven","n":null})").as_object();
  EXPECT_DOUBLE_EQ(pve_checks::get_double(o, "d"), 0.25);
  EXPECT_DOUBLE_EQ(pve_checks::get_double(o, "i"), -3.0);
  EXPECT_DOUBLE_EQ(pve_checks::get_double(o, "u"), 18446744073709551615.0);
  EXPECT_DOUBLE_EQ(pve_checks::get_double(o, "n"), 0.0);
  EXPECT_DOUBLE_EQ(pve_checks::get_double(o, "absent"), 0.0);
  EXPECT_EQ(pve_checks::get_int_or_string(o, "s"), 7);
  EXPECT_EQ(pve_checks::get_int_or_string(o, "bad"), 0) << "a vmid that is not a number reads as 0, not an exception";
  EXPECT_EQ(pve_checks::get_int_or_string(o, "i"), -3);
}

TEST(PveModel, VersionThatIsNotAnObjectIsRefused) {
  pve_checks::version_info v;
  std::string error;
  EXPECT_FALSE(pve_checks::parse_version(boost::json::parse("\"9.0.3\""), v, error));
  EXPECT_EQ(error, "/version: expected an object");
}

TEST(PveModel, ClusterStatusSkipsJunkAndNamelessNodes) {
  pve_checks::cluster_status s;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_cluster_status(boost::json::parse(R"([
      "junk", 7,
      {"type":"node","online":1},
      {"type":"qdevice","name":"qd"},
      {"type":"node","name":"pve1","online":1}])"),
                                               s, error))
      << error;
  ASSERT_EQ(s.nodes.size(), 1u) << "a node entry without a name, a non-node type and non-objects are skipped";
  EXPECT_EQ(s.nodes[0].name, "pve1");
  EXPECT_EQ(s.local_node(), "") << "no entry is marked local: the agent asked from outside";
  EXPECT_EQ(pve_checks::join_names(s.names()), "pve1");
  EXPECT_EQ(pve_checks::join_names({}), "");
  EXPECT_EQ(pve_checks::join_names({"a", "b"}), "a,b");
}

TEST(PveModel, GuestListSkipsNonObjectsAndRefusesANonList) {
  std::vector<pve_checks::guest> guests;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_guests(boost::json::parse(R"([1,"x",null,{"type":"lxc","vmid":200,"status":"running"}])"), guests, error)) << error;
  ASSERT_EQ(guests.size(), 1u);
  EXPECT_EQ(guests[0].id, "lxc/200");
  EXPECT_FALSE(pve_checks::parse_guests(boost::json::parse("{}"), guests, error));
  EXPECT_EQ(error, "/cluster/resources: expected a list");
  EXPECT_TRUE(guests.empty()) << "a refused answer leaves no stale guests";
}

TEST(PveModel, GuestPercentagesWithNothingAllocated) {
  pve_checks::guest g;
  g.cpu = 0.5;
  g.memory = 100;
  EXPECT_DOUBLE_EQ(g.cpu_pct(), 50.0);
  EXPECT_DOUBLE_EQ(g.memory_pct(), 0.0) << "no memory_max: 0, not a division by zero";
  g.memory_max = 400;
  EXPECT_DOUBLE_EQ(g.memory_pct(), 25.0);
}

TEST(PveModel, NodeListSkipsJunkAndANodeWithoutAStatusIsUnknown) {
  std::vector<pve_checks::node_resource> nodes;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_nodes(boost::json::parse(R"([
      "junk",
      {"type":"node","status":"online"},
      {"type":"node","node":"pve1","maxcpu":4,"mem":5,"maxmem":10}])"),
                                      nodes, error))
      << error;
  ASSERT_EQ(nodes.size(), 1u) << "a node entry without a node name is skipped";
  EXPECT_EQ(nodes[0].state, "unknown");
  EXPECT_FALSE(nodes[0].online());
  EXPECT_EQ(nodes[0].cpus, 4);
  EXPECT_EQ(nodes[0].memory, 0) << "usage is only read for an online node";
  EXPECT_DOUBLE_EQ(nodes[0].memory_pct(), 0.0);
  EXPECT_DOUBLE_EQ(nodes[0].disk_pct(), 0.0);
}

TEST(PveModel, StorageListSkipsJunkRefusesANonListAndDefaultsTheState) {
  std::vector<pve_checks::storage_entry> out;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_storages(boost::json::parse(R"([
      "junk",
      {"type":"node","node":"pve1"},
      {"type":"storage","node":"pve1"},
      {"type":"storage","storage":"local","node":"pve1","shared":"1"}])"),
                                         out, error))
      << error;
  ASSERT_EQ(out.size(), 1u) << "non-objects, other types and a storage without a name are skipped";
  EXPECT_EQ(out[0].state, "unknown");
  EXPECT_TRUE(out[0].shared);
  EXPECT_FALSE(out[0].available());
  EXPECT_FALSE(pve_checks::parse_storages(boost::json::parse("{}"), out, error));
  EXPECT_EQ(error, "/cluster/resources: expected a list");
}

TEST(PveModel, StorageUsageNeverGoesNegativeOrDividesByZero) {
  pve_checks::storage_row row;
  EXPECT_EQ(row.free(), 0);
  EXPECT_DOUBLE_EQ(row.used_pct(), 0.0);
  EXPECT_DOUBLE_EQ(row.free_pct(), 0.0);
  row.used = 150;
  row.size = 100;  // a thin pool can report more used than its size
  EXPECT_EQ(row.free(), 0);
  EXPECT_DOUBLE_EQ(row.free_pct(), 0.0);
  EXPECT_DOUBLE_EQ(row.used_pct(), 150.0);
  row.used = 25;
  EXPECT_EQ(row.free(), 75);
  EXPECT_DOUBLE_EQ(row.free_pct(), 75.0);
}

TEST(PveModel, ASharedStorageUnavailableEverywhereKeepsTheFirstState) {
  std::vector<pve_checks::storage_entry> entries;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_storages(boost::json::parse(R"([
      {"type":"storage","storage":"nfs","node":"pve1","shared":1,"status":"unknown"},
      {"type":"storage","storage":"nfs","node":"pve2","shared":1,"status":"disabled"}])"),
                                         entries, error))
      << error;
  const auto rows = pve_checks::group_storages(entries, [](const std::string &) { return true; });
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].state, "unknown") << "the first status that is not available is the row's";
  EXPECT_EQ(rows[0].unavailable, (std::vector<std::string>{"pve1", "pve2"}));
  EXPECT_FALSE(rows[0].have_usage);
}

// --- node scope ---------------------------------------------------------------------

TEST(PveScope, ASettingOfOnlySeparatorsIsEveryNode) {
  pve_checks::node_scope scope;
  std::string error;
  ASSERT_TRUE(pve_checks::resolve_node_scope(" , ,", "pve2", kNodes, scope, error)) << error;
  EXPECT_TRUE(scope.all);
  EXPECT_EQ(scope.how, "all nodes");
}

TEST(PveScope, OneExplicitNodeAndTheShortHostName) {
  pve_checks::node_scope scope;
  std::string error;
  ASSERT_TRUE(pve_checks::resolve_node_scope("PVE2", "monitor01", kNodes, scope, error)) << error;
  EXPECT_EQ(scope.how, "node pve2");
  EXPECT_TRUE(scope.contains("Pve2")) << "contains() is case-insensitive too";
  EXPECT_EQ(pve_checks::short_host_name("PVE1.Example.COM"), "pve1");
  EXPECT_EQ(pve_checks::short_host_name("pve1"), "pve1");
}
