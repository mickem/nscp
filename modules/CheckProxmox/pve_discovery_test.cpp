// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The CheckProxmox discovery probes against canned API answers.

#include "pve_discovery.hpp"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/protobuf/facts.hpp>
#include <string>
#include <vector>

#include "pve_payloads.hpp"

namespace {

struct probe_api {
  std::map<std::string, std::string> routes;
  std::vector<std::string> requests;

  probe_api() {
    routes["/cluster/status"] = pve_payloads::cluster_status_healthy();
    routes["/cluster/resources?type=vm"] = pve_payloads::cluster_resources_vm();
    routes["/cluster/resources?type=storage"] = pve_payloads::cluster_resources_storage();
  }

  pve_checks::fetcher fetcher() {
    return [this](const pve_checks::endpoint &, const std::string &path) -> std::string {
      requests.push_back(path);
      const auto it = routes.find(path);
      if (it == routes.end()) throw pve_checks::pve_http_error(403, "Permission check failed");
      return it->second;
    };
  }
};

pve_checks::settings configured(const std::string &node) {
  pve_checks::settings s;
  s.url = "https://pve1.example.com:8006";
  s.token_id = "nscp@pve!monitoring";
  s.token_secret = "5f0c3a8e-9d1b-4c7e-a2f6-1b8d0e4c9a77";
  s.node = node;
  s.local_hostname = "monitor01";
  return s;
}

typedef bool (*probe_fn)(pve_checks::api_client &, const pve_checks::settings &, nscapi::discovery::response &, std::string &);

// The probe's records as JSON, or the error.
std::string run(probe_api &api, probe_fn probe, const std::string &node) {
  const pve_checks::settings s = configured(node);
  pve_checks::target t;
  std::string error;
  if (!pve_checks::resolve_target(s, t, error)) return "(target) " + error;
  pve_checks::api_client client(t, api.fetcher(), std::make_shared<pve_checks::failover_memory>());
  nscapi::discovery::response out;
  if (!probe(client, s, out, error)) return "(failed) " + error;
  const PB::Discovery::DiscoveryResponseMessage m = out.to_message("probe");
  PB::Facts::Value records;
  *records.mutable_list_value() = m.payload(0).records();
  return nscapi::facts::tree::to_json(records);
}

}  // namespace

TEST(PveDiscovery, GuestsAreListedByTheCheckNameWithTheirTypeAndState) {
  probe_api api;
  EXPECT_EQ(run(api, &pve_discovery::describe_guests, "pve2"), R"([{"id":"dns","vmid":200,"type":"lxc","node":"pve2","status":"running","template":false},)"
                                                               R"({"id":"mail","vmid":201,"type":"lxc","node":"pve2","status":"stopped","template":false}])");
  EXPECT_EQ(api.requests, (std::vector<std::string>{"/cluster/status", "/cluster/resources?type=vm"}));
}

TEST(PveDiscovery, EveryGuestWithStarIncludingTemplates) {
  probe_api api;
  const std::string json = run(api, &pve_discovery::describe_guests, "*");
  EXPECT_NE(json.find(R"({"id":"debian-13-tmpl","vmid":9000,"type":"qemu","node":"pve1","status":"stopped","template":true})"), std::string::npos) << json;
  EXPECT_NE(json.find(R"("id":"legacy")"), std::string::npos) << json;
  EXPECT_EQ(api.requests, std::vector<std::string>{"/cluster/resources?type=vm"});
}

TEST(PveDiscovery, StorageIsListedAsTheCheckReportsIt) {
  probe_api api;
  EXPECT_EQ(run(api, &pve_discovery::describe_storages, "pve1"),
            R"([{"id":"ceph-vm","storage":"ceph-vm","type":"rbd","content":"images,rootdir","shared":true,"node":"pve1","status":"available"},)"
            R"({"id":"pve1/local","storage":"local","type":"dir","content":"iso,vztmpl,backup","shared":false,"node":"pve1","status":"available"},)"
            R"({"id":"pve1/local-lvm","storage":"local-lvm","type":"lvmthin","content":"images,rootdir","shared":false,"node":"pve1","status":"available"},)"
            R"({"id":"nfs-backup","storage":"nfs-backup","type":"nfs","content":"backup","shared":true,"node":"pve1","status":"available"}])");
}

TEST(PveDiscovery, AFailureIsTheChecksOwnWording) {
  probe_api api;
  api.routes.erase("/cluster/resources?type=storage");
  EXPECT_EQ(run(api, &pve_discovery::describe_storages, "*")
                .find("(failed) Proxmox VE API at 'https://pve1.example.com:8006' denied GET "
                      "/cluster/resources?type=storage (HTTP 403 Permission check failed)"),
            0u);
  probe_api typo;
  EXPECT_EQ(run(typo, &pve_discovery::describe_guests, "pve9").find("(failed) Invalid `node` under [/settings/proxmox]: 'pve9'"), 0u);
}

TEST(PveDiscovery, AnUnexpectedAnswerIsTheChecksWording) {
  const std::string at = "(failed) Unexpected answer from the Proxmox VE API at 'https://pve1.example.com:8006': /cluster/resources: expected a list";
  probe_api guests;
  guests.routes["/cluster/resources?type=vm"] = R"({"data":{}})";
  EXPECT_EQ(run(guests, &pve_discovery::describe_guests, "*"), at);
  probe_api storage;
  storage.routes["/cluster/resources?type=storage"] = R"({"data":{}})";
  EXPECT_EQ(run(storage, &pve_discovery::describe_storages, "*"), at);
}

TEST(PveDiscovery, ADeniedListOrScopeFailsTheProbe) {
  probe_api guests;
  guests.routes.erase("/cluster/resources?type=vm");
  EXPECT_EQ(run(guests, &pve_discovery::describe_guests, "*").find("(failed) Proxmox VE API at 'https://pve1.example.com:8006' denied GET /cluster/resources?type=vm"),
            0u);
  probe_api scope;
  EXPECT_EQ(run(scope, &pve_discovery::describe_storages, "pve9").find("(failed) Invalid `node` under [/settings/proxmox]: 'pve9'"), 0u);
}
