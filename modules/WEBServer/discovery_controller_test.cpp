// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "discovery_controller.hpp"

#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <string>

namespace json = boost::json;

namespace {
std::string listing() {
  PB::Discovery::DiscoveryResponseMessage message;
  PB::Discovery::DiscoveryResponseMessage::Response *payload = message.add_payload();
  PB::Discovery::Probe *probe = payload->add_probes();
  probe->set_name("pdh.counters");
  probe->set_kind("detail");
  probe->set_description("Performance counters");
  probe->set_module("CheckSystem");
  probe->set_instance("CheckSystem");
  return message.SerializeAsString();
}

// A probe answer as the module glue and the core would build it.
std::string answer() {
  nscapi::discovery::response response;
  response.record("\\Processor(_Total)\\% Processor Time").value("object", "Processor").value("counter", "% Processor Time");
  response.record("\\Memory\\Available Bytes").value("object", "Memory").value("counter", "Available Bytes");
  PB::Discovery::DiscoveryResponseMessage message = response.to_message("pdh.counters");
  message.mutable_payload(0)->set_module("CheckSystem");
  return message.SerializeAsString();
}
}  // namespace

TEST(DiscoveryController, ListsEachProbeWithItsModuleAndUrl) {
  const json::value root = json::parse(discovery_controller::render_list(listing(), "/api/v2/discovery"));
  ASSERT_TRUE(root.is_array());
  ASSERT_EQ(root.as_array().size(), 1u);
  const json::object &probe = root.as_array()[0].as_object();
  EXPECT_EQ(probe.at("name").as_string(), "pdh.counters");
  EXPECT_EQ(probe.at("kind").as_string(), "detail");
  EXPECT_EQ(probe.at("module").as_string(), "CheckSystem");
  EXPECT_EQ(probe.at("instance").as_string(), "CheckSystem");
  EXPECT_EQ(probe.at("url").as_string(), "/api/v2/discovery/pdh.counters");
}

TEST(DiscoveryController, AnEmptyEnvelopeIsNoProbesNotAnError) {
  // A core that predates the call answers nothing at all.
  EXPECT_EQ(discovery_controller::render_list("", "/api/v2/discovery"), "[]");
}

TEST(DiscoveryController, RendersRecordsInTheFactsShape) {
  const discovery_controller::run_result result = discovery_controller::render_run(answer(), "pdh.counters");
  ASSERT_EQ(result.code, 200);
  const json::object root = json::parse(result.body).as_object();
  EXPECT_EQ(root.at("probe").as_string(), "pdh.counters");
  EXPECT_EQ(root.at("module").as_string(), "CheckSystem");
  EXPECT_FALSE(root.contains("warning"));
  const json::array &records = root.at("records").as_array();
  ASSERT_EQ(records.size(), 2u);
  EXPECT_EQ(records[0].as_object().at("id").as_string(), "\\Processor(_Total)\\% Processor Time");
  EXPECT_EQ(records[0].as_object().at("object").as_string(), "Processor");
  EXPECT_EQ(records[1].as_object().at("counter").as_string(), "Available Bytes");
}

TEST(DiscoveryController, AnUnknownProbeIsNotFound) {
  nscapi::discovery::response response;
  response.not_found();
  const discovery_controller::run_result result = discovery_controller::render_run(response.serialize("no.such"), "no.such");
  EXPECT_EQ(result.code, 404);
  EXPECT_NE(result.body.find("no.such"), std::string::npos);
}

TEST(DiscoveryController, AFailedProbeIsAServerErrorWithItsReason) {
  nscapi::discovery::response response;
  response.failed("Probe failed: access denied");
  const discovery_controller::run_result result = discovery_controller::render_run(response.serialize("pdh.counters"), "pdh.counters");
  EXPECT_EQ(result.code, 500);
  EXPECT_EQ(result.body, "Probe failed: access denied");
}

TEST(DiscoveryController, ABusyProbeIsTooManyRequests) {
  PB::Discovery::DiscoveryResponseMessage message;
  PB::Discovery::DiscoveryResponseMessage::Response *payload = message.add_payload();
  payload->set_found(true);
  payload->set_busy(true);
  payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
  payload->mutable_result()->set_message("The probe pdh.counters is already running");
  const discovery_controller::run_result result = discovery_controller::render_run(message.SerializeAsString(), "pdh.counters");
  EXPECT_EQ(result.code, 429);
}

TEST(DiscoveryController, ARecordWithoutAnIdIsReportedBesideTheRest) {
  nscapi::discovery::response response;
  response.record("ok").value("name", "kept");
  response.record("");
  const discovery_controller::run_result result = discovery_controller::render_run(response.serialize("x.y"), "x.y");
  ASSERT_EQ(result.code, 200);
  const json::object root = json::parse(result.body).as_object();
  EXPECT_TRUE(root.contains("warning"));
  EXPECT_EQ(root.at("records").as_array().size(), 2u);
}

TEST(DiscoveryHelper, AnEmptyRequestIsAListAndRunsNothing) {
  const nscapi::discovery::request request("");
  EXPECT_TRUE(request.is_list());
  EXPECT_TRUE(request.probe().empty());
}

TEST(DiscoveryController, SeveralModulesAnsweringIsAConflictListingThem) {
  PB::Discovery::DiscoveryResponseMessage message;
  PB::Discovery::DiscoveryResponseMessage::Response *payload = message.add_payload();
  payload->set_found(true);
  payload->set_ambiguous(true);
  payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
  payload->mutable_result()->set_message("Several modules answer the probe mssql.databases (CheckMSSQL, reporting): name the one to ask");
  for (const char *instance : {"CheckMSSQL", "reporting"}) {
    PB::Discovery::Probe *p = payload->add_probes();
    p->set_name("mssql.databases");
    p->set_module("CheckMSSQL");
    p->set_instance(instance);
  }
  const discovery_controller::run_result result = discovery_controller::render_run(message.SerializeAsString(), "mssql.databases");
  ASSERT_EQ(result.code, 409);
  const json::object root = json::parse(result.body).as_object();
  const json::array &candidates = root.at("candidates").as_array();
  ASSERT_EQ(candidates.size(), 2u);
  EXPECT_EQ(candidates[1].as_object().at("instance").as_string(), "reporting");
  EXPECT_EQ(candidates[1].as_object().at("module").as_string(), "CheckMSSQL");
}

TEST(DiscoveryController, AnAnswerNamesTheInstanceThatGaveIt) {
  nscapi::discovery::response response;
  response.record("db1");
  PB::Discovery::DiscoveryResponseMessage message = response.to_message("mssql.databases");
  message.mutable_payload(0)->set_module("CheckMSSQL");
  message.mutable_payload(0)->set_instance("reporting");
  const discovery_controller::run_result result = discovery_controller::render_run(message.SerializeAsString(), "mssql.databases");
  ASSERT_EQ(result.code, 200);
  EXPECT_EQ(json::parse(result.body).as_object().at("instance").as_string(), "reporting");
}

TEST(DiscoveryController, RendersRecommendationsWithTheirNotes) {
  discovery_recommender::recommendation r;
  r.module = "CheckMySQL";
  r.commands = {"check_mysql"};
  r.evidence = "MySQL is installed (mysql-server-8.0).";
  const json::object root =
      json::parse(discovery_controller::render_recommendations({r}, {"host.services: systemd is not running"})).as_object();
  const json::array &list = root.at("recommendations").as_array();
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].as_object().at("module").as_string(), "CheckMySQL");
  EXPECT_FALSE(list[0].as_object().at("loaded").as_bool());
  EXPECT_EQ(list[0].as_object().at("commands").as_array()[0].as_string(), "check_mysql");
  EXPECT_EQ(list[0].as_object().at("evidence").as_string(), "MySQL is installed (mysql-server-8.0).");
  EXPECT_FALSE(list[0].as_object().at("baseline").as_bool());
  EXPECT_EQ(root.at("notes").as_array()[0].as_string(), "host.services: systemd is not running");
}

TEST(DiscoveryController, ReadsServiceStatesAndPackageNamesFromThePresenceProbes) {
  nscapi::discovery::response services;
  services.record("docker").value("state", "running");
  services.record("mysql").value("state", "stopped");
  nscapi::discovery::response software;
  software.record("mariadb-server-10.11").value("version", "10.11");
  discovery_recommender::observed host;
  std::vector<std::string> notes;
  discovery_controller::observe("host.services", services.serialize("host.services"), host, notes);
  discovery_controller::observe("host.software", software.serialize("host.software"), host, notes);
  EXPECT_TRUE(notes.empty());
  EXPECT_EQ(host.services.at("docker"), "running");
  EXPECT_EQ(host.services.at("mysql"), "stopped");
  EXPECT_EQ(host.software.count("mariadb-server-10.11"), 1u);
}

TEST(DiscoveryController, AProbeThatCannotBeAskedIsANote) {
  nscapi::discovery::response failed;
  failed.failed("systemd is not running");
  discovery_recommender::observed host;
  std::vector<std::string> notes;
  discovery_controller::observe("host.services", failed.serialize("host.services"), host, notes);
  discovery_controller::observe("host.software", "", host, notes);
  ASSERT_EQ(notes.size(), 2u);
  EXPECT_EQ(notes[0], "host.services: systemd is not running");
  EXPECT_EQ(notes[1], "host.software: discovery is not available in this agent");
  EXPECT_TRUE(host.services.empty());
}
