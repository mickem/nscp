// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Unit tests for the CheckProxmox module class: the settings it registers
// and that every dispatch method resolves the target from those settings -
// shown with configurations the resolver refuses before any connection is
// made. The check logic itself is covered by check_proxmox_test through an
// injected fetcher; no test here reaches an API.

#include <gtest/gtest.h>

#include <chrono>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/protobuf/facts.hpp>
#include <nscapi/test_helpers.hpp>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "CheckProxmox.h"
#include "pve_facts.hpp"

// Test binaries have no generated module glue, so the plugin singleton
// (normally provided by NSC_WRAP_DLL()) must be defined here.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

namespace {

const char *const kRoot = "/settings/proxmox";

typedef PB::Commands::QueryRequestMessage::Request request_type;
typedef PB::Commands::QueryResponseMessage::Response response_type;

std::string message_of(const response_type &r) { return r.lines_size() > 0 ? r.lines(0).message() : std::string(); }

nscapi::facts::request facts_request(const std::string &reason) {
  PB::Facts::FactsQueryMessage message;
  message.add_payload()->set_reason(reason);
  return nscapi::facts::request(message.SerializeAsString());
}

// The proxmox set's error, or "" if the round produced none.
std::string proxmox_error(const nscapi::facts::response &response) {
  const PB::Facts::FactsMessage message = response.to_message();
  for (const PB::Facts::FactSet &set : message.payload(0).sets()) {
    if (set.id() == pve_facts::set_proxmox) return set.error();
  }
  return std::string();
}

class CheckProxmoxModule : public ::testing::Test {
 protected:
  nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }

  void SetUp() override {
    core().reset();
    module_.set_id(42);
  }
  void TearDown() override {
    module_.unloadModule();
    core().reset();
  }

  bool load() { return module_.loadModuleEx("", NSCAPI::dontStart); }

  typedef void (CheckProxmox::*check_fn)(const request_type &, response_type *);
  // Every check, with the message it answered.
  std::vector<std::pair<std::string, std::string> > run_all() {
    const std::vector<std::pair<check_fn, std::string> > checks = {{&CheckProxmox::check_proxmox, "check_proxmox"},
                                                                   {&CheckProxmox::check_proxmox_vms, "check_proxmox_vms"},
                                                                   {&CheckProxmox::check_proxmox_nodes, "check_proxmox_nodes"},
                                                                   {&CheckProxmox::check_proxmox_storage, "check_proxmox_storage"}};
    std::vector<std::pair<std::string, std::string> > ret;
    for (const auto &c : checks) {
      request_type request;
      request.set_command(c.second);
      response_type response;
      (module_.*c.first)(request, &response);
      EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN) << c.second << ": " << message_of(response);
      ret.push_back(std::make_pair(c.second, message_of(response)));
    }
    return ret;
  }

  CheckProxmox module_;
};

}  // namespace

TEST_F(CheckProxmoxModule, LoadRegistersItsKeysWithTheDocumentedDefaults) {
  ASSERT_TRUE(load());

  EXPECT_EQ(core().default_for(kRoot, "url"), "https://localhost:8006");
  EXPECT_EQ(core().default_for(kRoot, "token id"), "");
  EXPECT_EQ(core().default_for(kRoot, "token secret"), "");
  EXPECT_EQ(core().default_for(kRoot, "token file"), "");
  EXPECT_EQ(core().default_for(kRoot, "node"), "");
  EXPECT_EQ(core().default_for(kRoot, "timeout"), "10");
  EXPECT_EQ(core().default_for(kRoot, "max response size"), "16");
  EXPECT_EQ(core().default_for(kRoot, "metrics interval"), "60");
}

TEST_F(CheckProxmoxModule, TlsDefaultsVerifyTheServer) {
  ASSERT_TRUE(load());

  EXPECT_EQ(core().default_for(kRoot, "ca"), "${ca-path}");
  EXPECT_EQ(core().default_for(kRoot, "verify mode"), "peer");
  EXPECT_EQ(core().default_for(kRoot, "tls version"), "tlsv1.2+");
}

TEST_F(CheckProxmoxModule, TheSecretIsRegisteredAsSensitive) {
  ASSERT_TRUE(load());

  EXPECT_TRUE(core().is_sensitive("token secret"));
  EXPECT_FALSE(core().is_sensitive("token id"));
  EXPECT_FALSE(core().is_sensitive("token file"));
}

TEST_F(CheckProxmoxModule, NoTokenIsRefusedByEveryCheck) {
  ASSERT_TRUE(load());

  for (const auto &r : run_all()) {
    EXPECT_EQ(r.second.find("No API token configured for Proxmox VE"), 0u) << r.first << ": " << r.second;
  }
}

TEST_F(CheckProxmoxModule, AZeroTimeoutIsRefusedByEveryCheck) {
  core().set_setting(kRoot, "token id", "nscp@pve!monitoring");
  core().set_setting(kRoot, "token secret", "s3cr3t-value");
  core().set_setting(kRoot, "timeout", "0");
  ASSERT_TRUE(load());

  for (const auto &r : run_all()) {
    EXPECT_EQ(r.second.find("Invalid `timeout` under [/settings/proxmox]: 0"), 0u) << r.first << ": " << r.second;
  }
}

TEST_F(CheckProxmoxModule, PlainHttpIsRefusedByEveryCheck) {
  core().set_setting(kRoot, "url", "http://pve1.example.invalid:8006");
  core().set_setting(kRoot, "token id", "nscp@pve!monitoring");
  core().set_setting(kRoot, "token secret", "s3cr3t-value");
  ASSERT_TRUE(load());

  for (const auto &r : run_all()) {
    EXPECT_EQ(r.second.find("Invalid `url` under [/settings/proxmox]: 'http://pve1.example.invalid:8006' is not https"), 0u) << r.first << ": " << r.second;
    EXPECT_EQ(r.second.find("s3cr3t-value"), std::string::npos) << r.second;
  }
}

TEST_F(CheckProxmoxModule, AMissingTokenFileIsRefused) {
  core().set_setting(kRoot, "token id", "nscp@pve!monitoring");
  core().set_setting(kRoot, "token file", "/nonexistent-nscp-test/pve-token");
  ASSERT_TRUE(load());

  for (const auto &r : run_all()) {
    EXPECT_EQ(r.second, "Invalid `token file` under [/settings/proxmox]: Failed to read token file '/nonexistent-nscp-test/pve-token'") << r.first;
  }
}

// A reload re-reads the settings and swaps them in whole.
TEST_F(CheckProxmoxModule, ReloadPicksUpNewSettings) {
  core().set_setting(kRoot, "timeout", "0");
  ASSERT_TRUE(load());
  core().set_setting(kRoot, "token id", "nscp@pve!monitoring");
  core().set_setting(kRoot, "token secret", "s3cr3t-value");
  core().set_setting(kRoot, "timeout", "10");
  core().set_setting(kRoot, "max response size", "-5");
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::reloadStart));

  for (const auto &r : run_all()) {
    EXPECT_EQ(r.second.find("Invalid `max response size`"), 0u) << r.first << ": " << r.second;
  }
}

// --- facts --------------------------------------------------------------------

TEST_F(CheckProxmoxModule, NoFactsAreProducedByDefault) {
  ASSERT_TRUE(load());
  EXPECT_EQ(core().default_for(std::string(kRoot) + "/facts", "proxmox"), "false");
  EXPECT_EQ(core().default_for(std::string(kRoot) + "/facts", "proxmox.vms"), "false");
  EXPECT_EQ(core().default_for(std::string(kRoot) + "/facts", "proxmox.containers"), "false");

  nscapi::facts::response response;
  module_.fetchFacts(facts_request("scheduled"), response);
  EXPECT_EQ(response.to_message().payload(0).sets_size(), 0);
}

// An API that is down must not hold the service start: the startup round
// claims the set and says when it will be read.
TEST_F(CheckProxmoxModule, FactsAreNotCollectedAtStartup) {
  core().set_setting(std::string(kRoot) + "/facts", "proxmox.vms", "true");
  ASSERT_TRUE(load());

  nscapi::facts::response response;
  module_.fetchFacts(facts_request("startup"), response);
  EXPECT_EQ(proxmox_error(response).find("Not collected during startup"), 0u) << proxmox_error(response);
}

// A configuration the checks refuse is refused for the facts too, named
// against the set so the core keeps what it holds.
TEST_F(CheckProxmoxModule, FactsResolveTheTargetLikeTheChecks) {
  core().set_setting(std::string(kRoot) + "/facts", "proxmox", "true");
  ASSERT_TRUE(load());

  nscapi::facts::response response;
  module_.fetchFacts(facts_request("scheduled"), response);
  EXPECT_EQ(proxmox_error(response).find("No API token configured for Proxmox VE"), 0u) << proxmox_error(response);
  EXPECT_EQ(response.to_message().payload(0).sets(0).facts().fields_size(), 0);
}

TEST_F(CheckProxmoxModule, ReloadTurnsFactsOff) {
  core().set_setting(std::string(kRoot) + "/facts", "proxmox.containers", "true");
  ASSERT_TRUE(load());
  core().set_setting(std::string(kRoot) + "/facts", "proxmox.containers", "false");
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::reloadStart));

  nscapi::facts::response response;
  module_.fetchFacts(facts_request("startup"), response);
  EXPECT_EQ(response.to_message().payload(0).sets_size(), 0);
}

// --- metrics ------------------------------------------------------------------

namespace {

// fetchMetrics until it publishes something (the refresher's first walk has
// finished), for up to five seconds.
PB::Metrics::MetricsMessage::Response metrics_once_walked(CheckProxmox &module) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (true) {
    PB::Metrics::MetricsMessage::Response response;
    module.fetchMetrics(&response);
    if (response.bundles_size() > 0 || std::chrono::steady_clock::now() >= deadline) return response;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

void enable_metrics(nscapi::test_helpers::stub_core &core) { core.set_setting(kRoot, "metrics", "true"); }

}  // namespace

// The core asks every module for its metrics on every metrics interval,
// whether or not anything reads them, so a walk started by fetchMetrics would
// poll the API on every agent the module is enabled on. Off by default, like
// the facts: no walk, no thread, nothing published, nothing logged.
TEST_F(CheckProxmoxModule, NoMetricsAreWalkedByDefault) {
  ASSERT_TRUE(load());
  EXPECT_EQ(core().default_for(kRoot, "metrics"), "false");
  nscapi::test_helpers::stdout_capture out;
  // Without a token a walk fails before any connection, at once: had one
  // started, it would have published up 0 and logged within this window.
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
  while (std::chrono::steady_clock::now() < until) {
    PB::Metrics::MetricsMessage::Response response;
    module_.fetchMetrics(&response);
    EXPECT_EQ(response.bundles_size(), 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_TRUE(module_.unloadModule());
  EXPECT_FALSE(out.contains("for the metrics")) << out.str();
}

// Turning it off on a reload stops the walk and the publishing.
TEST_F(CheckProxmoxModule, ReloadTurnsMetricsOff) {
  enable_metrics(core());
  ASSERT_TRUE(load());
  ASSERT_EQ(metrics_once_walked(module_).bundles_size(), 1);
  core().set_setting(kRoot, "metrics", "false");
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::reloadStart));
  PB::Metrics::MetricsMessage::Response after;
  module_.fetchMetrics(&after);
  EXPECT_EQ(after.bundles_size(), 0);
}

// Without a token the walk fails before any connection: the module still
// says so, as proxmox.up 0, and publishes nothing it does not know.
TEST_F(CheckProxmoxModule, MetricsSayTheApiIsNotReadWhenTheWalkFails) {
  enable_metrics(core());
  ASSERT_TRUE(load());
  const PB::Metrics::MetricsMessage::Response response = metrics_once_walked(module_);
  ASSERT_EQ(response.bundles_size(), 1);
  const PB::Metrics::MetricsBundle &proxmox = response.bundles(0);
  EXPECT_EQ(proxmox.key(), "proxmox");
  EXPECT_EQ(proxmox.children_size(), 0);
  ASSERT_EQ(proxmox.value_size(), 1);  // no last_success_age: nothing ever succeeded
  EXPECT_EQ(proxmox.value(0).key(), "up");
  EXPECT_EQ(proxmox.value(0).gauge_value().value(), 0);
}

// A reload replaces the refresher; unloading stops it for good.
TEST_F(CheckProxmoxModule, MetricsSurviveAReloadAndStopOnUnload) {
  enable_metrics(core());
  ASSERT_TRUE(load());
  ASSERT_EQ(metrics_once_walked(module_).bundles_size(), 1);
  core().set_setting(kRoot, "metrics interval", "5");  // below the minimum: clamped, not refused
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::reloadStart));
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::reloadStart));
  ASSERT_EQ(metrics_once_walked(module_).bundles_size(), 1);

  ASSERT_TRUE(module_.unloadModule());
  PB::Metrics::MetricsMessage::Response after;
  module_.fetchMetrics(&after);
  EXPECT_EQ(after.bundles_size(), 0);
}

// [/settings/proxmox/metrics]: a level for the module and one per section.
TEST_F(CheckProxmoxModule, MetricsLevelsDefaultToFullWithEverySectionInheriting) {
  ASSERT_TRUE(load());
  EXPECT_EQ(core().default_for("/settings/proxmox/metrics", "default"), "full");
  for (const char *section : {"cluster", "node", "guest", "storage"}) EXPECT_EQ(core().default_for("/settings/proxmox/metrics", section), "") << section;
}

// Off publishes nothing - not even `up` - while the walk goes on.
TEST_F(CheckProxmoxModule, MetricsOffPublishesNoBundleAndAReloadTurnsThemBackOn) {
  enable_metrics(core());
  core().set_setting("/settings/proxmox/metrics", "default", "off");
  ASSERT_TRUE(load());
  for (int i = 0; i < 20; ++i) {
    PB::Metrics::MetricsMessage::Response response;
    module_.fetchMetrics(&response);
    EXPECT_EQ(response.bundles_size(), 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  core().set_setting("/settings/proxmox/metrics", "default", "summary");
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::reloadStart));
  ASSERT_EQ(metrics_once_walked(module_).bundles_size(), 1);
}

// A level read while `metrics` is off still takes effect once it is on: the
// early return for "off" does not skip it.
TEST_F(CheckProxmoxModule, TheMetricsLevelIsReadEvenWhileMetricsAreOff) {
  core().set_setting("/settings/proxmox/metrics", "default", "off");
  ASSERT_TRUE(load());
  enable_metrics(core());
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::reloadStart));
  PB::Metrics::MetricsMessage::Response response;
  module_.fetchMetrics(&response);
  EXPECT_EQ(response.bundles_size(), 0);
}

// --- the real transport, as far as it goes without a server -------------------

namespace {

void configure_token(nscapi::test_helpers::stub_core &core) {
  // Port 1 on loopback refuses at once: nothing leaves the machine.
  core.set_setting(kRoot, "url", "https://127.0.0.1:1");
  core.set_setting(kRoot, "token id", "nscp@pve!monitoring");
  core.set_setting(kRoot, "token secret", "5f0c3a8e-9d1b-4c7e-a2f6-1b8d0e4c9a77");
  core.set_setting(kRoot, "timeout", "2");
  // The stub core does not expand the ${ca-path} default. Empty loads no CA
  // at all (nothing would verify), which is enough here: it loads anywhere,
  // and port 1 refuses before any certificate is seen.
  core.set_setting(kRoot, "ca", "");
}

nscapi::discovery::request discovery_request(const std::string &probe) {
  PB::Discovery::DiscoveryRequestMessage message;
  auto *p = message.add_payload();
  p->set_command(PB::Discovery::DiscoveryRequestMessage::Request::RUN);
  p->set_probe(probe);
  return nscapi::discovery::request(message.SerializeAsString());
}

std::string discovery_error(const nscapi::discovery::response &response) { return response.to_message("probe").payload(0).result().message(); }

std::size_t count_of(const std::string &haystack, const std::string &needle) {
  std::size_t n = 0;
  for (std::string::size_type at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + needle.size())) ++n;
  return n;
}

}  // namespace

// An unreachable API is the documented UNKNOWN from the real fetcher, not
// only from the test double.
TEST_F(CheckProxmoxModule, TheRealFetcherReportsARefusedConnection) {
  configure_token(core());
  ASSERT_TRUE(load());
  request_type request;
  response_type response;
  module_.check_proxmox(request, &response);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(message_of(response).find("Failed to connect to the Proxmox VE API at 'https://127.0.0.1:1'"), 0u) << message_of(response);
  EXPECT_EQ(message_of(response).find("5f0c3a8e"), std::string::npos);
}

// verify mode = none sends the token unverified: worth a warning, but once
// per endpoint list, not once per check.
TEST_F(CheckProxmoxModule, AnUnverifiedTargetIsWarnedAboutOnce) {
  configure_token(core());
  core().set_setting(kRoot, "verify mode", "none");
  ASSERT_TRUE(load());
  nscapi::test_helpers::stdout_capture out;
  for (int i = 0; i < 3; ++i) {
    request_type request;
    response_type response;
    module_.check_proxmox(request, &response);
    EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN);
  }
  EXPECT_EQ(count_of(out.str(), "without verifying the server certificate"), 1u) << out.str();
  EXPECT_FALSE(out.contains("5f0c3a8e")) << "the warning names the token id, never the secret";
}

// A `ca` that cannot be loaded fails before any request carries the token,
// in the checks, the facts and the probes alike.
TEST_F(CheckProxmoxModule, ACaFileThatCannotBeLoadedFailsEverywhereBeforeAnyRequest) {
  configure_token(core());
  core().set_setting(kRoot, "ca", "/nonexistent/nscp-test/pve-root-ca.pem");
  core().set_setting(std::string(kRoot) + "/facts", "proxmox", "true");
  ASSERT_TRUE(load());
  const std::string expected = "Failed to set up the connection to the Proxmox VE API (https://127.0.0.1:1)";

  request_type request;
  response_type check;
  module_.check_proxmox_vms(request, &check);
  EXPECT_EQ(message_of(check).find(expected), 0u) << message_of(check);

  nscapi::facts::response facts;
  module_.fetchFacts(facts_request("manual"), facts);
  EXPECT_EQ(proxmox_error(facts).find(expected), 0u) << proxmox_error(facts);

  nscapi::discovery::response probe;
  module_.fetchDiscovery(discovery_request("proxmox.storages"), probe);
  EXPECT_EQ(discovery_error(probe).find(expected), 0u) << discovery_error(probe);
}

// The HTTP client keeps the reason a connection could not be set up (the
// OpenSSL error, the file it could not load) out of what() and in a log-only
// detail, which the module logs. That line is redacted like every message:
// here the secret is in the `ca` path the detail names, and must reach
// neither the check's answer nor the log.
TEST_F(CheckProxmoxModule, TheTransportDetailIsLoggedWithoutTheSecret) {
  configure_token(core());
  core().set_setting(kRoot, "ca", "/nonexistent/5f0c3a8e-9d1b-4c7e-a2f6-1b8d0e4c9a77/pve-root-ca.pem");
  ASSERT_TRUE(load());
  nscapi::test_helpers::stdout_capture out;
  request_type request;
  response_type response;
  module_.check_proxmox(request, &response);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(message_of(response).find("5f0c3a8e"), std::string::npos) << message_of(response);
  EXPECT_TRUE(core().has_logged("Failed to load CA /nonexistent/<redacted>/pve-root-ca.pem"));
  EXPECT_FALSE(core().has_logged("5f0c3a8e"));
  EXPECT_FALSE(out.contains("5f0c3a8e")) << out.str();
}

TEST_F(CheckProxmoxModule, ProbesResolveTheTargetLikeTheChecks) {
  ASSERT_TRUE(load());
  nscapi::discovery::response vms;
  module_.fetchDiscovery(discovery_request("proxmox.vms"), vms);
  EXPECT_EQ(discovery_error(vms).find("No API token configured for Proxmox VE"), 0u) << discovery_error(vms);

  // A probe this module does not answer is left alone.
  nscapi::discovery::response other;
  module_.fetchDiscovery(discovery_request("docker.containers"), other);
  EXPECT_EQ(discovery_error(other), "");
  EXPECT_EQ(other.to_message("docker.containers").payload(0).result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
}

// The metrics walk builds the same client as the checks: a `ca` that cannot
// be loaded is a failed walk (up 0), logged once, not a dead refresher.
TEST_F(CheckProxmoxModule, AMetricsWalkWhoseClientCannotBeBuiltIsUpZeroAndLogged) {
  configure_token(core());
  core().set_setting(kRoot, "ca", "/nonexistent/nscp-test/pve-root-ca.pem");
  enable_metrics(core());
  ASSERT_TRUE(load());
  nscapi::test_helpers::stdout_capture out;
  const PB::Metrics::MetricsMessage::Response response = metrics_once_walked(module_);
  ASSERT_EQ(response.bundles_size(), 1);
  ASSERT_GE(response.bundles(0).value_size(), 1);
  EXPECT_EQ(response.bundles(0).value(0).key(), "up");
  EXPECT_EQ(response.bundles(0).value(0).gauge_value().value(), 0);
  // Unloading joins the refresher, so its log line is complete before it is read.
  ASSERT_TRUE(module_.unloadModule());
  EXPECT_TRUE(out.contains("failed to read the Proxmox VE API for the metrics")) << out.str();
  EXPECT_TRUE(out.contains("Failed to set up the connection to the Proxmox VE API (https://127.0.0.1:1)")) << out.str();
  EXPECT_FALSE(out.contains("5f0c3a8e"));
}
