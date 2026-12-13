// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The `proxmox` fact set against canned API answers: what each part
// requests, the record ids, the scope and the failure contract.

#include "pve_facts.hpp"

#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <cstdio>
#include <map>
#include <memory>
#include <nscapi/nscapi_facts_helper.hpp>
#include <nscapi/nscapi_facts_test_helper.hpp>
#include <string>
#include <vector>

#include "pve_payloads.hpp"

namespace {

using nscapi::facts::testing::error_of;
using nscapi::facts::testing::gathered_of;
using nscapi::facts::testing::json_of;

const char *const SECRET = "5f0c3a8e-9d1b-4c7e-a2f6-1b8d0e4c9a77";

struct fake_cluster {
  std::map<std::string, std::string> routes;
  std::map<std::string, std::pair<long, std::string>> errors;
  std::vector<std::string> requests;

  fake_cluster() {
    routes["/version"] = pve_payloads::version();
    routes["/cluster/status"] = pve_payloads::cluster_status_healthy();
    routes["/cluster/resources?type=vm"] = pve_payloads::cluster_resources_vm();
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

pve_checks::settings configured(const std::string &node = "*", const std::string &host = "monitor01") {
  pve_checks::settings s;
  s.url = "https://pve1.example.com:8006";
  s.token_id = "nscp@pve!monitoring";
  s.token_secret = SECRET;
  s.node = node;
  s.local_hostname = host;
  return s;
}

pve_facts::selection everything() {
  pve_facts::selection what;
  what.cluster = what.vms = what.containers = true;
  return what;
}

// Run one round: gather, and publish only when it worked.
struct facts_round {
  bool ok = false;
  std::string error;
  nscapi::facts::response out;
  boost::json::object set;
};

facts_round run(fake_cluster &api, const pve_facts::selection &what, const pve_checks::settings &s) {
  facts_round r;
  pve_checks::target t;
  EXPECT_TRUE(pve_checks::resolve_target(s, t, r.error)) << r.error;
  pve_checks::api_client client(t, api.fetcher(), std::make_shared<pve_checks::failover_memory>());
  pve_facts::snapshot snap;
  r.ok = pve_facts::gather(what, client, s, snap, r.error);
  if (r.ok) {
    pve_facts::publish(what, snap, 1767225600, r.out);
    const std::string json = json_of(r.out, "proxmox");
    const boost::json::value v = boost::json::parse(json);
    if (v.is_object()) r.set = v.as_object();
  }
  return r;
}

std::vector<std::string> ids_of(const boost::json::object &set, const char *key) {
  std::vector<std::string> out;
  if (const boost::json::value *list = set.if_contains(key)) {
    for (const auto &rec : list->as_array()) out.push_back(std::string(rec.as_object().at("id").as_string().c_str()));
  }
  return out;
}

const boost::json::object *record(const boost::json::object &set, const char *key, const std::string &id) {
  for (const auto &rec : set.at(key).as_array()) {
    if (rec.as_object().at("id").as_string() == id) return &rec.as_object();
  }
  return nullptr;
}

pve_checks::guest named(const std::string &name, long long vmid) {
  pve_checks::guest g;
  g.name = name;
  g.vmid = vmid;
  g.type = "qemu";
  return g;
}

}  // namespace

TEST(PveFacts, RecordIdIsTheCheckVmKeywordAndTheVmidSettlesADuplicate) {
  const std::vector<pve_checks::guest> guests = {named("web01", 100), named("db01", 101), named("db01", 102),
                                                 named("", 103),      named("104", 105),  named("", 104)};
  EXPECT_EQ(pve_facts::record_ids(guests), (std::vector<std::string>{"web01", "db01 (101)", "db01 (102)", "103", "104 (105)", "104 (104)"}));
  // A unique name is exactly what check_proxmox_vms calls `vm`.
  EXPECT_EQ(pve_facts::record_ids(guests)[0], guests[0].label());
  EXPECT_EQ(pve_facts::record_ids(guests)[3], guests[3].label());
}

TEST(PveFacts, ANameThatLooksLikeASuffixedIdStillGetsAUniqueId) {
  // Two db01 become "db01 (101)" and "db01 (102)"; a guest literally named
  // "db01 (101)" must not take the first one's id. And one named after that
  // fallback must give way in turn.
  const std::vector<pve_checks::guest> guests = {named("db01", 101), named("db01", 102), named("db01 (101)", 107), named("db01 (101) (107)", 108)};
  const std::vector<std::string> ids = pve_facts::record_ids(guests);
  EXPECT_EQ(ids, (std::vector<std::string>{"db01 (101)", "db01 (102)", "db01 (101) (107)", "db01 (101) (107) (108)"}));
}

TEST(PveFacts, TagsAreAListSortedWithoutBlanks) {
  EXPECT_EQ(pve_facts::split_tags("web;prod; prod;;"), (std::vector<std::string>{"prod", "web"}));
  EXPECT_TRUE(pve_facts::split_tags("").empty());
}

TEST(PveFacts, EveryPartFromEveryNode) {
  fake_cluster api;
  const facts_round r = run(api, everything(), configured("*"));
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_EQ(api.requests, (std::vector<std::string>{"/version", "/cluster/status", "/cluster/resources?type=vm"}));
  EXPECT_EQ(r.set.at("version").as_string(), "9.0.3");
  EXPECT_EQ(r.set.at("release").as_string(), "9.0");
  EXPECT_EQ(r.set.at("cluster").as_string(), "prod");
  EXPECT_TRUE(r.set.at("clustered").as_bool());
  EXPECT_EQ(boost::json::serialize(r.set.at("nodes")), R"(["pve1","pve2","pve3"])");
  // Templates are inventory too; by VMID.
  EXPECT_EQ(ids_of(r.set, "vms"), (std::vector<std::string>{"web01", "db01", "files", "legacy", "debian-13-tmpl"}));
  EXPECT_EQ(ids_of(r.set, "containers"), (std::vector<std::string>{"dns", "mail"}));
  EXPECT_EQ(gathered_of(r.out, "proxmox"), "2026-01-01T00:00:00Z");
  EXPECT_EQ(error_of(r.out, "proxmox"), "");
}

TEST(PveFacts, ARecordCarriesTheInventoryAndNotTheState) {
  fake_cluster api;
  const facts_round r = run(api, everything(), configured("*"));
  ASSERT_TRUE(r.ok) << r.error;
  const boost::json::object *web = record(r.set, "vms", "web01");
  ASSERT_NE(web, nullptr);
  EXPECT_EQ(boost::json::serialize(*web),
            R"({"id":"web01","vmid":100,"name":"web01","node":"pve1","vcpus":4,"memory_bytes":8589934592,"disk_bytes":34359738368,"template":false,)"
            R"("pool":"production","ha_managed":true,"tags":["prod","web"]})");
  const boost::json::object *tmpl = record(r.set, "vms", "debian-13-tmpl");
  ASSERT_NE(tmpl, nullptr);
  EXPECT_TRUE(tmpl->at("template").as_bool());
  EXPECT_FALSE(tmpl->at("ha_managed").as_bool());
  // A guest on an offline node carries no sizes: omitted, not zero.
  const boost::json::object *legacy = record(r.set, "vms", "legacy");
  ASSERT_NE(legacy, nullptr);
  EXPECT_EQ(boost::json::serialize(*legacy), R"({"id":"legacy","vmid":300,"name":"legacy","node":"pve3","template":false,"ha_managed":false})");
  for (const char *moving : {"state", "status", "uptime", "cpu", "lock", "ha_state", "memory", "mem"}) {
    EXPECT_EQ(web->if_contains(moving), nullptr) << moving;
  }
}

TEST(PveFacts, TheNodeSettingScopesTheListsAsTheCheckDoes) {
  fake_cluster api;
  // On pve2 with an empty `node`: only pve2's guests, which are containers.
  const facts_round on_pve2 = run(api, everything(), configured("", "pve2.example.com"));
  ASSERT_TRUE(on_pve2.ok) << on_pve2.error;
  EXPECT_TRUE(ids_of(on_pve2.set, "vms").empty());
  EXPECT_EQ(on_pve2.set.at("vms").as_array().size(), 0u) << "an empty list is still written";
  EXPECT_EQ(ids_of(on_pve2.set, "containers"), (std::vector<std::string>{"dns", "mail"}));
  EXPECT_EQ(boost::json::serialize(on_pve2.set.at("nodes")), R"(["pve2"])");

  const facts_round two = run(api, everything(), configured("pve1, pve3"));
  ASSERT_TRUE(two.ok) << two.error;
  EXPECT_EQ(ids_of(two.set, "vms"), (std::vector<std::string>{"web01", "db01", "files", "legacy", "debian-13-tmpl"}));
  EXPECT_TRUE(ids_of(two.set, "containers").empty());

  const facts_round typo = run(api, everything(), configured("pve9"));
  EXPECT_FALSE(typo.ok);
  EXPECT_EQ(typo.error.find("Invalid `node` under [/settings/proxmox]: 'pve9' is not a node of this cluster"), 0u) << typo.error;
}

TEST(PveFacts, OnlyWhatIsSelectedIsRequestedAndWritten) {
  fake_cluster api;
  pve_facts::selection vms;
  vms.vms = true;
  const facts_round r = run(api, vms, configured("*"));
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_EQ(api.requests, std::vector<std::string>{"/cluster/resources?type=vm"}) << "* needs no node list, and no record was asked for";
  EXPECT_EQ(r.set.if_contains("version"), nullptr);
  EXPECT_EQ(r.set.if_contains("containers"), nullptr);
  EXPECT_EQ(ids_of(r.set, "vms").size(), 5u);

  fake_cluster scoped;
  const facts_round s = run(scoped, vms, configured("pve1"));
  ASSERT_TRUE(s.ok) << s.error;
  EXPECT_EQ(scoped.requests, (std::vector<std::string>{"/cluster/status", "/cluster/resources?type=vm"}));
}

TEST(PveFacts, AFailedRequestPublishesNothingAndNeverShowsTheSecret) {
  fake_cluster api;
  api.errors["/cluster/resources?type=vm"] = std::make_pair(403, "Permission check failed (" + std::string(SECRET) + ")");
  const facts_round r = run(api, everything(), configured("*"));
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error.find("Proxmox VE API at 'https://pve1.example.com:8006' denied GET /cluster/resources?type=vm"), 0u) << r.error;
  EXPECT_EQ(r.error.find(SECRET), std::string::npos) << r.error;
  EXPECT_EQ(api.requests.size(), 3u) << "the version and the status were read, and are not published on their own";
}

TEST(PveFacts, AStandaloneNodeHasNoClusterName) {
  fake_cluster api;
  api.routes["/cluster/status"] = pve_payloads::cluster_status_standalone();
  pve_facts::selection rec;
  rec.cluster = true;
  const facts_round r = run(api, rec, configured(""));
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_FALSE(r.set.at("clustered").as_bool());
  EXPECT_EQ(r.set.if_contains("cluster"), nullptr);
  EXPECT_EQ(boost::json::serialize(r.set.at("nodes")), R"(["pve"])");
}

TEST(PveFacts, AListIsCappedAndTheSetSaysHowManyThereWere) {
  fake_cluster api;
  std::string body = R"({"data":[)";
  const std::size_t total = pve_facts::max_records + 100;
  for (std::size_t i = 0; i < total; ++i) {
    if (i) body += ",";
    body += R"({"type":"lxc","node":"pve1","status":"running","vmid":)" + std::to_string(1000 + i) + R"(,"name":"ct)" + std::to_string(i) + R"("})";
  }
  body += "]}";
  api.routes["/cluster/resources?type=vm"] = body;
  pve_facts::selection cts;
  cts.containers = true;
  const facts_round r = run(api, cts, configured("*"));
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_EQ(r.set.at("containers").as_array().size(), pve_facts::max_records);
  EXPECT_EQ(error_of(r.out, "proxmox"),
            "The nodes in scope have 2600 containers; only the first 2500 are reported, to keep the facts document inside its size budget");
}

TEST(PveFacts, NothingSelectedRequestsAndPublishesNothing) {
  fake_cluster api;
  pve_checks::target t;
  std::string error;
  ASSERT_TRUE(pve_checks::resolve_target(configured("pve1"), t, error)) << error;
  pve_checks::api_client client(t, api.fetcher());
  pve_facts::snapshot snap;
  EXPECT_TRUE(pve_facts::gather(pve_facts::selection(), client, configured("pve1"), snap, error));
  EXPECT_TRUE(api.requests.empty());
  nscapi::facts::response out;
  pve_facts::publish(pve_facts::selection(), snap, 1767225600, out);
  EXPECT_NE(json_of(out, "proxmox").find("(no"), std::string::npos) << json_of(out, "proxmox");
}

TEST(PveFacts, AnUnexpectedAnswerFailsTheRoundWithTheChecksWording) {
  const std::string at = "Unexpected answer from the Proxmox VE API at 'https://pve1.example.com:8006': ";
  fake_cluster version;
  version.routes["/version"] = R"({"data":{"release":"9.0"}})";
  const facts_round v = run(version, everything(), configured("*"));
  EXPECT_FALSE(v.ok);
  EXPECT_EQ(v.error, at + "/version: no version reported");

  fake_cluster status;
  status.routes["/cluster/status"] = R"({"data":{}})";
  const facts_round s = run(status, everything(), configured("*"));
  EXPECT_FALSE(s.ok);
  EXPECT_EQ(s.error, at + "/cluster/status: expected a list");

  fake_cluster guests;
  guests.routes["/cluster/resources?type=vm"] = R"({"data":"nope"})";
  const facts_round g = run(guests, everything(), configured("*"));
  EXPECT_FALSE(g.ok);
  EXPECT_EQ(g.error, at + "/cluster/resources: expected a list");
}

TEST(PveFacts, ADeniedVersionOrStatusFailsTheRound) {
  fake_cluster version;
  version.errors["/version"] = std::make_pair(401, "invalid token value!");
  const facts_round v = run(version, everything(), configured("*"));
  EXPECT_FALSE(v.ok);
  EXPECT_EQ(v.error.find("Proxmox VE API at 'https://pve1.example.com:8006' rejected the API token"), 0u) << v.error;
  EXPECT_EQ(version.requests, std::vector<std::string>{"/version"});

  fake_cluster status;
  status.errors["/cluster/status"] = std::make_pair(403, "Permission check failed");
  pve_facts::selection vms;
  vms.vms = true;
  const facts_round s = run(status, vms, configured(""));
  EXPECT_FALSE(s.ok);
  EXPECT_EQ(s.error.find("Proxmox VE API at 'https://pve1.example.com:8006' denied GET /cluster/status"), 0u) << s.error;
}

TEST(PveFacts, BothListsCutShortShareOneError) {
  fake_cluster api;
  std::string body = R"({"data":[)";
  const std::size_t each = pve_facts::max_records + 1;
  for (std::size_t i = 0; i < 2 * each; ++i) {
    if (i) body += ",";
    const char *type = i < each ? "qemu" : "lxc";
    body += std::string(R"({"type":")") + type + R"(","node":"pve1","status":"running","vmid":)" + std::to_string(1000 + i) + "}";
  }
  body += "]}";
  api.routes["/cluster/resources?type=vm"] = body;
  pve_facts::selection both;
  both.vms = both.containers = true;
  const facts_round r = run(api, both, configured("*"));
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_EQ(error_of(r.out, "proxmox"),
            "The nodes in scope have 2501 virtual machines; only the first 2500 are reported; The nodes in scope have 2501 containers; only the first 2500 "
            "are reported, to keep the facts document inside its size budget");
}

TEST(PveFacts, OnlyTheContainersCutShortStillSaysSo) {
  fake_cluster api;
  std::string body = R"({"data":[{"type":"qemu","node":"pve1","vmid":1})";
  for (std::size_t i = 0; i < pve_facts::max_records + 1; ++i) body += R"(,{"type":"lxc","node":"pve1","vmid":)" + std::to_string(1000 + i) + "}";
  body += "]}";
  api.routes["/cluster/resources?type=vm"] = body;
  pve_facts::selection both;
  both.vms = both.containers = true;
  const facts_round r = run(api, both, configured("*"));
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_EQ(error_of(r.out, "proxmox").find("The nodes in scope have 2501 containers"), 0u) << error_of(r.out, "proxmox");
}

TEST(PveFacts, TagsWithOnlySeparatorsAreNoTags) {
  EXPECT_TRUE(pve_facts::split_tags(";;; ;").empty());
  EXPECT_EQ(pve_facts::split_tags("one"), std::vector<std::string>{"one"});
}

// --- smbios_uuid: the guest-to-VM join key --------------------------------------

namespace {

const char *const UUID_100 = "3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7d";
const char *const UUID_101 = "8a1e0c55-77b2-4f3d-a6c1-0e9d8c7b6a51";
const char *const UUID_102 = "c0ffee00-1234-4abc-8def-0123456789ab";

std::string config_path(const std::string &node, long long vmid) { return "/nodes/" + node + "/qemu/" + std::to_string(vmid) + "/config?current=1"; }

// The VM configs of the default listing, the way GET .../config answers:
// smbios1 among the other keys, upper-case UUIDs where the operator typed
// them so.
void add_configs(fake_cluster &api) {
  api.routes[config_path("pve1", 100)] = pve_payloads::vm_config(std::string("uuid=") + UUID_100);
  api.routes[config_path("pve1", 101)] = pve_payloads::vm_config(std::string("manufacturer=UHJveG1veA==,uuid=8A1E0C55-77B2-4F3D-A6C1-0E9D8C7B6A51,base64=1"));
  api.routes[config_path("pve1", 102)] = pve_payloads::vm_config(std::string("uuid=") + UUID_102);
}

// One round with the join key resolved through `cache`, as fetchFacts runs it.
facts_round run_with_uuids(fake_cluster &api, pve_facts::uuid_cache &cache, std::time_t now, bool manual = false,
                           const pve_checks::settings &s = configured("*")) {
  facts_round r;
  pve_checks::target t;
  EXPECT_TRUE(pve_checks::resolve_target(s, t, r.error)) << r.error;
  pve_checks::api_client client(t, api.fetcher(), std::make_shared<pve_checks::failover_memory>());
  pve_facts::selection what;
  what.vms = what.containers = true;
  pve_facts::snapshot snap;
  r.ok = pve_facts::gather(what, client, s, snap, r.error);
  if (r.ok) {
    pve_facts::resolve_smbios_uuids(client, snap, cache, now, manual);
    pve_facts::publish(what, snap, now, r.out);
    const boost::json::value v = boost::json::parse(json_of(r.out, "proxmox"));
    if (v.is_object()) r.set = v.as_object();
  }
  return r;
}

std::string uuid_of(const facts_round &r, const char *key, const std::string &id) {
  const boost::json::object *rec = record(r.set, key, id);
  if (rec == nullptr) return "(no record)";
  const boost::json::value *u = rec->if_contains("smbios_uuid");
  return u == nullptr ? "" : std::string(u->as_string().c_str());
}

std::vector<std::string> config_requests(const fake_cluster &api) {
  std::vector<std::string> out;
  for (const std::string &p : api.requests) {
    if (p.find("/config") != std::string::npos) out.push_back(p);
  }
  return out;
}

const std::time_t T0 = 1767225600;

}  // namespace

TEST(PveFacts, Smbios1UuidIsReadFromThePropertyString) {
  EXPECT_EQ(pve_facts::smbios1_uuid(std::string("uuid=") + UUID_100), UUID_100);
  // Upper case, other keys around it, spaces: one canonical spelling.
  EXPECT_EQ(pve_facts::smbios1_uuid("base64=1,manufacturer=UHJveG1veA==, uuid=3F2B8C10-5D4E-4B6A-9C1D-2E3F4A5B6C7D,serial=MTIz"), UUID_100);
  // No uuid, or not a usable one.
  EXPECT_EQ(pve_facts::smbios1_uuid("manufacturer=UHJveG1veA==,base64=1"), "");
  EXPECT_EQ(pve_facts::smbios1_uuid(""), "");
  EXPECT_EQ(pve_facts::smbios1_uuid("uuid=not-a-uuid"), "");
  EXPECT_EQ(pve_facts::smbios1_uuid("uuid=00000000-0000-0000-0000-000000000000"), "");
  // A key that merely ends in uuid is not the uuid.
  EXPECT_EQ(pve_facts::smbios1_uuid(std::string("xuuid=") + UUID_100), "");
}

TEST(PveFacts, ConfigSmbiosUuidReadsTheConfigObject) {
  EXPECT_EQ(pve_facts::config_smbios_uuid(boost::json::parse(R"({"name":"web01","smbios1":"uuid=3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7d","vmgenid":"x"})")),
            UUID_100);
  EXPECT_EQ(pve_facts::config_smbios_uuid(boost::json::parse(R"({"name":"web01"})")), "") << "a VM created without one (by hand, or before PVE wrote it)";
  EXPECT_EQ(pve_facts::config_smbios_uuid(boost::json::parse(R"({"smbios1":42})")), "");
  EXPECT_EQ(pve_facts::config_smbios_uuid(boost::json::parse(R"([])")), "");
}

TEST(PveFacts, VmsCarryTheSmbiosUuidAndContainersDoNot) {
  fake_cluster api;
  add_configs(api);
  pve_facts::uuid_cache cache;
  const facts_round r = run_with_uuids(api, cache, T0);
  ASSERT_TRUE(r.ok) << r.error;
  // One config per running or stopped VM; not the template (it never runs),
  // not the guest on the offline node (the API would proxy to it), never a
  // container (no SMBIOS of its own).
  EXPECT_EQ(config_requests(api), (std::vector<std::string>{config_path("pve1", 100), config_path("pve1", 101), config_path("pve1", 102)}));
  EXPECT_EQ(uuid_of(r, "vms", "web01"), UUID_100);
  EXPECT_EQ(uuid_of(r, "vms", "db01"), UUID_101);
  EXPECT_EQ(uuid_of(r, "vms", "files"), UUID_102);
  EXPECT_EQ(uuid_of(r, "vms", "debian-13-tmpl"), "");
  EXPECT_EQ(uuid_of(r, "vms", "legacy"), "");
  EXPECT_EQ(uuid_of(r, "containers", "dns"), "");
  EXPECT_EQ(uuid_of(r, "containers", "mail"), "");
  EXPECT_EQ(error_of(r.out, "proxmox"), "");
}

TEST(PveFacts, TheUuidIsCachedForADayAndReReadAfterOrOnAManualRefresh) {
  fake_cluster api;
  add_configs(api);
  pve_facts::uuid_cache cache;
  ASSERT_TRUE(run_with_uuids(api, cache, T0).ok);

  // The next scheduled round asks for no config, and still publishes them.
  api.requests.clear();
  const facts_round hour = run_with_uuids(api, cache, T0 + 3600);
  EXPECT_TRUE(config_requests(api).empty());
  EXPECT_EQ(uuid_of(hour, "vms", "web01"), UUID_100);

  // A manual refresh is a real one.
  api.requests.clear();
  run_with_uuids(api, cache, T0 + 7200, true);
  EXPECT_EQ(config_requests(api).size(), 3u);

  // A day later every config is read again.
  api.requests.clear();
  run_with_uuids(api, cache, T0 + 7200 + pve_facts::uuid_ttl);
  EXPECT_EQ(config_requests(api).size(), 3u);
}

TEST(PveFacts, AVmidThatNowNamesAnotherGuestIsReadAgain) {
  fake_cluster api;
  add_configs(api);
  pve_facts::uuid_cache cache;
  ASSERT_TRUE(run_with_uuids(api, cache, T0).ok);
  // VM 100 destroyed and its VMID reused for a new VM: a new name, a new UUID.
  std::string listing = pve_payloads::cluster_resources_vm();
  listing.replace(listing.find("\"web01\""), 7, "\"web02\"");
  api.routes["/cluster/resources?type=vm"] = listing;
  const std::string fresh = "11111111-2222-4333-8444-555555555555";
  api.routes[config_path("pve1", 100)] = pve_payloads::vm_config("uuid=" + fresh);
  api.requests.clear();
  const facts_round r = run_with_uuids(api, cache, T0 + 60);
  EXPECT_EQ(config_requests(api), std::vector<std::string>{config_path("pve1", 100)});
  EXPECT_EQ(uuid_of(r, "vms", "web02"), fresh);
}

TEST(PveFacts, ARefusedConfigLeavesTheKeyOutAndStopsTheRoundsRequests) {
  fake_cluster api;
  add_configs(api);
  api.errors[config_path("pve1", 100)] = std::make_pair(403, "Permission check failed (/vms/100, VM.Audit) " + std::string(SECRET));
  pve_facts::uuid_cache cache;
  const facts_round r = run_with_uuids(api, cache, T0);
  // The set is published: the key is extra, never a reason to lose the list.
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_EQ(ids_of(r.set, "vms").size(), 5u);
  EXPECT_EQ(config_requests(api), std::vector<std::string>{config_path("pve1", 100)}) << "a refused token is refused for every VM";
  EXPECT_EQ(uuid_of(r, "vms", "web01"), "");
  const std::string error = error_of(r.out, "proxmox");
  EXPECT_EQ(error.find("The configuration of 1 virtual machine(s) could not be read"), 0u) << error;
  EXPECT_NE(error.find("denied GET /nodes/pve1/qemu/100/config?current=1"), std::string::npos) << error;
  EXPECT_EQ(error.find(SECRET), std::string::npos) << error;

  // Not asked again within the hour; the others are.
  api.requests.clear();
  run_with_uuids(api, cache, T0 + 60);
  EXPECT_EQ(config_requests(api), (std::vector<std::string>{config_path("pve1", 101), config_path("pve1", 102)}));
}

TEST(PveFacts, OneBrokenConfigDoesNotHideTheOthers) {
  fake_cluster api;
  add_configs(api);
  api.errors[config_path("pve1", 101)] = std::make_pair(500, "unable to parse value of 'smbios1'");
  pve_facts::uuid_cache cache;
  const facts_round r = run_with_uuids(api, cache, T0);
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_EQ(config_requests(api).size(), 3u);
  EXPECT_EQ(uuid_of(r, "vms", "web01"), UUID_100);
  EXPECT_EQ(uuid_of(r, "vms", "db01"), "");
  EXPECT_EQ(uuid_of(r, "vms", "files"), UUID_102);
}

TEST(PveFacts, AKnownUuidSurvivesAFailedReRead) {
  fake_cluster api;
  add_configs(api);
  pve_facts::uuid_cache cache;
  ASSERT_TRUE(run_with_uuids(api, cache, T0).ok);
  api.errors[config_path("pve1", 100)] = std::make_pair(500, "timeout");
  const facts_round r = run_with_uuids(api, cache, T0 + pve_facts::uuid_ttl + 1);
  EXPECT_EQ(uuid_of(r, "vms", "web01"), UUID_100) << "the VM is the same VM; one failed read does not make its UUID unknown";
  // Two lifetimes without a successful read and it is no longer vouched for.
  const facts_round later = run_with_uuids(api, cache, T0 + 2 * pve_facts::uuid_ttl);
  EXPECT_EQ(uuid_of(later, "vms", "web01"), "");
}

namespace {

// A listing of `total` running VMs on pve1, VMIDs from 1000, named vm0..,
// each with a config carrying a UUID that ends in its VMID.
void add_many_vms(fake_cluster &api, const long long total) {
  std::string body = R"({"data":[)";
  for (long long i = 0; i < total; ++i) {
    if (i) body += ",";
    const long long vmid = 1000 + i;
    body += R"({"type":"qemu","node":"pve1","status":"running","vmid":)" + std::to_string(vmid) + R"(,"name":"vm)" + std::to_string(i) + R"("})";
    char uuid[37];
    std::snprintf(uuid, sizeof(uuid), "00000000-0000-4000-8000-%012lld", vmid);
    api.routes[config_path("pve1", vmid)] = pve_payloads::vm_config(std::string("uuid=") + uuid);
  }
  body += "]}";
  api.routes["/cluster/resources?type=vm"] = body;
}

}  // namespace

TEST(PveFacts, BrokenConfigsDoNotKeepTheOthersFromBeingReRead) {
  fake_cluster api;
  add_many_vms(api, 6);
  // The first three never answer. Three failures in a row end a round, and
  // with the default facts interval they are due again on every round.
  for (long long vmid = 1000; vmid < 1003; ++vmid) api.errors[config_path("pve1", vmid)] = std::make_pair(500, "unable to parse value of 'smbios1'");
  pve_facts::uuid_cache cache;
  run_with_uuids(api, cache, T0);
  const facts_round filled = run_with_uuids(api, cache, T0 + 3600);
  EXPECT_EQ(uuid_of(filled, "vms", "vm5"), "00000000-0000-4000-8000-000000001005");

  // A day on, the healthy ones are due again and are read ahead of the broken
  // ones, which would otherwise end the round before it got to them.
  api.requests.clear();
  const std::time_t next_day = T0 + 3600 + pve_facts::uuid_ttl;
  const facts_round r = run_with_uuids(api, cache, next_day);
  const std::vector<std::string> asked = config_requests(api);
  ASSERT_EQ(asked.size(), 6u);
  EXPECT_EQ(std::vector<std::string>(asked.begin(), asked.begin() + 3),
            (std::vector<std::string>{config_path("pve1", 1003), config_path("pve1", 1004), config_path("pve1", 1005)}));
  // And however long it goes on, their keys stay.
  const facts_round much_later = run_with_uuids(api, cache, next_day + 3 * pve_facts::uuid_ttl);
  EXPECT_EQ(uuid_of(much_later, "vms", "vm3"), "00000000-0000-4000-8000-000000001003");
  EXPECT_EQ(uuid_of(much_later, "vms", "vm0"), "");
}

TEST(PveFacts, AFailureBetweenSuccessesDoesNotEndTheRound) {
  fake_cluster api;
  add_many_vms(api, 7);
  // Three broken configs, none next to another: that is three guests' problem,
  // not an API that has stopped answering.
  for (const long long vmid : {1000, 1002, 1004}) api.errors[config_path("pve1", vmid)] = std::make_pair(500, "unable to parse value of 'smbios1'");
  pve_facts::uuid_cache cache;
  const facts_round r = run_with_uuids(api, cache, T0);
  EXPECT_EQ(config_requests(api).size(), 7u);
  EXPECT_EQ(uuid_of(r, "vms", "vm6"), "00000000-0000-4000-8000-000000001006");
  EXPECT_EQ(error_of(r.out, "proxmox").find("The configuration of 3 virtual machine(s) could not be read"), 0u) << error_of(r.out, "proxmox");
}

TEST(PveFacts, AUuidWaitingForItsTurnIsStillPublished) {
  fake_cluster api;
  const long long total = static_cast<long long>(pve_facts::max_config_requests) + 8;
  add_many_vms(api, total);
  pve_facts::uuid_cache cache;
  run_with_uuids(api, cache, T0);
  run_with_uuids(api, cache, T0 + 3600);
  // A facts interval so long that every value is two lifetimes old when the
  // next round comes, and more guests than one round reads: the ones left for
  // the following round were not re-read, but nothing says they changed.
  api.requests.clear();
  const facts_round r = run_with_uuids(api, cache, T0 + 3 * pve_facts::uuid_ttl);
  EXPECT_EQ(config_requests(api).size(), pve_facts::max_config_requests);
  for (long long i = 0; i < total; ++i) {
    char uuid[37];
    std::snprintf(uuid, sizeof(uuid), "00000000-0000-4000-8000-%012lld", 1000 + i);
    EXPECT_EQ(uuid_of(r, "vms", "vm" + std::to_string(i)), uuid);
  }
}

TEST(PveFacts, ConfigReadsAreBoundedPerRound) {
  fake_cluster api;
  std::string body = R"({"data":[)";
  const long long total = static_cast<long long>(pve_facts::max_config_requests) + 8;
  for (long long i = 0; i < total; ++i) {
    if (i) body += ",";
    const long long vmid = 1000 + i;
    body += R"({"type":"qemu","node":"pve1","status":"running","vmid":)" + std::to_string(vmid) + R"(,"name":"vm)" + std::to_string(i) + R"("})";
    char uuid[37];
    std::snprintf(uuid, sizeof(uuid), "00000000-0000-4000-8000-%012lld", vmid);
    api.routes[config_path("pve1", vmid)] = pve_payloads::vm_config(std::string("uuid=") + uuid);
  }
  body += "]}";
  api.routes["/cluster/resources?type=vm"] = body;
  pve_facts::uuid_cache cache;
  const facts_round first = run_with_uuids(api, cache, T0);
  EXPECT_EQ(config_requests(api).size(), pve_facts::max_config_requests);
  // The rest on the next round, and nothing more.
  api.requests.clear();
  const facts_round second = run_with_uuids(api, cache, T0 + 3600);
  EXPECT_EQ(config_requests(api).size(), 8u);
  EXPECT_EQ(uuid_of(second, "vms", "vm0"), "00000000-0000-4000-8000-000000001000");
  EXPECT_EQ(uuid_of(second, "vms", "vm39"), "00000000-0000-4000-8000-000000001039");
}

TEST(PveFacts, VmsSharingAUuidCarryNoneOfIt) {
  fake_cluster api;
  add_configs(api);
  // 102 restored from a backup of 100 without "unique".
  api.routes[config_path("pve1", 102)] = pve_payloads::vm_config(std::string("uuid=") + UUID_100);
  pve_facts::uuid_cache cache;
  const facts_round r = run_with_uuids(api, cache, T0);
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_EQ(uuid_of(r, "vms", "web01"), "");
  EXPECT_EQ(uuid_of(r, "vms", "files"), "");
  EXPECT_EQ(uuid_of(r, "vms", "db01"), UUID_101);
  EXPECT_EQ(error_of(r.out, "proxmox").find("VMIDs 100, 102 share an SMBIOS UUID"), 0u) << error_of(r.out, "proxmox");
}

TEST(PveFacts, ANodeNameThatIsNotAHostNameIsNotPutInAPath) {
  fake_cluster api;
  api.routes["/cluster/resources?type=vm"] = R"({"data":[{"type":"qemu","node":"../access","status":"running","vmid":100,"name":"x"}]})";
  pve_facts::uuid_cache cache;
  const facts_round r = run_with_uuids(api, cache, T0);
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_TRUE(config_requests(api).empty());
}
