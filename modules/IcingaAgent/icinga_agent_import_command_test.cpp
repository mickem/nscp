// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Tests for `nscp icinga-agent import` where the outcome depends on the host:
// stopping the Icinga 2 agent, which tests/icinga-agent-import.test.ts cannot
// do to the machine it runs on. The service manager is replaced by the stub
// below; the rest is the real command against the stub core.

#include "icinga_agent_import_command.hpp"

#include <gtest/gtest.h>

#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/test_helpers.hpp>
#include <stdexcept>
#include <string>
#include <vector>

#include "icinga_agent_pki_test_support.hpp"
#include "icinga_agent_service.hpp"

nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

using namespace icinga_agent::test_support;
namespace fs = boost::filesystem;

namespace {
int service_stops = 0;
std::string service_failure;
}  // namespace

// In place of icinga_agent_service.cpp: a test must not stop a service.
std::string icinga_agent::stop_icinga_service() {
  ++service_stops;
  if (!service_failure.empty()) throw std::runtime_error(service_failure);
  return "The icinga2 service is stopped and disabled.";
}

namespace {

const char *const kAgent = "agent.example.com";

class IcingaAgentImportCommand : public ::testing::Test {
 protected:
  nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }

  void SetUp() override {
    core().reset();
    core().set_path("${data-path}", scratch_.path().string());
    service_stops = 0;
    service_failure.clear();

    static const test_ca ca("Icinga CA");
    static const signed_identity agent = ca.issue(kAgent);
    const fs::path certificates = icinga_ / "var" / "lib" / "icinga2" / "certs";
    const fs::path config = icinga_ / "etc" / "icinga2";
    fs::create_directories(certificates);
    fs::create_directories(config);
    write_file(certificates / (std::string(kAgent) + ".crt"), agent.cert_pem);
    write_file(certificates / (std::string(kAgent) + ".key"), agent.key_pem);
    write_file(certificates / "ca.crt", ca.cert_pem());
    write_file(config / "constants.conf", "const NodeName = \"agent.example.com\"\n");
    write_file(config / "zones.conf",
               "object Endpoint \"master.example.com\" { host = \"192.0.2.10\" }\n"
               "object Zone \"master\" { endpoints = [ \"master.example.com\" ] }\n"
               "object Endpoint NodeName { }\n"
               "object Zone ZoneName { endpoints = [ NodeName ]; parent = \"master\" }\n");
  }
  void TearDown() override { core().reset(); }

  PB::Commands::ExecuteResponseMessage::Response import(const std::vector<std::string> &options) {
    PB::Commands::ExecuteRequestMessage::Request request;
    request.set_command("import");
    request.add_arguments("import");
    request.add_arguments("--from");
    request.add_arguments(icinga_.string());
    for (const std::string &option : options) request.add_arguments(option);
    PB::Commands::ExecuteResponseMessage::Response response;
    EXPECT_TRUE(icinga_agent::run_import_command(nscapi::plugin_singleton->get_core(), 42, target_.string(), request, &response));
    return response;
  }

  bool imported() const { return fs::exists(target_ / (std::string(kAgent) + ".key")); }

  scratch_folder scratch_;
  fs::path icinga_ = scratch_.path() / "icinga";
  fs::path target_ = scratch_.path() / "security" / "icinga";
};

bool contains(const PB::Commands::ExecuteResponseMessage::Response &response, const std::string &needle) {
  return response.message().find(needle) != std::string::npos;
}

}  // namespace

TEST_F(IcingaAgentImportCommand, WithoutStopIcingaTheServiceIsLeftToTheOperator) {
  const auto response = import({});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << response.message();
  EXPECT_TRUE(imported());
  EXPECT_EQ(service_stops, 0);
  EXPECT_TRUE(contains(response, "Next: stop the Icinga 2 agent, then restart NSClient++.")) << response.message();
  EXPECT_EQ(core().updated_value("parent host"), "192.0.2.10");
  EXPECT_EQ(core().updated_value("parent port"), "5665");
  EXPECT_EQ(core().updated_value("trust on first use"), "false");
}

TEST_F(IcingaAgentImportCommand, StopIcingaStopsTheServiceOnceTheIdentityIsInPlace) {
  const auto response = import({"--stop-icinga"});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << response.message();
  EXPECT_TRUE(imported());
  EXPECT_EQ(service_stops, 1);
  EXPECT_TRUE(contains(response, "The icinga2 service is stopped and disabled.")) << response.message();
  EXPECT_TRUE(contains(response, "Next: restart NSClient++.")) << response.message();
}

TEST_F(IcingaAgentImportCommand, AServiceThatWouldNotStopIsAFailureThatStillSaysImported) {
  service_failure = "There is no icinga2 service on this host";
  const auto response = import({"--stop-icinga"});
  // Not a success - two agents would connect as one endpoint - but the
  // identity is in place, and a message reading "Not imported" would be wrong.
  EXPECT_NE(response.result(), PB::Common::ResultCode::OK);
  EXPECT_TRUE(imported());
  EXPECT_TRUE(core().was_updated("parent host"));
  EXPECT_TRUE(contains(response, "The import is complete, but the Icinga 2 agent was not stopped: " + service_failure)) << response.message();
}

TEST_F(IcingaAgentImportCommand, ADryRunNeitherWritesNorStopsAnything) {
  const auto response = import({"--stop-icinga", "--dry-run"});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << response.message();
  EXPECT_TRUE(contains(response, "Would stop and disable the icinga2 service.")) << response.message();
  EXPECT_FALSE(fs::exists(target_));
  EXPECT_EQ(service_stops, 0);
  EXPECT_TRUE(core().updated_settings().empty());
}

TEST_F(IcingaAgentImportCommand, ARefusedImportDoesNotStopTheService) {
  fs::remove(icinga_ / "var" / "lib" / "icinga2" / "certs" / "ca.crt");
  const auto response = import({"--stop-icinga"});
  EXPECT_NE(response.result(), PB::Common::ResultCode::OK);
  EXPECT_TRUE(contains(response, "Cannot read the Icinga CA at ")) << response.message();
  EXPECT_FALSE(imported());
  EXPECT_EQ(service_stops, 0) << "the host would be left without any agent";
}
