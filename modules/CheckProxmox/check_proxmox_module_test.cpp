// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Unit tests for the CheckProxmox module class: the settings it registers
// and that every dispatch method resolves the target from those settings -
// shown with configurations the resolver refuses before any connection is
// made. The check logic itself is covered by check_proxmox_test through an
// injected fetcher; no test here reaches an API.

#include <gtest/gtest.h>

#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/protobuf/facts.hpp>
#include <nscapi/test_helpers.hpp>
#include <string>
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
