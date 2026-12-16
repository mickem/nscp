// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The CheckProxmox checks, the settings resolver and the failover client,
// driven through an injected fetcher that serves canned API answers per
// endpoint: no HTTP, no agent.

#include "check_proxmox.hpp"

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "check_proxmox_nodes.hpp"
#include "check_proxmox_storage.hpp"
#include "check_proxmox_vms.hpp"
#include "pve_client.hpp"
#include "pve_payloads.hpp"
#include "pve_settings.hpp"

// Test binaries have no generated module glue, so the plugin singleton
// (normally provided by NSC_WRAP_DLL()) must be defined here.
static nscapi::helper_singleton test_plugin_singleton;
nscapi::helper_singleton *nscapi::plugin_singleton = &test_plugin_singleton;

namespace {

const char *const TOKEN_ID = "nscp@pve!monitoring";
const char *const SECRET = "5f0c3a8e-9d1b-4c7e-a2f6-1b8d0e4c9a77";

typedef PB::Commands::QueryResponseMessage::Response response_t;

std::string join_lines(const response_t &r) {
  std::string out;
  for (int i = 0; i < r.lines_size(); ++i) {
    if (!out.empty()) out += "\n";
    out += r.lines(i).message();
  }
  return out;
}

std::string perf_of(const response_t &r) {
  std::string out;
  for (int i = 0; i < r.lines_size(); ++i) {
    for (int j = 0; j < r.lines(i).perf_size(); ++j) {
      const auto &p = r.lines(i).perf(j);
      if (!out.empty()) out += " ";
      out += p.alias() + "=" + std::to_string(static_cast<long long>(p.float_value().value())) + p.float_value().unit();
    }
  }
  return out;
}

// A cluster of API endpoints serving canned answers. Routes are shared by
// every endpoint (every node of a cluster answers for the whole cluster);
// an endpoint can be taken down (transport failure) or made to answer one
// path with an error status.
struct fake_api {
  std::map<std::string, std::string> routes;                            // api path -> body
  std::map<std::string, std::pair<long, std::string>> errors;           // api path -> (status, reason)
  std::map<std::string, std::pair<long, std::string>> endpoint_errors;  // host -> (status, reason) for every path
  std::set<std::string> down;                                           // hosts that cannot be reached
  std::set<std::string> cut_short;                                      // hosts whose answer stops part way
  std::set<std::string> too_large;                                      // hosts whose answer is over the cap
  std::vector<std::string> requests;                                    // "host path"
  std::map<std::string, std::string> host_routes;                       // "host path" -> body, ahead of routes
  std::function<void(const std::string &)> on_request;                  // handed "host path" before it is answered
  pve_checks::target last_target;
  int factories = 0;

  void serve(const std::string &path, const std::string &body) { routes[path] = body; }

  pve_checks::fetcher_factory factory() {
    return [this](const pve_checks::target &t) -> pve_checks::fetcher {
      last_target = t;
      ++factories;
      return [this](const pve_checks::endpoint &where, const std::string &path) -> std::string {
        requests.push_back(where.host + " " + path);
        if (on_request) on_request(requests.back());
        if (down.count(where.host)) throw std::runtime_error("Failed to connect to " + where.host + ":" + where.port + ": Connection refused");
        if (too_large.count(where.host)) throw pve_checks::pve_response_too_large("Response from " + where.host + ":8006 exceeds the maximum size of 16777216 bytes");
        if (cut_short.count(where.host)) throw pve_checks::pve_incomplete_answer("HTTP response read timed out after 10s, 20 of 1000 body bytes received");
        const auto ee = endpoint_errors.find(where.host);
        if (ee != endpoint_errors.end()) throw pve_checks::pve_http_error(ee->second.first, ee->second.second);
        const auto err = errors.find(path);
        if (err != errors.end()) throw pve_checks::pve_http_error(err->second.first, err->second.second);
        const auto hr = host_routes.find(requests.back());
        if (hr != host_routes.end()) return hr->second;
        const auto it = routes.find(path);
        if (it != routes.end()) return it->second;
        throw pve_checks::pve_http_error(501, "Method 'GET " + path + "' not implemented");
      };
    };
  }

  // The usual healthy cluster, as seen from any node.
  static fake_api cluster() {
    fake_api api;
    api.serve("/version", pve_payloads::version());
    api.serve("/cluster/status", pve_payloads::cluster_status_healthy());
    api.serve("/cluster/resources?type=vm", pve_payloads::cluster_resources_vm());
    api.serve("/cluster/resources?type=node", pve_payloads::cluster_resources_node());
    api.serve("/cluster/resources?type=storage", pve_payloads::cluster_resources_storage());
    return api;
  }
};

pve_checks::settings configured() {
  pve_checks::settings s;
  s.url = "https://pve1.example.com:8006";
  s.token_id = TOKEN_ID;
  s.token_secret = SECRET;
  s.local_hostname = "monitor01";
  return s;
}

PB::Common::ResultCode run_cluster(fake_api &api, const std::vector<std::string> &args, response_t &response, const pve_checks::settings &s = configured(),
                                   const std::shared_ptr<pve_checks::failover_memory> &memory = std::shared_ptr<pve_checks::failover_memory>()) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_proxmox");
  for (const std::string &a : args) request.add_arguments(a);
  pve_checks::check_proxmox(s, request, &response, api.factory(), memory);
  return response.result();
}

PB::Common::ResultCode run_vms(fake_api &api, const std::vector<std::string> &args, response_t &response, const pve_checks::settings &s = configured()) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_proxmox_vms");
  for (const std::string &a : args) request.add_arguments(a);
  pve_checks::check_proxmox_vms(s, request, &response, api.factory());
  return response.result();
}

PB::Common::ResultCode run_nodes(fake_api &api, const std::vector<std::string> &args, response_t &response, const pve_checks::settings &s = configured()) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_proxmox_nodes");
  for (const std::string &a : args) request.add_arguments(a);
  pve_checks::check_proxmox_nodes(s, request, &response, api.factory());
  return response.result();
}

PB::Common::ResultCode run_storage(fake_api &api, const std::vector<std::string> &args, response_t &response, const pve_checks::settings &s = configured()) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_proxmox_storage");
  for (const std::string &a : args) request.add_arguments(a);
  pve_checks::check_proxmox_storage(s, request, &response, api.factory());
  return response.result();
}

// A scratch file that is removed with the test.
struct temp_file {
  boost::filesystem::path path;
  explicit temp_file(const std::string &content) {
    path = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-pve-%%%%-%%%%.tmp");
    std::ofstream out(path.string().c_str(), std::ios::binary);
    out << content;
  }
  ~temp_file() {
    boost::system::error_code ec;
    boost::filesystem::remove(path, ec);
  }
};

}  // namespace

// ============================================================================
// Settings
// ============================================================================

TEST(PveSettings, UrlForms) {
  pve_checks::endpoint e;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_url("pve1", e, error)) << error;
  EXPECT_EQ(e.host, "pve1");
  EXPECT_EQ(e.port, "8006") << "pveproxy's port is the default";
  EXPECT_EQ(e.address(), "https://pve1:8006");
  EXPECT_EQ(e.request_path("/version"), "/api2/json/version");

  ASSERT_TRUE(pve_checks::parse_url("https://pve1.example.com:8006/api2/json/", e, error)) << error;
  EXPECT_EQ(e.base_path, "") << "the documented base url is accepted as well";
  EXPECT_EQ(e.request_path("/version"), "/api2/json/version");

  ASSERT_TRUE(pve_checks::parse_url("https://[fd00::11]:8006", e, error)) << error;
  EXPECT_EQ(e.host, "fd00::11");
  EXPECT_EQ(e.address(), "https://[fd00::11]:8006");

  ASSERT_TRUE(pve_checks::parse_url("https://gw.example.com:443/pve", e, error)) << error;
  EXPECT_EQ(e.address(), "https://gw.example.com/pve");
  EXPECT_EQ(e.request_path("/cluster/status"), "/pve/api2/json/cluster/status");
}

TEST(PveSettings, PlainHttpAndUserInfoAreRefused) {
  pve_checks::endpoint e;
  std::string error;
  EXPECT_FALSE(pve_checks::parse_url("http://pve1:8006", e, error));
  EXPECT_NE(error.find("is not https"), std::string::npos) << error;
  EXPECT_FALSE(pve_checks::parse_url("https://root:pw@pve1:8006", e, error));
  EXPECT_NE(error.find("carries user information"), std::string::npos) << error;
  EXPECT_FALSE(pve_checks::parse_url("https://pve1:80o6", e, error));
  EXPECT_FALSE(pve_checks::parse_url("https://:8006", e, error));
}

TEST(PveSettings, TheSchemeIsCaseInsensitiveAndThePortInRange) {
  pve_checks::endpoint e;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_url("HTTPS://pve1:8006", e, error)) << error;
  EXPECT_EQ(e.address(), "https://pve1:8006");
  EXPECT_FALSE(pve_checks::parse_url("HTTP://pve1:8006", e, error));
  EXPECT_NE(error.find("is not https"), std::string::npos) << error;

  ASSERT_TRUE(pve_checks::parse_url("https://pve1:65535", e, error)) << error;
  for (const char *bad : {"https://pve1:65536", "https://pve1:0", "https://pve1:99999999999999999999", "https://[fd00::11]:70000"}) {
    EXPECT_FALSE(pve_checks::parse_url(bad, e, error)) << bad;
    EXPECT_NE(error.find("a port is 1-65535"), std::string::npos) << bad << ": " << error;
  }
}

TEST(PveSettings, SeveralUrlsAreKeptInOrderAndEveryOneMustParse) {
  pve_checks::settings s = configured();
  s.url = "https://pve1:8006, pve2 ,https://pve3.example.com:8006,";
  pve_checks::target t;
  std::string error;
  ASSERT_TRUE(pve_checks::resolve_target(s, t, error)) << error;
  ASSERT_EQ(t.endpoints.size(), 3u);
  EXPECT_EQ(t.addresses(), "https://pve1:8006, https://pve2:8006, https://pve3.example.com:8006");

  s.url = "https://pve1:8006,http://pve2:8006";
  EXPECT_FALSE(pve_checks::resolve_target(s, t, error));
  EXPECT_EQ(error.find("Invalid `url` under [/settings/proxmox]: 'http://pve2:8006' is not https"), 0u) << error;

  s.url = " , ";
  EXPECT_FALSE(pve_checks::resolve_target(s, t, error));
  EXPECT_EQ(error, "Invalid `url` under [/settings/proxmox]: no url given");
}

TEST(PveSettings, TheDefaultIsThisHostButATokenIsRequired) {
  pve_checks::settings s;
  pve_checks::target t;
  std::string error;
  EXPECT_FALSE(pve_checks::resolve_target(s, t, error));
  EXPECT_EQ(error,
            "No API token configured for Proxmox VE: set `token id` (user@realm!tokenid) and `token secret` (or `token file`) under "
            "[/settings/proxmox]");
  s.token_id = TOKEN_ID;
  s.token_secret = SECRET;
  ASSERT_TRUE(pve_checks::resolve_target(s, t, error)) << error;
  ASSERT_EQ(t.endpoints.size(), 1u);
  EXPECT_EQ(t.endpoints[0].address(), "https://localhost:8006");
  EXPECT_EQ(t.verify_mode, "peer") << "verification is on by default: the token crosses the network";
  EXPECT_EQ(t.timeout, 10);
  EXPECT_EQ(t.max_response_bytes, 16u * 1024u * 1024u);
  EXPECT_EQ(t.authorization(), std::string("PVEAPIToken=") + TOKEN_ID + "=" + SECRET);
}

TEST(PveSettings, TokenIdMustBeUserAtRealmBangName) {
  for (const std::string bad : {"nscp@pve", "nscp!monitoring", "@pve!x", "nscp@!x", "nscp@pve!", "nscp@pve!a=b", "nscp@pve!a b", "nscp@pve!a!b"}) {
    EXPECT_FALSE(pve_checks::valid_token_id(bad)) << bad;
  }
  EXPECT_TRUE(pve_checks::valid_token_id("nscp@pve!monitoring"));
  EXPECT_TRUE(pve_checks::valid_token_id("monitor@pam!nscp-01"));

  pve_checks::settings s = configured();
  s.token_id = "nscp@pve";
  pve_checks::target t;
  std::string error;
  EXPECT_FALSE(pve_checks::resolve_target(s, t, error));
  EXPECT_EQ(error, "Invalid `token id` under [/settings/proxmox]: 'nscp@pve' - expected user@realm!tokenid, e.g. nscp@pve!monitoring");
}

TEST(PveSettings, SecretRefusalsNeverEchoTheSecret) {
  pve_checks::settings s = configured();
  pve_checks::target t;
  std::string error;
  s.token_secret = "";
  EXPECT_FALSE(pve_checks::resolve_target(s, t, error));
  EXPECT_EQ(error, "No secret for the API token 'nscp@pve!monitoring': set `token secret` or `token file` under [/settings/proxmox]");

  s.token_secret = "abc=def-secretvalue";
  EXPECT_FALSE(pve_checks::resolve_target(s, t, error));
  EXPECT_EQ(error.find("Invalid API token secret (`token secret` under [/settings/proxmox])"), 0u) << error;
  EXPECT_EQ(error.find("secretvalue"), std::string::npos) << error;

  s.token_secret = "abc\r\nX-Injected: 1";
  EXPECT_FALSE(pve_checks::resolve_target(s, t, error)) << "a line break would end the Authorization header";
  EXPECT_EQ(error.find("Injected"), std::string::npos) << error;
}

TEST(PveSettings, TokenFileWinsAndIsTrimmed) {
  temp_file file(std::string(SECRET) + "\n");
  pve_checks::settings s = configured();
  s.token_secret = "ignored-because-the-file-wins";
  s.token_file = file.path.string();
  pve_checks::target t;
  std::string error;
  ASSERT_TRUE(pve_checks::resolve_target(s, t, error)) << error;
  EXPECT_EQ(t.token_secret, SECRET);
  EXPECT_EQ(t.credential, "`token file` ('" + file.path.string() + "') under [/settings/proxmox]");

  s.token_file = "/nonexistent-nscp-test/pve-token";
  EXPECT_FALSE(pve_checks::resolve_target(s, t, error));
  EXPECT_EQ(error, "Invalid `token file` under [/settings/proxmox]: Failed to read token file '/nonexistent-nscp-test/pve-token'");

  temp_file empty("\n");
  s.token_file = empty.path.string();
  EXPECT_FALSE(pve_checks::resolve_target(s, t, error));
  EXPECT_NE(error.find("is empty"), std::string::npos) << error;
}

TEST(PveSettings, TimeoutAndResponseCapAreValidated) {
  pve_checks::settings s = configured();
  pve_checks::target t;
  std::string error;
  s.timeout = 0;
  EXPECT_FALSE(pve_checks::resolve_target(s, t, error));
  EXPECT_EQ(error.find("Invalid `timeout` under [/settings/proxmox]: 0"), 0u) << error;
  s.timeout = 5;
  s.max_response_mb = -1;
  EXPECT_FALSE(pve_checks::resolve_target(s, t, error));
  EXPECT_EQ(error.find("Invalid `max response size` under [/settings/proxmox]: -1"), 0u) << error;
  s.max_response_mb = 0;
  ASSERT_TRUE(pve_checks::resolve_target(s, t, error)) << error;
  EXPECT_EQ(t.max_response_bytes, 0u) << "0 is the documented no-cap value";
  s.max_response_mb = 4096;
  ASSERT_TRUE(pve_checks::resolve_target(s, t, error)) << error;
  EXPECT_NE(t.max_response_bytes, 0u) << "a 32-bit size_t must clamp, not wrap to no-cap";
}

TEST(PveSettings, NoCheckArgumentSelectsTheServerOrTheToken) {
  fake_api api = fake_api::cluster();
  for (const std::string arg : {"url=https://evil.example.com:8006", "host=evil.example.com", "token=x", "token-id=a@b!c", "token-secret=x"}) {
    response_t response;
    EXPECT_EQ(run_cluster(api, {arg}, response), PB::Common::ResultCode::UNKNOWN) << arg;
    response_t vms;
    EXPECT_EQ(run_vms(api, {arg}, vms), PB::Common::ResultCode::UNKNOWN) << arg;
  }
  for (const std::string &r : api.requests) EXPECT_EQ(r.find("evil"), std::string::npos) << r;
}

// ============================================================================
// Failover
// ============================================================================

TEST(PveFailover, ADownNodeIsSkippedAndTheNextOneAnswers) {
  fake_api api = fake_api::cluster();
  api.down.insert("pve1");
  pve_checks::settings s = configured();
  s.url = "https://pve1:8006,https://pve2:8006,https://pve3:8006";
  auto memory = std::make_shared<pve_checks::failover_memory>();
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response, s, memory), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_EQ(join_lines(response), "OK: Proxmox VE 9.0.3 at https://pve2:8006: cluster prod quorate, 3/3 nodes online");
  EXPECT_EQ(api.requests, (std::vector<std::string>{"pve1 /version", "pve2 /version", "pve2 /cluster/status"}))
      << "the second request of the check starts at the node that answered";
  EXPECT_EQ(api.factories, 1) << "one client for the whole check";

  // The next check starts where the last one succeeded: a node that is down
  // costs one timeout, not one per check.
  api.requests.clear();
  response_t again;
  EXPECT_EQ(run_cluster(api, {}, again, s, memory), PB::Common::ResultCode::OK) << join_lines(again);
  EXPECT_EQ(api.requests, (std::vector<std::string>{"pve2 /version", "pve2 /cluster/status"}));
}

// The node that answered /version goes down before /cluster/status: the line
// must not pair its version with the url (and node) of the one that answered
// next, so /version is asked again there.
TEST(PveFailover, ANodeLostBetweenTheRequestsDoesNotMixTwoNodesInOneLine) {
  fake_api api = fake_api::cluster();
  api.host_routes["pve2 /version"] = R"({"data":{"version":"9.0.4","release":"9.0","repoid":"abc"}})";
  // pve1 answers /version, then is gone.
  const auto lose_pve1 = [&api](const std::string &request) {
    if (request == "pve1 /cluster/status") api.down.insert("pve1");
  };
  api.on_request = lose_pve1;
  pve_checks::settings s = configured();
  s.url = "https://pve1:8006,https://pve2:8006";
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response, s), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_EQ(join_lines(response), "OK: Proxmox VE 9.0.4 at https://pve2:8006: cluster prod quorate, 3/3 nodes online");
  EXPECT_EQ(api.requests, (std::vector<std::string>{"pve1 /version", "pve1 /cluster/status", "pve2 /cluster/status", "pve2 /version"}));

  // The second /version can be refused like any request ...
  api.requests.clear();
  api.down.clear();
  api.on_request = [&](const std::string &request) {
    lose_pve1(request);
    if (request == "pve2 /cluster/status") api.errors["/version"] = std::make_pair(403L, std::string("Permission check failed (/, Sys.Audit)"));
  };
  response_t denied;
  EXPECT_EQ(run_cluster(api, {}, denied, s), PB::Common::ResultCode::UNKNOWN) << join_lines(denied);
  EXPECT_NE(join_lines(denied).find("denied GET /version"), std::string::npos) << join_lines(denied);

  // ... or answer something that is not a version.
  api.requests.clear();
  api.down.clear();
  api.errors.clear();
  api.host_routes["pve2 /version"] = R"({"data":{"release":"9.0"}})";
  api.on_request = lose_pve1;
  response_t odd;
  EXPECT_EQ(run_cluster(api, {}, odd, s), PB::Common::ResultCode::UNKNOWN) << join_lines(odd);
  EXPECT_EQ(join_lines(odd), "Unexpected answer from the Proxmox VE API at 'https://pve2:8006': /version: no version reported");
}

TEST(PveFailover, EveryNodeDownIsUnknownNamingEachOne) {
  fake_api api = fake_api::cluster();
  api.down = {"pve1", "pve2"};
  pve_checks::settings s = configured();
  s.url = "https://pve1:8006,https://pve2:8006";
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response, s), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
  EXPECT_EQ(join_lines(response),
            "Failed to connect to any Proxmox VE API endpoint (2 tried): https://pve1:8006: Failed to connect to pve1:8006: Connection refused; "
            "https://pve2:8006: Failed to connect to pve2:8006: Connection refused");
}

TEST(PveFailover, AnUnavailableAnswerFailsOverButARejectionDoesNot) {
  fake_api api = fake_api::cluster();
  api.endpoint_errors["pve1"] = std::make_pair(503, "Service Unavailable");
  pve_checks::settings s = configured();
  s.url = "https://pve1:8006,https://pve2:8006";
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response, s), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_NE(join_lines(response).find("at https://pve2:8006"), std::string::npos) << join_lines(response);

  // A 401 is the cluster's answer about the token: every node would say the
  // same, so the next one is not asked.
  api.requests.clear();
  api.endpoint_errors["pve1"] = std::make_pair(401, "invalid token value!");
  response_t rejected;
  EXPECT_EQ(run_cluster(api, {}, rejected, s), PB::Common::ResultCode::UNKNOWN) << join_lines(rejected);
  EXPECT_EQ(api.requests, std::vector<std::string>{"pve1 /version"});
}

TEST(PveFailover, EveryNodeUnavailableIsNotAConnectionFailure) {
  fake_api api = fake_api::cluster();
  api.endpoint_errors["pve1"] = std::make_pair(503, "Service Unavailable");
  api.endpoint_errors["pve2"] = std::make_pair(502, "Bad Gateway");
  pve_checks::settings s = configured();
  s.url = "https://pve1:8006,https://pve2:8006";
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response, s), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
  EXPECT_EQ(join_lines(response),
            "Every Proxmox VE API endpoint (2 tried) is unavailable: https://pve1:8006: HTTP 503 Service Unavailable; https://pve2:8006: HTTP 502 Bad Gateway");

  s.url = "https://pve1:8006";
  response_t one;
  EXPECT_EQ(run_cluster(api, {}, one, s), PB::Common::ResultCode::UNKNOWN) << join_lines(one);
  EXPECT_EQ(join_lines(one), "The Proxmox VE API at 'https://pve1:8006' is unavailable: https://pve1:8006: HTTP 503 Service Unavailable");

  // One down, one unavailable: neither wording alone is true.
  api.endpoint_errors.erase("pve2");
  api.down.insert("pve2");
  s.url = "https://pve1:8006,https://pve2:8006";
  response_t mixed;
  EXPECT_EQ(run_cluster(api, {}, mixed, s), PB::Common::ResultCode::UNKNOWN) << join_lines(mixed);
  EXPECT_EQ(join_lines(mixed).find("No Proxmox VE API endpoint (2 tried) could serve the request: https://pve1:8006: HTTP 503"), 0u) << join_lines(mixed);
}

// A node that stops part way through its answer (a stall past `timeout`, a
// dropped connection) has not answered: the next url is asked, and the node
// is not remembered as the one to start at.
TEST(PveFailover, AnAnswerCutShortFailsOverAndIsNotRemembered) {
  fake_api api = fake_api::cluster();
  api.cut_short.insert("pve1");
  pve_checks::settings s = configured();
  s.url = "https://pve1:8006,https://pve2:8006";
  auto memory = std::make_shared<pve_checks::failover_memory>();
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response, s, memory), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_EQ(join_lines(response), "OK: Proxmox VE 9.0.3 at https://pve2:8006: cluster prod quorate, 3/3 nodes online");
  EXPECT_EQ(api.requests, (std::vector<std::string>{"pve1 /version", "pve2 /version", "pve2 /cluster/status"}));
  EXPECT_EQ(memory->preferred.load(), 1u);

  api.requests.clear();
  response_t again;
  EXPECT_EQ(run_cluster(api, {}, again, s, memory), PB::Common::ResultCode::OK) << join_lines(again);
  EXPECT_EQ(api.requests, (std::vector<std::string>{"pve2 /version", "pve2 /cluster/status"}));
}

// Every answer cut short says so - not "failed to connect", and never a
// parse error about a body that was never complete.
TEST(PveFailover, EveryAnswerCutShortSaysHowFarItGot) {
  fake_api api = fake_api::cluster();
  api.cut_short = {"pve1", "pve2"};
  pve_checks::settings s = configured();
  s.url = "https://pve1:8006,https://pve2:8006";
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response, s), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
  EXPECT_EQ(join_lines(response),
            "No Proxmox VE API endpoint (2 tried) answered in full: https://pve1:8006: HTTP response read timed out after 10s, 20 of 1000 body bytes "
            "received; https://pve2:8006: HTTP response read timed out after 10s, 20 of 1000 body bytes received");

  s.url = "https://pve1:8006";
  response_t one;
  EXPECT_EQ(run_cluster(api, {}, one, s), PB::Common::ResultCode::UNKNOWN) << join_lines(one);
  EXPECT_EQ(join_lines(one),
            "The Proxmox VE API at 'https://pve1:8006' did not answer in full: https://pve1:8006: HTTP response read timed out after 10s, 20 of 1000 "
            "body bytes received");

  // One down, one cut short: reached and not reached, so neither wording.
  api.cut_short.erase("pve2");
  api.down.insert("pve2");
  s.url = "https://pve1:8006,https://pve2:8006";
  response_t mixed;
  EXPECT_EQ(run_cluster(api, {}, mixed, s), PB::Common::ResultCode::UNKNOWN) << join_lines(mixed);
  EXPECT_EQ(join_lines(mixed).find("No Proxmox VE API endpoint (2 tried) could serve the request: https://pve1:8006: HTTP response read timed out"), 0u)
      << join_lines(mixed);
}

// A complete answer that is not JSON is the node's answer: it is reported
// against that node, and the next url is not asked - every node runs the
// same pveproxy.
TEST(PveFailover, ACompleteAnswerThatIsNotJsonDoesNotFailOver) {
  fake_api api = fake_api::cluster();
  api.host_routes["pve1 /version"] = "<html>not json</html>";
  pve_checks::settings s = configured();
  s.url = "https://pve1:8006,https://pve2:8006";
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response, s), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
  EXPECT_EQ(join_lines(response).find("Failed to parse the answer of the Proxmox VE API at 'https://pve1:8006' to GET /version"), 0u) << join_lines(response);
  EXPECT_EQ(api.requests, std::vector<std::string>{"pve1 /version"});
}

// An answer over `max response size` is the node's answer, and every node
// would send the same: no failover, and the message is the setting to raise,
// not a connection failure.
TEST(PveFailover, AnAnswerOverTheCapDoesNotFailOverAndNamesTheSetting) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.url = "https://pve1:8006,https://pve2:8006";
  auto memory = std::make_shared<pve_checks::failover_memory>();
  memory->preferred.store(1);  // and it is remembered as the node that answered
  api.too_large.insert("pve2");
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response, s, memory), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
  EXPECT_EQ(join_lines(response),
            "The answer of the Proxmox VE API at 'https://pve2:8006' to GET /version is larger than `max response size` under [/settings/proxmox] "
            "(16 MB): raise it, or set 0 to remove the cap");
  EXPECT_EQ(api.requests, std::vector<std::string>{"pve2 /version"});
  EXPECT_EQ(memory->preferred.load(), 1u);
}

TEST(PveFailover, AnUntrustedCertificateSaysWhichCaAndWhichName) {
  pve_checks::target t;
  t.endpoints.resize(1);
  t.endpoints[0].host = "pve1";
  t.ca = "/etc/nsclient/pve-root-ca.pem";
  const pve_checks::pve_unreachable e("https://pve1:8006: Failed to connect to pve1:8006: certificate verify failed (SSL routines)");
  const std::string msg = pve_checks::describe_unreachable(t, e);
  EXPECT_EQ(msg,
            "Failed to connect to the Proxmox VE API at 'https://pve1:8006': https://pve1:8006: Failed to connect to pve1:8006: certificate verify failed "
            "(SSL routines) - the certificate must be signed by a CA in `ca` under [/settings/proxmox] and carry the host name in `url`: point `ca` at "
            "the cluster CA (/etc/pve/pve-root-ca.pem on any node) for the certificate Proxmox VE generates, or the system CA bundle "
            "(/etc/ssl/certs/ca-certificates.crt on Debian) for a publicly trusted (ACME) one, and use a name the certificate was issued for in "
            "`url` (a custom certificate does not carry localhost)");
  // The path in `ca` is configuration, not something a check caller is told.
  EXPECT_EQ(msg.find(t.ca), std::string::npos);
}

TEST(PveFailover, AnEmptyCaIsNamedAsTrustingNothing) {
  pve_checks::target t;
  t.endpoints.resize(1);
  t.endpoints[0].host = "pve1";
  const pve_checks::pve_unreachable e("https://pve1:8006: Failed to connect to pve1:8006: certificate verify failed (SSL routines)");
  for (const char *ca : {"", "none"}) {
    t.ca = ca;
    EXPECT_EQ(pve_checks::describe_unreachable(t, e),
              "Failed to connect to the Proxmox VE API at 'https://pve1:8006': https://pve1:8006: Failed to connect to pve1:8006: certificate verify "
              "failed (SSL routines) - `ca` under [/settings/proxmox] is set empty, which trusts no certificate: point it at the cluster CA "
              "(/etc/pve/pve-root-ca.pem on any node) for the certificate Proxmox VE generates, or the system CA bundle "
              "(/etc/ssl/certs/ca-certificates.crt on Debian) for a publicly trusted (ACME) one, or remove the key to use the system CA bundle")
        << ca;
  }
}

TEST(PveFailover, AClientThatCannotBeBuiltIsUnknown) {
  PB::Commands::QueryRequestMessage::Request request;
  response_t response;
  pve_checks::check_proxmox(configured(), request, &response,
                            [](const pve_checks::target &) -> pve_checks::fetcher { throw std::runtime_error("Failed to load CA bundle"); });
  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(response), "Failed to set up the connection to the Proxmox VE API (https://pve1.example.com:8006): Failed to load CA bundle");
}

// ============================================================================
// The error contract
// ============================================================================

TEST(PveErrors, RejectedTokenNamesTheSettingButNotTheSecret) {
  fake_api api = fake_api::cluster();
  api.errors["/version"] = std::make_pair(401, "invalid token value!");
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
  const std::string msg = join_lines(response);
  EXPECT_EQ(msg,
            "Proxmox VE API at 'https://pve1.example.com:8006' rejected the API token 'nscp@pve!monitoring' (HTTP 401 invalid token value! for GET "
            "/version): the token id or secret is wrong, or the token was removed or has expired - check `token id` and `token secret` under "
            "[/settings/proxmox]");
  EXPECT_EQ(msg.find(SECRET), std::string::npos);
}

TEST(PveErrors, ForbiddenNamesTheRoleToGrant) {
  fake_api api = fake_api::cluster();
  api.errors["/cluster/status"] = std::make_pair(403, "Permission check failed (/, Sys.Audit)");
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
  const std::string msg = join_lines(response);
  EXPECT_EQ(msg,
            "Proxmox VE API at 'https://pve1.example.com:8006' denied GET /cluster/status (HTTP 403 Permission check failed (/, Sys.Audit)): grant the "
            "API token 'nscp@pve!monitoring' read access, e.g. the PVEAuditor role on / (`pveum acl modify / --users nscp@pve --roles PVEAuditor`; a "
            "token created with privilege separation needs the role itself: `--tokens 'nscp@pve!monitoring'`)");
  EXPECT_EQ(msg.find(SECRET), std::string::npos);
}

TEST(PveErrors, AnyOtherStatusIsReportedWithThePath) {
  fake_api api = fake_api::cluster();
  api.errors["/cluster/resources?type=vm"] = std::make_pair(500, "internal error");
  response_t response;
  pve_checks::settings s = configured();
  s.node = "*";
  EXPECT_EQ(run_vms(api, {}, response, s), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(response), "Proxmox VE API at 'https://pve1.example.com:8006' returned HTTP 500 internal error for GET /cluster/resources?type=vm");
}

TEST(PveErrors, ATransportErrorEchoingTheSecretIsRedacted) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  response_t response;
  PB::Commands::QueryRequestMessage::Request request;
  pve_checks::check_proxmox(s, request, &response, [](const pve_checks::target &t) -> pve_checks::fetcher {
    const std::string auth = t.authorization();
    return [auth](const pve_checks::endpoint &, const std::string &) -> std::string { throw std::runtime_error("proxy said: bad header " + auth); };
  });
  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN);
  const std::string msg = join_lines(response);
  EXPECT_EQ(msg.find(SECRET), std::string::npos) << msg;
  EXPECT_NE(msg.find("PVEAPIToken=nscp@pve!monitoring=<redacted>"), std::string::npos) << msg;
}

// The log-only detail of a transport failure is logged through this one
// function (CheckProxmox.cpp, at the client's construction and at every
// request); whatever the TLS stack or a proxy put in it, the secret goes.
TEST(PveErrors, TheTransportLogLineIsRedacted) {
  pve_checks::target t;
  t.token_id = TOKEN_ID;
  t.token_secret = SECRET;
  const std::string line = pve_checks::transport_log_line(t, "TLS handshake with pve1:8006 failed: proxy echoed " + t.authorization());
  EXPECT_EQ(line, "CheckProxmox: TLS handshake with pve1:8006 failed: proxy echoed PVEAPIToken=nscp@pve!monitoring=<redacted>");
  EXPECT_EQ(line.find(SECRET), std::string::npos);
}

TEST(PveErrors, AnAnswerWithoutTheDataEnvelopeIsUnknown) {
  fake_api api = fake_api::cluster();
  api.serve("/version", R"({"errors":{"x":"y"}})");
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(response), "Unexpected answer from the Proxmox VE API at 'https://pve1.example.com:8006' to GET /version: no \"data\" member");
  api.serve("/version", "<html>not json</html>");
  response_t html;
  EXPECT_EQ(run_cluster(api, {}, html), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(html).find("Failed to parse the answer of the Proxmox VE API at 'https://pve1.example.com:8006' to GET /version"), 0u)
      << join_lines(html);
}

TEST(PveErrors, NonPositiveTimeoutOptionIsRefused) {
  fake_api api = fake_api::cluster();
  response_t response;
  EXPECT_EQ(run_cluster(api, {"timeout=0"}, response), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(response), "Invalid timeout=0: give the deadline for each API request in seconds, a positive number");
  EXPECT_TRUE(api.requests.empty());
  response_t ok;
  EXPECT_EQ(run_cluster(api, {"timeout=3"}, ok), PB::Common::ResultCode::OK) << join_lines(ok);
  EXPECT_EQ(api.last_target.timeout, 3);
}

// ============================================================================
// check_proxmox
// ============================================================================

TEST(CheckProxmox, HealthyClusterIsOkWithNodePerfdata) {
  fake_api api = fake_api::cluster();
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_EQ(join_lines(response), "OK: Proxmox VE 9.0.3 at https://pve1.example.com:8006: cluster prod quorate, 3/3 nodes online");
  EXPECT_NE(perf_of(response).find("prod nodes online=3"), std::string::npos) << perf_of(response);
  EXPECT_NE(perf_of(response).find("prod nodes=3"), std::string::npos) << perf_of(response);
  EXPECT_EQ(api.requests, (std::vector<std::string>{"pve1.example.com /version", "pve1.example.com /cluster/status"}));
  EXPECT_EQ(api.last_target.authorization(), std::string("PVEAPIToken=nscp@pve!monitoring=") + SECRET);
}

TEST(CheckProxmox, AnOfflineNodeIsAWarning) {
  fake_api api = fake_api::cluster();
  api.serve("/cluster/status", pve_payloads::cluster_status_pve3_offline());
  response_t response;
  EXPECT_EQ(run_cluster(api, {"detail-syntax=%(cluster_state): %(nodes_offline) offline (%(offline_nodes)), answered by %(node)"}, response),
            PB::Common::ResultCode::WARNING)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "WARNING: cluster prod quorate: 1 offline (pve3), answered by pve1");
}

TEST(CheckProxmox, LostQuorumIsCritical) {
  fake_api api = fake_api::cluster();
  api.serve("/cluster/status", pve_payloads::cluster_status_no_quorum());
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response), PB::Common::ResultCode::CRITICAL) << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: Proxmox VE 9.0.3 at https://pve1.example.com:8006: cluster lab NOT quorate, 1/2 nodes online");
}

TEST(CheckProxmox, AStandaloneNodeIsOk) {
  fake_api api = fake_api::cluster();
  api.serve("/cluster/status", pve_payloads::cluster_status_standalone());
  response_t response;
  EXPECT_EQ(run_cluster(api, {"detail-syntax=%(cluster_state) %(cluster) clustered=%(clustered) quorate=%(quorate) %(release)"}, response),
            PB::Common::ResultCode::OK)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "OK: standalone node pve standalone clustered=0 quorate=1 9.0");
  EXPECT_NE(perf_of(response).find("standalone nodes online=1"), std::string::npos) << perf_of(response);
}

TEST(CheckProxmox, ThresholdsOnTheNodeCounts) {
  fake_api api = fake_api::cluster();
  response_t response;
  EXPECT_EQ(run_cluster(api, {"warning=nodes_online < 4", "critical=nodes_online < 2"}, response), PB::Common::ResultCode::WARNING) << join_lines(response);
  EXPECT_NE(perf_of(response).find("prod nodes online=3"), std::string::npos) << perf_of(response);
}

// ============================================================================
// check_proxmox_vms
// ============================================================================

TEST(CheckProxmoxVms, FromOutsideTheClusterEveryNodeIsCheckedWithConservativeDefaults) {
  fake_api api = fake_api::cluster();
  response_t response;
  // monitor01 is not a node: every node's guests. Flagged: mail (HA error,
  // critical) and legacy (its node is offline, warning). Not flagged: db01
  // (stopped, but nothing says it should run), files (a backup lock), the
  // template (filtered out).
  EXPECT_EQ(run_vms(api, {}, response), PB::Common::ResultCode::CRITICAL) << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: mail: stopped, legacy: unknown");
  EXPECT_EQ(api.requests, (std::vector<std::string>{"pve1.example.com /cluster/status", "pve1.example.com /cluster/resources?type=vm"}));
}

TEST(CheckProxmoxVms, OnANodeOnlyItsOwnGuestsAreChecked) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.local_hostname = "pve1.example.com";
  response_t response;
  EXPECT_EQ(run_vms(api, {}, response, s), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_EQ(join_lines(response), "OK: All 3 guest(s) are ok") << "web01, db01 and files; not the template";
}

TEST(CheckProxmoxVms, AnExplicitNodeListAndStar) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "pve2";
  response_t response;
  EXPECT_EQ(run_vms(api, {"detail-syntax=%(vm)"}, response, s), PB::Common::ResultCode::CRITICAL) << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: mail");

  s.node = "*";
  api.requests.clear();
  response_t all;
  EXPECT_EQ(run_vms(api, {"filter=vmid > 0", "top-syntax=%(count)"}, all, s), PB::Common::ResultCode::CRITICAL) << join_lines(all);
  EXPECT_EQ(join_lines(all), "7") << "a filter that does not exclude templates shows the template too";
  EXPECT_EQ(api.requests, std::vector<std::string>{"pve1.example.com /cluster/resources?type=vm"}) << "* needs no node list";

  s.node = "pve9";
  response_t bad;
  EXPECT_EQ(run_vms(api, {}, bad, s), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(bad).find("Invalid `node` under [/settings/proxmox]: 'pve9' is not a node of this cluster (nodes: pve1, pve2, pve3)"), 0u)
      << join_lines(bad);
}

TEST(CheckProxmoxVms, KeywordsAreExposed) {
  fake_api api = fake_api::cluster();
  response_t response;
  EXPECT_EQ(run_vms(api,
                    {"filter=vmid = 100", "warning=vmid > 0",
                     "detail-syntax=%(vm) %(vmid) %(id) %(type) %(node) %(state) lock=%(lock) ha=%(ha_state) tmpl=%(template) tags=%(tags) "
                     "pool=%(pool) cpu=%(cpu) vcpus=%(vcpus) mem=%(memory)/%(memory_max) %(memory_pct)% disk=%(disk)/%(disk_max) up=%(uptime) "
                     "req=%(required)"},
                    response),
            PB::Common::ResultCode::WARNING)
      << join_lines(response);
  EXPECT_EQ(join_lines(response),
            "WARNING: web01 100 qemu/100 qemu pve1 running lock= ha=started tmpl=0 tags=prod;web pool=production cpu=25.12 vcpus=4 "
            "mem=4294967296/8589934592 50% disk=0/34359738368 up=86400 req=0");
}

TEST(CheckProxmoxVms, LockAndContainerKeywords) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "*";
  response_t response;
  EXPECT_EQ(
      run_vms(api, {"warning=lock != ''", "critical=type = 'lxc' and state = 'running' and disk > 512M", "detail-syntax=%(vm)=%(lock)%(disk)"}, response, s),
      PB::Common::ResultCode::CRITICAL)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: files=backup0, dns=1073741824");
}

TEST(CheckProxmoxVms, ThresholdsTakeUnitsAndEmitPerfdata) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "pve1";
  response_t response;
  EXPECT_EQ(run_vms(api, {"warning=cpu > 20", "critical=memory_pct > 90 or (state = 'running' and uptime < 10m)"}, response, s),
            PB::Common::ResultCode::CRITICAL)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: web01: running, files: running") << "web01 is at 25% cpu (warning); files was started 300s ago (critical)";
  const std::string perf = perf_of(response);
  EXPECT_NE(perf.find("web01 cpu=25%"), std::string::npos) << perf;
  EXPECT_NE(perf.find("web01 memory=4294967296B"), std::string::npos) << perf;
  EXPECT_NE(perf.find("web01 memory pct=50%"), std::string::npos) << perf;
  EXPECT_NE(perf.find("db01 uptime=0s"), std::string::npos) << perf;
}

TEST(CheckProxmoxVms, CpuAndMemoryAlwaysGraphed) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "pve2";
  response_t response;
  EXPECT_EQ(run_vms(api, {"filter=vm = 'dns'"}, response, s), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_EQ(join_lines(response), "OK: All 1 guest(s) are ok");
  EXPECT_EQ(perf_of(response), "dns cpu=0% dns memory=104857600B");
}

TEST(CheckProxmoxVms, NamedGuestsMustExistAndRun) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.local_hostname = "pve1";  // the scope would be pve1: vm= looks cluster-wide anyway
  response_t found;
  EXPECT_EQ(run_vms(api, {"vm=web01", "vm=200"}, found, s), PB::Common::ResultCode::OK) << join_lines(found);
  EXPECT_EQ(join_lines(found), "OK: All 2 guest(s) are ok") << "dns (by vmid) is on pve2 and still found";
  EXPECT_EQ(api.requests, (std::vector<std::string>{"pve1.example.com /cluster/resources?type=vm"})) << "vm= needs no node list";

  response_t missing;
  EXPECT_EQ(run_vms(api, {"vm=web01", "vm=ghost", "vm=db01", "detail-syntax=%(vm)=%(state) required=%(required)"}, missing, s),
            PB::Common::ResultCode::CRITICAL)
      << join_lines(missing);
  EXPECT_EQ(join_lines(missing), "CRITICAL: db01=stopped required=1, ghost=missing required=1")
      << "a named guest must be running; one the API did not return is missing";
  // A stopped guest uses nothing (a real 0); a missing one has no usage at all.
  EXPECT_NE(perf_of(missing).find("db01 cpu=0%"), std::string::npos) << perf_of(missing);
  EXPECT_EQ(perf_of(missing).find("ghost"), std::string::npos) << perf_of(missing);
}

TEST(CheckProxmoxVms, AGuestOnAnOfflineNodeHasNoUsage) {
  fake_api api = fake_api::cluster();
  response_t response;
  EXPECT_EQ(run_vms(api, {"vm=legacy", "detail-syntax=%(vm) %(state) cpu=%(cpu) mem=%(memory) up=%(uptime) max=%(memory_max)"}, response),
            PB::Common::ResultCode::CRITICAL)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: legacy unknown cpu=unknown mem=unknown up=unknown max=unknown");
  EXPECT_EQ(perf_of(response), "") << "its node is offline: nothing was measured, so nothing is graphed";
  // Usage thresholds do not match it in either direction; state does.
  response_t quiet;
  EXPECT_EQ(run_vms(api, {"vm=legacy", "warning=cpu < 1 or memory < 1", "critical=uptime < 1d"}, quiet), PB::Common::ResultCode::OK)
      << join_lines(quiet);
}

TEST(CheckProxmoxVms, ANamedTemplateIsCheckedDespiteTheDefaultFilter) {
  fake_api api = fake_api::cluster();
  response_t response;
  EXPECT_EQ(run_vms(api, {"vm=debian-13-tmpl", "detail-syntax=%(vm)=%(state) template=%(template)"}, response), PB::Common::ResultCode::CRITICAL)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: debian-13-tmpl=stopped template=1") << "naming a template is asking about it, not OK: No guests found";
}

TEST(CheckProxmoxVms, ANamedGuestTheFilterDropsIsUnknownNotGreen) {
  fake_api api = fake_api::cluster();
  response_t dropped;
  EXPECT_EQ(run_vms(api, {"vm=web01", "vm=dns", "filter=node = 'pve1'"}, dropped), PB::Common::ResultCode::UNKNOWN) << join_lines(dropped);
  EXPECT_EQ(join_lines(dropped),
            "The filter excludes a guest named in vm= (dns), so the check cannot report on it: widen `filter` or drop the name from vm=");

  // A missing name has no node either, so the same filter would hide it.
  response_t missing;
  EXPECT_EQ(run_vms(api, {"vm=web01", "vm=ghost", "filter=node = 'pve1'"}, missing), PB::Common::ResultCode::UNKNOWN) << join_lines(missing);
  EXPECT_NE(join_lines(missing).find("(ghost (missing))"), std::string::npos) << join_lines(missing);

  // Without vm= a filter is just a filter.
  response_t listing;
  EXPECT_EQ(run_vms(api, {"filter=node = 'pve1' and template = 0"}, listing), PB::Common::ResultCode::OK) << join_lines(listing);
}

TEST(CheckProxmoxVms, NoGuestsIsOk) {
  fake_api api = fake_api::cluster();
  api.serve("/cluster/resources?type=vm", R"({"data":[]})");
  pve_checks::settings s = configured();
  s.node = "*";
  response_t response;
  EXPECT_EQ(run_vms(api, {}, response, s), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_EQ(join_lines(response), "OK: No guests found");
}

TEST(CheckProxmoxVms, AFailureOnTheSecondRequestIsReportedAlone) {
  fake_api api = fake_api::cluster();
  api.errors["/cluster/resources?type=vm"] = std::make_pair(403, "Permission check failed");
  response_t response;
  EXPECT_EQ(run_vms(api, {}, response), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(response.lines_size(), 1);
  EXPECT_EQ(join_lines(response).find("Proxmox VE API at 'https://pve1.example.com:8006' denied GET /cluster/resources?type=vm"), 0u) << join_lines(response);
}

// --- check_proxmox_nodes ------------------------------------------------------

// An online node that reports no maximum has no share to compare: unknown,
// like check_proxmox_vms, not a 0% that passes every threshold.
TEST(CheckProxmoxNodes, AnOnlineNodeWithoutAMaximumHasNoPercentage) {
  fake_api api = fake_api::cluster();
  api.serve("/cluster/resources?type=node",
            R"({"data":[{"id":"node/pve1","node":"pve1","status":"online","type":"node","maxcpu":4,"cpu":0.5,"mem":1000,"maxmem":0,)"
            R"("disk":2000,"maxdisk":4000,"uptime":60}]})");
  response_t response;
  EXPECT_EQ(run_nodes(api, {"warning=memory_pct >= 0", "critical=disk_pct > 90", "top-syntax=${status}: ${list}"}, response),
            PB::Common::ResultCode::OK)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "OK: pve1: online, memory unknown, root fs 50%");
  const std::string perf = perf_of(response);
  EXPECT_EQ(perf.find("memory pct"), std::string::npos) << perf;
  EXPECT_NE(perf.find("pve1 disk pct=50%"), std::string::npos) << perf;
}

TEST(CheckProxmoxNodes, FromOutsideTheClusterEveryNodeIsChecked) {
  fake_api api = fake_api::cluster();
  response_t response;
  // pve3 is offline (critical); pve2 is at 92% memory (warning); pve1 is fine.
  EXPECT_EQ(run_nodes(api, {}, response), PB::Common::ResultCode::CRITICAL) << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: pve2: online, memory 92.1875%, root fs 30%, pve3: offline, no usage reported");
  // An offline node keeps its row (online = 0 makes it critical) but has no usage to graph.
  EXPECT_EQ(perf_of(response).find("pve3"), std::string::npos) << perf_of(response);
  EXPECT_EQ(api.requests, (std::vector<std::string>{"pve1.example.com /cluster/status", "pve1.example.com /cluster/resources?type=node"}));
}

TEST(CheckProxmoxNodes, OnANodeOnlyThatNodeIsChecked) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.local_hostname = "pve1.example.com";
  response_t response;
  EXPECT_EQ(run_nodes(api, {}, response, s), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_EQ(join_lines(response), "OK: All 1 node(s) are ok");
  // cpu, memory and disk always; memory_pct and disk_pct because the default
  // thresholds name them.
  EXPECT_EQ(perf_of(response), "pve1 cpu=4% pve1 disk=12000000000B pve1 disk pct=12% pve1 memory=21474836480B pve1 memory pct=31%");
}

TEST(CheckProxmoxNodes, KeywordsAreExposed) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "*";
  response_t response;
  EXPECT_EQ(run_nodes(api,
                      {"filter=node = 'pve2'", "warning=cpus > 0",
                       "detail-syntax=%(node) %(state) online=%(online) cpu=%(cpu) cpus=%(cpus) mem=%(memory)/%(memory_max) %(memory_pct)% "
                       "disk=%(disk)/%(disk_max) %(disk_pct)% up=%(uptime)"},
                      response, s),
            PB::Common::ResultCode::WARNING)
      << join_lines(response);
  EXPECT_EQ(join_lines(response),
            "WARNING: pve2 online online=1 cpu=35.18 cpus=16 mem=63350767616/68719476736 92.1875% disk=30000000000/100000000000 30% up=86400");
  EXPECT_EQ(api.requests, std::vector<std::string>{"pve1.example.com /cluster/resources?type=node"}) << "* needs no node list";
}

TEST(CheckProxmoxNodes, ThresholdsTakeUnitsAndDurations) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "pve1,pve2";
  response_t response;
  EXPECT_EQ(run_nodes(api, {"warning=memory > 32G", "critical=uptime < 2d", "detail-syntax=%(node)"}, response, s), PB::Common::ResultCode::CRITICAL)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: pve2") << "pve2 booted a day ago and uses 59 GiB";
}

TEST(CheckProxmoxNodes, AnOfflineNodeHasNoUsage) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "pve3";
  response_t response;
  EXPECT_EQ(run_nodes(api, {"detail-syntax=%(node) %(state) cpus=%(cpus) mem=%(memory_pct)"}, response, s), PB::Common::ResultCode::CRITICAL)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: pve3 offline cpus=8 mem=unknown");
  EXPECT_EQ(perf_of(response), "") << "no usage was measured, so none is graphed";
  // A threshold on usage does not match an offline node in either direction.
  response_t low;
  EXPECT_EQ(run_nodes(api, {"warning=none", "critical=memory_pct < 50 or cpu < 1", "detail-syntax=%(node)"}, low, s), PB::Common::ResultCode::OK)
      << join_lines(low);
}

TEST(CheckProxmoxNodes, ADeniedRequestIsUnknown) {
  fake_api api = fake_api::cluster();
  api.errors["/cluster/resources?type=node"] = std::make_pair(403, "Permission check failed");
  response_t response;
  EXPECT_EQ(run_nodes(api, {}, response), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(response).find("Proxmox VE API at 'https://pve1.example.com:8006' denied GET /cluster/resources?type=node"), 0u) << join_lines(response);
}

// --- check_proxmox_storage ----------------------------------------------------

TEST(CheckProxmoxStorage, FromOutsideTheClusterASharedStorageIsOneRow) {
  fake_api api = fake_api::cluster();
  response_t response;
  // Critical: pve2/local-lvm at 92%. Warning: pve2/local at 85%,
  // nfs-backup at 87.5%, and everything pve3 (offline) reports as unknown -
  // ceph-vm and nfs-backup once each, not once per node. Listed in the
  // order the API returned them.
  EXPECT_EQ(run_storage(api, {"detail-syntax=%(label)"}, response), PB::Common::ResultCode::CRITICAL) << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: ceph-vm, nfs-backup, pve2/local, pve2/local-lvm, pve3/local, pve3/local-lvm");
  EXPECT_EQ(api.requests, (std::vector<std::string>{"pve1.example.com /cluster/status", "pve1.example.com /cluster/resources?type=storage"}));
  // pve3's own storage is reported by nobody who has it: no usage, no perfdata.
  // A shared one another node has available keeps that node's usage.
  const std::string perf = perf_of(response);
  EXPECT_EQ(perf.find("pve3/"), std::string::npos) << perf;
  EXPECT_NE(perf.find("ceph-vm used="), std::string::npos) << perf;
}

TEST(CheckProxmoxStorage, AStorageNoNodeHasAvailableHasNoUsage) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "pve3";
  response_t response;
  EXPECT_EQ(run_storage(api, {"filter=label = 'pve3/local'", "detail-syntax=%(label) %(state) %(used_pct)% used=%(used) free=%(free)"}, response, s),
            PB::Common::ResultCode::WARNING)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "WARNING: pve3/local unknown unknown% used=unknown free=unknown");
  EXPECT_EQ(perf_of(response), "");
}

TEST(CheckProxmoxStorage, TheDefaultLineSaysUsageUnknownNotUnknownPercent) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "pve3";
  response_t response;
  EXPECT_EQ(run_storage(api, {"filter=label = 'pve3/local'"}, response, s), PB::Common::ResultCode::WARNING) << join_lines(response);
  EXPECT_EQ(join_lines(response), "WARNING: pve3/local: unknown, usage unknown");
}

// A storage the API reports without a size has usage, but no share of it.
TEST(CheckProxmoxStorage, AStorageWithoutASizeHasNoPercentage) {
  fake_api api = fake_api::cluster();
  api.serve("/cluster/resources?type=storage",
            R"({"data":[{"id":"storage/pve1/odd","node":"pve1","storage":"odd","type":"storage","plugintype":"dir","shared":0,"status":"available",)"
            R"("disk":5000,"maxdisk":0,"content":"images"}]})");
  response_t response;
  EXPECT_EQ(run_storage(api, {"warning=used_pct >= 0", "top-syntax=${status}: ${list}"}, response), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_EQ(join_lines(response), "OK: pve1/odd: available, usage unknown");
  EXPECT_EQ(perf_of(response).find("used pct"), std::string::npos) << perf_of(response);
}

TEST(CheckProxmoxStorage, OnANodeItsOwnAndTheSharedStorage) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.local_hostname = "pve1";
  response_t response;
  EXPECT_EQ(run_storage(api, {}, response, s), PB::Common::ResultCode::WARNING) << join_lines(response);
  EXPECT_EQ(join_lines(response), "WARNING: nfs-backup: available, 87.5% used");
  const std::string perf = perf_of(response);
  EXPECT_NE(perf.find("ceph-vm used=4000000000000B"), std::string::npos) << perf;
  EXPECT_NE(perf.find("pve1/local used pct=20%"), std::string::npos) << perf;
  EXPECT_EQ(perf.find("pve2/"), std::string::npos) << perf;
}

TEST(CheckProxmoxStorage, KeywordsAreExposed) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "*";
  response_t response;
  EXPECT_EQ(run_storage(api,
                        {"filter=storage = 'ceph-vm'", "warning=size > 0",
                         "detail-syntax=%(storage) %(label) node=%(node) nodes=%(nodes) unavailable=%(unavailable_on) %(type) %(content) "
                         "shared=%(shared) %(state) %(used)/%(size) free=%(free) %(used_pct)% %(free_pct)%"},
                        response, s),
            PB::Common::ResultCode::WARNING)
      << join_lines(response);
  EXPECT_EQ(join_lines(response),
            "WARNING: ceph-vm ceph-vm node=pve1,pve2,pve3 nodes=3 unavailable=pve3 rbd images,rootdir shared=1 unknown 4000000000000/10000000000000 "
            "free=6000000000000 40% 60%");
}

TEST(CheckProxmoxStorage, FiltersAndThresholdsWithUnits) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "pve1,pve2";
  response_t response;
  EXPECT_EQ(run_storage(api, {"filter=shared = 0 and type = 'lvmthin'", "warning=free < 500G", "critical=free < 100G", "detail-syntax=%(label)"}, response, s),
            PB::Common::ResultCode::CRITICAL)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "CRITICAL: pve2/local-lvm") << "80G free of 1T";

  response_t shared;
  EXPECT_EQ(run_storage(api, {"filter=shared = 1", "top-syntax=%(status): %(count) %(list)", "detail-syntax=%(label)=%(state)"}, shared, s),
            PB::Common::ResultCode::WARNING)
      << join_lines(shared);
  EXPECT_EQ(join_lines(shared), "WARNING: 2 ceph-vm=available, nfs-backup=available") << "pve3 is out of scope, so both are available";
}

TEST(CheckProxmoxStorage, NoStorageIsUnknown) {
  fake_api api = fake_api::cluster();
  api.serve("/cluster/resources?type=storage", R"({"data":[]})");
  pve_checks::settings s = configured();
  s.node = "*";
  response_t response;
  EXPECT_EQ(run_storage(api, {}, response, s), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
  EXPECT_EQ(join_lines(response), "UNKNOWN: No storage found");
}

TEST(CheckProxmoxStorage, AnUnknownNodeSettingIsRefused) {
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.node = "pve9";
  response_t response;
  EXPECT_EQ(run_storage(api, {}, response, s), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(response).find("Invalid `node` under [/settings/proxmox]: 'pve9' is not a node of this cluster"), 0u) << join_lines(response);
  EXPECT_EQ(api.requests, std::vector<std::string>{"pve1.example.com /cluster/status"}) << "no storage request once the scope is refused";
}

// ============================================================================
// Coverage of the error contract and the edges, command by command
// ============================================================================

namespace {

typedef PB::Common::ResultCode (*runner_fn)(fake_api &, const std::vector<std::string> &, response_t &, const pve_checks::settings &);

struct command_case {
  const char *name;
  runner_fn run;
};

const command_case kCommands[] = {
    {"check_proxmox", [](fake_api &a, const std::vector<std::string> &v, response_t &r, const pve_checks::settings &s) { return run_cluster(a, v, r, s); }},
    {"check_proxmox_vms", [](fake_api &a, const std::vector<std::string> &v, response_t &r, const pve_checks::settings &s) { return run_vms(a, v, r, s); }},
    {"check_proxmox_nodes", [](fake_api &a, const std::vector<std::string> &v, response_t &r, const pve_checks::settings &s) { return run_nodes(a, v, r, s); }},
    {"check_proxmox_storage",
     [](fake_api &a, const std::vector<std::string> &v, response_t &r, const pve_checks::settings &s) { return run_storage(a, v, r, s); }},
};

const std::string kAt = "Unexpected answer from the Proxmox VE API at 'https://pve1.example.com:8006': ";

}  // namespace

TEST(PveCommands, AFilterThatDoesNotParseIsUnknownBeforeAnyRequest) {
  for (const command_case &c : kCommands) {
    fake_api api = fake_api::cluster();
    response_t response;
    EXPECT_EQ(c.run(api, {"filter=state = = 'x' ((("}, response, configured()), PB::Common::ResultCode::UNKNOWN) << c.name << ": " << join_lines(response);
    EXPECT_TRUE(api.requests.empty()) << c.name;
  }
}

TEST(PveCommands, AnUnknownOptionIsUnknownBeforeAnyRequest) {
  for (const command_case &c : kCommands) {
    fake_api api = fake_api::cluster();
    response_t response;
    EXPECT_EQ(c.run(api, {"--no-such-option"}, response, configured()), PB::Common::ResultCode::UNKNOWN) << c.name << ": " << join_lines(response);
    EXPECT_TRUE(api.requests.empty()) << c.name;
  }
}

TEST(PveCommands, ANonPositiveTimeoutIsRefusedByEveryCommand) {
  for (const command_case &c : kCommands) {
    fake_api api = fake_api::cluster();
    response_t response;
    EXPECT_EQ(c.run(api, {"timeout=-1"}, response, configured()), PB::Common::ResultCode::UNKNOWN) << c.name;
    EXPECT_EQ(join_lines(response), "Invalid timeout=-1: give the deadline for each API request in seconds, a positive number") << c.name;
    EXPECT_EQ(api.factories, 0) << c.name << ": refused before the client is built";
  }
}

TEST(PveCommands, AnUnusableConfigurationIsRefusedByEveryCommand) {
  for (const command_case &c : kCommands) {
    fake_api api = fake_api::cluster();
    pve_checks::settings s = configured();
    s.token_id.clear();
    response_t response;
    EXPECT_EQ(c.run(api, {}, response, s), PB::Common::ResultCode::UNKNOWN) << c.name;
    EXPECT_EQ(join_lines(response).find("No API token configured for Proxmox VE"), 0u) << c.name << ": " << join_lines(response);
    EXPECT_EQ(api.factories, 0) << c.name;
  }
}

TEST(PveCommands, AClientThatCannotBeBuiltIsUnknownForEveryCommand) {
  const pve_checks::fetcher_factory broken = [](const pve_checks::target &) -> pve_checks::fetcher { throw std::runtime_error("Failed to load CA bundle"); };
  const std::string expected = "Failed to set up the connection to the Proxmox VE API (https://pve1.example.com:8006): Failed to load CA bundle";
  PB::Commands::QueryRequestMessage::Request request;
  response_t vms, nodes, storage;
  pve_checks::check_proxmox_vms(configured(), request, &vms, broken);
  pve_checks::check_proxmox_nodes(configured(), request, &nodes, broken);
  pve_checks::check_proxmox_storage(configured(), request, &storage, broken);
  for (const response_t *r : {&vms, &nodes, &storage}) {
    EXPECT_EQ(r->result(), PB::Common::ResultCode::UNKNOWN);
    EXPECT_EQ(join_lines(*r), expected);
  }
}

TEST(PveCommands, AClusterStatusWithoutNodesIsAnUnexpectedAnswerWhereverTheScopeNeedsIt) {
  // check_proxmox reads it for the report, the others for the node scope.
  for (const command_case &c : kCommands) {
    fake_api api = fake_api::cluster();
    api.serve("/cluster/status", R"({"data":[{"type":"cluster","name":"prod","quorate":1}]})");
    response_t response;
    EXPECT_EQ(c.run(api, {}, response, configured()), PB::Common::ResultCode::UNKNOWN) << c.name;
    EXPECT_EQ(join_lines(response), kAt + "/cluster/status: no node entries") << c.name;
  }
}

TEST(PveCommands, AResourceListThatIsNotAListIsAnUnexpectedAnswer) {
  const std::pair<const char *, const char *> paths[] = {{"check_proxmox_vms", "/cluster/resources?type=vm"},
                                                         {"check_proxmox_nodes", "/cluster/resources?type=node"},
                                                         {"check_proxmox_storage", "/cluster/resources?type=storage"}};
  for (const auto &p : paths) {
    for (const command_case &c : kCommands) {
      if (std::string(c.name) != p.first) continue;
      fake_api api = fake_api::cluster();
      api.serve(p.second, R"({"data":{"unexpected":"object"}})");
      response_t response;
      EXPECT_EQ(c.run(api, {}, response, configured()), PB::Common::ResultCode::UNKNOWN) << c.name;
      EXPECT_EQ(join_lines(response), kAt + "/cluster/resources: expected a list") << c.name;
    }
  }
}

TEST(PveCommands, ADeniedResourceListIsUnknownForEveryResourceCommand) {
  const std::pair<const char *, const char *> paths[] = {{"check_proxmox_vms", "/cluster/resources?type=vm"},
                                                         {"check_proxmox_storage", "/cluster/resources?type=storage"},
                                                         {"check_proxmox", "/cluster/status"}};
  for (const auto &p : paths) {
    for (const command_case &c : kCommands) {
      if (std::string(c.name) != p.first) continue;
      fake_api api = fake_api::cluster();
      api.errors[p.second] = std::make_pair(403, "Permission check failed");
      response_t response;
      EXPECT_EQ(c.run(api, {}, response, configured()), PB::Common::ResultCode::UNKNOWN) << c.name;
      EXPECT_EQ(join_lines(response).find(std::string("Proxmox VE API at 'https://pve1.example.com:8006' denied GET ") + p.second), 0u)
          << c.name << ": " << join_lines(response);
    }
  }
}

TEST(PveCommands, DebugModeTracesEveryRecordByItsShowName) {
  // debug=true replaces the message with the filter's trace, one line per
  // record as show() names it; the status is the same as without it.
  const char *const shown[] = {"match    prod", "ignored  debian-13-tmpl (stopped)", "critical pve3 (offline)", "match    pve1/local (available)"};
  for (std::size_t i = 0; i < 4; ++i) {
    const command_case &c = kCommands[i];
    fake_api api = fake_api::cluster();
    response_t plain, debug;
    const PB::Common::ResultCode expected = c.run(api, {}, plain, configured());
    EXPECT_EQ(c.run(api, {"debug=true"}, debug, configured()), expected) << c.name;
    EXPECT_NE(join_lines(debug).find(shown[i]), std::string::npos) << c.name << ": " << join_lines(debug);
  }
}

TEST(CheckProxmox, AVersionWithoutAVersionIsAnUnexpectedAnswer) {
  fake_api api = fake_api::cluster();
  api.serve("/version", R"({"data":{"release":"9.0"}})");
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(response), kAt + "/version: no version reported");
}

TEST(CheckProxmox, EveryOfflineNodeIsNamed) {
  fake_api api = fake_api::cluster();
  api.serve("/cluster/status", R"({"data":[{"type":"cluster","name":"prod","quorate":1,"nodes":3},
      {"type":"node","name":"pve1","online":1,"local":1},{"type":"node","name":"pve2","online":0},{"type":"node","name":"pve3","online":0}]})");
  response_t response;
  EXPECT_EQ(run_cluster(api, {"detail-syntax=%(nodes_offline) offline: %(offline_nodes)"}, response), PB::Common::ResultCode::WARNING) << join_lines(response);
  EXPECT_EQ(join_lines(response), "WARNING: 2 offline: pve2,pve3");
}

TEST(CheckProxmoxVms, SeveralGuestsTheFilterDropsAreNamedTogether) {
  fake_api api = fake_api::cluster();
  response_t response;
  EXPECT_EQ(run_vms(api, {"vm=dns", "vm=mail", "filter=node = 'pve1'"}, response), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
  EXPECT_EQ(join_lines(response),
            "The filter excludes guests named in vm= (dns, mail), so the check cannot report on them: widen `filter` or drop the name from vm=");
}

TEST(CheckProxmoxVms, AGuestWithoutANameIsNamedByItsVmid) {
  fake_api api = fake_api::cluster();
  api.serve("/cluster/resources?type=vm", R"({"data":[{"type":"qemu","vmid":150,"node":"pve1","status":"running","template":0}]})");
  pve_checks::settings s = configured();
  s.node = "*";
  response_t listing;
  EXPECT_EQ(run_vms(api, {"detail-syntax=%(vm)=%(id)", "top-syntax=${list}"}, listing, s), PB::Common::ResultCode::OK) << join_lines(listing);
  EXPECT_EQ(join_lines(listing), "150=qemu/150");
  response_t named;
  EXPECT_EQ(run_vms(api, {"vm=150"}, named, s), PB::Common::ResultCode::OK) << join_lines(named);
  EXPECT_EQ(join_lines(named), "OK: All 1 guest(s) are ok");
}

// --- the client and the error contract --------------------------------------

TEST(PveClient, NoEndpointIsUnreachableWithoutARequest) {
  pve_checks::target t;
  int calls = 0;
  pve_checks::api_client client(t, [&calls](const pve_checks::endpoint &, const std::string &) -> std::string {
    ++calls;
    return "";
  });
  EXPECT_THROW(client.get("/version"), pve_checks::pve_unreachable);
  EXPECT_EQ(calls, 0);
}

TEST(PveClient, RememberedEndpointPastAShorterListWrapsAround) {
  // A reload can leave the remembered index past the end of a shorter list.
  fake_api api = fake_api::cluster();
  pve_checks::settings s = configured();
  s.url = "https://pve1:8006,https://pve2:8006";
  auto memory = std::make_shared<pve_checks::failover_memory>();
  memory->preferred.store(5);
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response, s, memory), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_EQ(api.requests.front(), "pve2 /version") << "5 % 2 = 1";
}

TEST(PveClient, OnlyTheGatewayStatusesFailOver) {
  for (const long status : {502L, 503L, 504L}) EXPECT_TRUE(pve_checks::is_failover_status(status)) << status;
  for (const long status : {400L, 401L, 403L, 404L, 500L, 501L, 595L}) EXPECT_FALSE(pve_checks::is_failover_status(status)) << status;
}

TEST(PveClient, AnHttpErrorWithoutAReasonIsJustTheStatus) {
  const pve_checks::pve_http_error bare(500, "");
  EXPECT_STREQ(bare.what(), "HTTP 500");
  EXPECT_EQ(bare.status(), 500);
  const pve_checks::pve_http_error full(596, "Broken pipe", "{}");
  EXPECT_STREQ(full.what(), "HTTP 596 Broken pipe");
  EXPECT_EQ(full.reason(), "Broken pipe");
  EXPECT_EQ(full.body(), "{}");
}

TEST(PveClient, RedactionReplacesEveryCopyButNeverATooShortSecret) {
  pve_checks::target t;
  t.token_secret = "s3cr3t";
  EXPECT_EQ(pve_checks::redact(t, "a s3cr3t b s3cr3t"), "a <redacted> b <redacted>");
  t.token_secret = "abc";
  EXPECT_EQ(pve_checks::redact(t, "abc in a message about abc"), "abc in a message about abc")
      << "a secret this short would redact ordinary words; resolve_target never accepts one in practice";
}

TEST(PveClient, EveryUntrustedCertificateWordingGetsTheCaHint) {
  for (const char *reason : {"certificate verify failed", "self-signed certificate in certificate chain", "self signed certificate",
                             "unable to get local issuer certificate"}) {
    EXPECT_NE(pve_checks::tls_hint(reason, "/etc/nsclient/pve-root-ca.pem").find("/etc/pve/pve-root-ca.pem"), std::string::npos) << reason;
    EXPECT_NE(pve_checks::tls_hint(reason, "").find("trusts no certificate"), std::string::npos) << reason;
  }
  EXPECT_EQ(pve_checks::tls_hint("Connection refused", "/etc/nsclient/pve-root-ca.pem"), "");
  EXPECT_EQ(pve_checks::tls_hint("Connection refused", ""), "");
}

TEST(PveClient, AnAnswerThatIsNotAnObjectHasNoDataEnvelope) {
  fake_api api = fake_api::cluster();
  api.serve("/version", "[1,2,3]");
  response_t response;
  EXPECT_EQ(run_cluster(api, {}, response), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(response), "Unexpected answer from the Proxmox VE API at 'https://pve1.example.com:8006' to GET /version: no \"data\" member");
}

TEST(PveClient, RequiredNamesMatchByNameOrVmidOnly) {
  pve_checks::required_names wanted({"web01", "150", "ghost"});
  EXPECT_FALSE(wanted.empty());
  EXPECT_TRUE(wanted.claim("web01", "100"));
  EXPECT_TRUE(wanted.claim("", "150")) << "a nameless guest by its vmid";
  EXPECT_FALSE(wanted.claim("", "")) << "nothing matches an empty name and vmid";
  EXPECT_FALSE(wanted.claim("db01", "101"));
  std::vector<std::string> missing;
  wanted.for_each_missing([&missing](const std::string &n) { missing.push_back(n); });
  EXPECT_EQ(missing, std::vector<std::string>{"ghost"});
  EXPECT_TRUE(pve_checks::required_names({}).empty());
}

// --- url parsing --------------------------------------------------------------

TEST(PveSettings, EveryMalformedUrlIsRefusedWithItsReason) {
  const std::pair<const char *, const char *> cases[] = {
      {"   ", "empty url"},
      {"https://", "has no host"},
      {"https:///api2/json", "has no host"},
      {"https://[fd00::11", "has an unterminated IPv6 literal"},
      {"https://[fd00::11]x", "has an invalid port"},
      {"https://[fd00::11]:", "has an invalid port"},
      {"https://[]:8006", "has no host"},
      {"https://pve1:", "has an empty port"},
      {"https://pve 1:8006", "contains whitespace or control characters"},
      {"https://pve1:8006/a\tb", "contains whitespace or control characters"},
      {"ftp://pve1", "is not https"},
  };
  for (const auto &c : cases) {
    pve_checks::endpoint e;
    std::string error;
    EXPECT_FALSE(pve_checks::parse_url(c.first, e, error)) << c.first;
    EXPECT_NE(error.find(c.second), std::string::npos) << c.first << ": " << error;
  }
}

TEST(PveSettings, AddressesAndHostHeaders) {
  pve_checks::endpoint e;
  std::string error;
  ASSERT_TRUE(pve_checks::parse_url("fd00::11", e, error)) << error;
  EXPECT_EQ(e.host, "fd00::11") << "an unbracketed IPv6 literal is all host";
  EXPECT_EQ(e.port, "8006");
  EXPECT_EQ(e.host_header(), "[fd00::11]:8006");
  ASSERT_TRUE(pve_checks::parse_url("https://[fd00::11]:443/", e, error)) << error;
  EXPECT_EQ(e.host_header(), "[fd00::11]") << "the default https port is left out";
  EXPECT_EQ(e.address(), "https://[fd00::11]");
  ASSERT_TRUE(pve_checks::parse_url("https://pve1.example.com:8006//", e, error)) << error;
  EXPECT_EQ(e.base_path, "") << "trailing slashes are dropped";
  ASSERT_TRUE(pve_checks::parse_url("https://gw/pve/api2/json", e, error)) << error;
  EXPECT_EQ(e.base_path, "/pve");
  ASSERT_TRUE(pve_checks::parse_url("https://gw/api", e, error)) << error;
  EXPECT_EQ(e.base_path, "/api") << "a path shorter than /api2/json is kept";
}
