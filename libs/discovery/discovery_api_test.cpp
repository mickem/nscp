// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <discovery/discovery_api.hpp>
#include <map>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <nscapi/protobuf/registry.hpp>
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

TEST(DiscoveryApi, ListsEachProbeWithItsModuleAndUrl) {
  const json::value root = json::parse(discovery_api::list_to_json(listing(), "/api/v2/discovery"));
  ASSERT_TRUE(root.is_array());
  ASSERT_EQ(root.as_array().size(), 1u);
  const json::object &probe = root.as_array()[0].as_object();
  EXPECT_EQ(probe.at("name").as_string(), "pdh.counters");
  EXPECT_EQ(probe.at("kind").as_string(), "detail");
  EXPECT_EQ(probe.at("module").as_string(), "CheckSystem");
  EXPECT_EQ(probe.at("instance").as_string(), "CheckSystem");
  EXPECT_EQ(probe.at("url").as_string(), "/api/v2/discovery/pdh.counters");
}

TEST(DiscoveryApi, AnEmptyEnvelopeIsNoProbesNotAnError) {
  // A core that predates the call answers nothing at all.
  EXPECT_EQ(discovery_api::list_to_json("", "/api/v2/discovery"), "[]");
}

TEST(DiscoveryApi, RendersRecordsInTheFactsShape) {
  const discovery_api::run_result result = discovery_api::run_to_json(answer(), "pdh.counters");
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

TEST(DiscoveryApi, AnUnknownProbeIsNotFound) {
  nscapi::discovery::response response;
  response.not_found();
  const discovery_api::run_result result = discovery_api::run_to_json(response.serialize("no.such"), "no.such");
  EXPECT_EQ(result.code, 404);
  EXPECT_NE(result.body.find("no.such"), std::string::npos);
}

TEST(DiscoveryApi, AFailedProbeIsAServerErrorWithItsReason) {
  nscapi::discovery::response response;
  response.failed("Probe failed: access denied");
  const discovery_api::run_result result = discovery_api::run_to_json(response.serialize("pdh.counters"), "pdh.counters");
  EXPECT_EQ(result.code, 500);
  EXPECT_EQ(result.body, "Probe failed: access denied");
}

TEST(DiscoveryApi, ABusyProbeIsTooManyRequests) {
  PB::Discovery::DiscoveryResponseMessage message;
  PB::Discovery::DiscoveryResponseMessage::Response *payload = message.add_payload();
  payload->set_found(true);
  payload->set_busy(true);
  payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
  payload->mutable_result()->set_message("The probe pdh.counters is already running");
  const discovery_api::run_result result = discovery_api::run_to_json(message.SerializeAsString(), "pdh.counters");
  EXPECT_EQ(result.code, 429);
}

TEST(DiscoveryApi, ARecordWithoutAnIdIsReportedBesideTheRest) {
  nscapi::discovery::response response;
  response.record("ok").value("name", "kept");
  response.record("");
  const discovery_api::run_result result = discovery_api::run_to_json(response.serialize("x.y"), "x.y");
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

TEST(DiscoveryApi, SeveralModulesAnsweringIsAConflictListingThem) {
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
  const discovery_api::run_result result = discovery_api::run_to_json(message.SerializeAsString(), "mssql.databases");
  ASSERT_EQ(result.code, 409);
  const json::object root = json::parse(result.body).as_object();
  const json::array &candidates = root.at("candidates").as_array();
  ASSERT_EQ(candidates.size(), 2u);
  EXPECT_EQ(candidates[1].as_object().at("instance").as_string(), "reporting");
  EXPECT_EQ(candidates[1].as_object().at("module").as_string(), "CheckMSSQL");
}

TEST(DiscoveryApi, AnAnswerNamesTheInstanceThatGaveIt) {
  nscapi::discovery::response response;
  response.record("db1");
  PB::Discovery::DiscoveryResponseMessage message = response.to_message("mssql.databases");
  message.mutable_payload(0)->set_module("CheckMSSQL");
  message.mutable_payload(0)->set_instance("reporting");
  const discovery_api::run_result result = discovery_api::run_to_json(message.SerializeAsString(), "mssql.databases");
  ASSERT_EQ(result.code, 200);
  EXPECT_EQ(json::parse(result.body).as_object().at("instance").as_string(), "reporting");
}

TEST(DiscoveryApi, RendersRecommendationsWithTheirNotes) {
  discovery_recommender::recommendation r;
  r.module = "CheckMySQL";
  r.commands = {"check_mysql"};
  r.evidence = "MySQL is installed (mysql-server-8.0).";
  r.enabled = true;
  discovery_api::suggestions all;
  all.found = {r};
  all.notes = {"host.services: systemd is not running"};
  const json::object root = json::parse(discovery_api::to_json(all)).as_object();
  const json::array &list = root.at("recommendations").as_array();
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].as_object().at("module").as_string(), "CheckMySQL");
  EXPECT_FALSE(list[0].as_object().at("loaded").as_bool());
  EXPECT_TRUE(list[0].as_object().at("enabled").as_bool());
  EXPECT_EQ(list[0].as_object().at("commands").as_array()[0].as_string(), "check_mysql");
  EXPECT_EQ(list[0].as_object().at("evidence").as_string(), "MySQL is installed (mysql-server-8.0).");
  EXPECT_FALSE(list[0].as_object().at("baseline").as_bool());
  EXPECT_EQ(root.at("notes").as_array()[0].as_string(), "host.services: systemd is not running");
}

TEST(DiscoveryApi, ReadsServiceStatesAndPackageNamesFromThePresenceProbes) {
  nscapi::discovery::response services;
  services.record("docker").value("state", "running");
  services.record("mysql").value("state", "stopped");
  nscapi::discovery::response software;
  software.record("mariadb-server-10.11").value("version", "10.11");
  discovery_recommender::observed host;
  std::vector<std::string> notes;
  discovery_api::observe("host.services", services.serialize("host.services"), host, notes);
  discovery_api::observe("host.software", software.serialize("host.software"), host, notes);
  EXPECT_TRUE(notes.empty());
  EXPECT_EQ(host.services.at("docker"), "running");
  EXPECT_EQ(host.services.at("mysql"), "stopped");
  EXPECT_EQ(host.software.count("mariadb-server-10.11"), 1u);
}

TEST(DiscoveryApi, AProbeThatCannotBeAskedIsANote) {
  nscapi::discovery::response failed;
  failed.failed("systemd is not running");
  discovery_recommender::observed host;
  std::vector<std::string> notes;
  discovery_api::observe("host.services", failed.serialize("host.services"), host, notes);
  discovery_api::observe("host.software", "", host, notes);
  ASSERT_EQ(notes.size(), 2u);
  EXPECT_EQ(notes[0], "host.services: systemd is not running");
  EXPECT_EQ(notes[1], "host.software: discovery is not available in this agent");
  EXPECT_TRUE(host.services.empty());
}

TEST(DiscoveryApi, ANoteDoesNotCarryTheTrailingNewlinesOfAToolsError) {
  nscapi::discovery::response failed;
  failed.failed("Probe failed: Failed to connect to bus: Host is down\n\n");
  discovery_recommender::observed host;
  std::vector<std::string> notes;
  discovery_api::observe("host.services", failed.serialize("host.services"), host, notes);
  ASSERT_EQ(notes.size(), 1u);
  EXPECT_EQ(notes[0], "host.services: Probe failed: Failed to connect to bus: Host is down");
}

TEST(DiscoveryApi, AListWithoutABaseHasNoUrls) {
  // The command line has no URL to offer.
  const json::value root = json::parse(discovery_api::list_to_json(listing(), ""));
  EXPECT_FALSE(root.as_array()[0].as_object().contains("url"));
}

namespace {
// An agent that answers the two presence probes and a module list, the way
// the core would: `modules` is name -> {loaded, enabled}.
struct fake_agent {
  std::map<std::string, std::string> probes;
  std::map<std::string, std::pair<bool, bool> > modules;
  std::vector<std::string> asked;

  discovery_api::agent get() {
    discovery_api::agent a;
    a.list = [] { return std::string(); };
    a.run = [this](const std::string &probe, const std::string &) {
      asked.push_back(probe);
      const auto it = probes.find(probe);
      if (it != probes.end()) return it->second;
      // As the core refuses a probe no loaded module answers.
      PB::Discovery::DiscoveryResponseMessage none;
      PB::Discovery::DiscoveryResponseMessage::Response *payload = none.add_payload();
      payload->set_probe(probe);
      payload->set_found(false);
      payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
      payload->mutable_result()->set_message("No loaded module answers the probe " + probe);
      return none.SerializeAsString();
    };
    a.registry = [this](const std::string &) {
      PB::Registry::RegistryResponseMessage message;
      PB::Registry::RegistryResponseMessage::Response *payload = message.add_payload();
      for (const auto &m : modules) {
        PB::Registry::RegistryResponseMessage::Response::Inventory *i = payload->add_inventory();
        i->set_name(m.first);
        PB::Common::KeyValue *kvp = i->mutable_info()->add_metadata();
        kvp->set_key("loaded");
        kvp->set_value(m.second.first ? "true" : "false");
        kvp = i->mutable_info()->add_metadata();
        kvp->set_key("enabled");
        kvp->set_value(m.second.second ? "true" : "false");
      }
      return message.SerializeAsString();
    };
    return a;
  }
};

const discovery_recommender::recommendation *find(const discovery_api::suggestions &all, const std::string &module) {
  for (const discovery_recommender::recommendation &r : all.found) {
    if (r.module == module) return &r;
  }
  return nullptr;
}
}  // namespace

TEST(DiscoveryApi, SuggestsFromTheProbesAndTheModuleList) {
  fake_agent host;
  nscapi::discovery::response services;
  services.record("docker").value("state", "running");
  host.probes["host.services"] = services.serialize("host.services");
  nscapi::discovery::response software;
  host.probes["host.software"] = software.serialize("host.software");
  // CheckSystem is loaded for this run but not enabled; CheckDisk is both.
  host.modules = {{"CheckDocker", {false, false}}, {"CheckSystem", {true, false}}, {"CheckDisk", {true, true}}};

  const discovery_api::suggestions all = discovery_api::suggest(host.get());
  EXPECT_TRUE(all.notes.empty());
  EXPECT_EQ(host.asked, (std::vector<std::string>{"host.services", "host.software"}));
  const discovery_recommender::recommendation *docker = find(all, "CheckDocker");
  ASSERT_NE(docker, nullptr);
  EXPECT_FALSE(docker->loaded);
  EXPECT_FALSE(docker->enabled);
  EXPECT_FALSE(docker->baseline);
  const discovery_recommender::recommendation *system = find(all, "CheckSystem");
  ASSERT_NE(system, nullptr);
  EXPECT_TRUE(system->loaded);
  EXPECT_FALSE(system->enabled);
  const discovery_recommender::recommendation *disk = find(all, "CheckDisk");
  ASSERT_NE(disk, nullptr);
  EXPECT_TRUE(disk->enabled);
  // Not in the module list: this installation cannot load it.
  EXPECT_EQ(find(all, "CheckEventLog"), nullptr);
}

TEST(DiscoveryApi, WithoutTheSystemModuleOnlyTheBaselineIsSuggestedAndTheNotesSayWhy) {
  fake_agent host;
  host.modules = {{"CheckSystem", {false, false}}, {"CheckDocker", {false, false}}};
  const discovery_api::suggestions all = discovery_api::suggest(host.get());
  ASSERT_EQ(all.notes.size(), 2u);
  EXPECT_EQ(all.notes[0], "host.services: No loaded module answers the probe host.services");
  ASSERT_EQ(all.found.size(), 1u);
  EXPECT_EQ(all.found[0].module, "CheckSystem");
  EXPECT_TRUE(all.found[0].baseline);
}

TEST(DiscoveryApi, WaitsForAProbeThatIsBusy) {
  fake_agent host;
  host.modules = {{"CheckDocker", {false, false}}};
  nscapi::discovery::response services;
  services.record("docker").value("state", "running");
  const std::string answer = services.serialize("host.services");
  PB::Discovery::DiscoveryResponseMessage busy;
  busy.add_payload()->set_found(true);
  busy.mutable_payload(0)->set_busy(true);
  busy.mutable_payload(0)->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
  int calls = 0;
  discovery_api::agent agent = host.get();
  agent.run = [&](const std::string &probe, const std::string &) {
    if (probe != "host.services") return std::string();
    return ++calls == 1 ? busy.SerializeAsString() : answer;
  };
  const discovery_api::suggestions all = discovery_api::suggest(agent);
  EXPECT_EQ(calls, 2);
  EXPECT_NE(find(all, "CheckDocker"), nullptr);
}

TEST(DiscoveryApi, TextSaysWhatWasFoundWhatEveryHostWantsAndWhatIsEnabled) {
  discovery_api::suggestions all;
  discovery_recommender::recommendation docker;
  docker.module = "CheckDocker";
  docker.commands = {"check_docker", "check_docker_info"};
  docker.evidence = "The Docker service is running (service docker).";
  discovery_recommender::recommendation system;
  system.module = "CheckSystem";
  system.evidence = "Worth watching on every host.";
  system.baseline = true;
  system.loaded = true;
  discovery_recommender::recommendation disk = system;
  disk.module = "CheckDisk";
  disk.enabled = true;
  all.found = {docker, system, disk};
  all.notes = {"host.software: the probe failed"};
  EXPECT_EQ(discovery_api::to_text(all),
            "Found on this host:\n"
            "  CheckDocker (not enabled)\n"
            "    The Docker service is running (service docker).\n"
            "    Checks: check_docker, check_docker_info\n"
            "For every host:\n"
            "  CheckSystem (loaded, not enabled)\n"
            "    Worth watching on every host.\n"
            "  CheckDisk (enabled)\n"
            "    Worth watching on every host.\n"
            "Some of the host could not be looked at, so a suggestion may be missing:\n"
            "  host.software: the probe failed");
}

TEST(DiscoveryApi, TextSaysSoWhenNothingWasFound) {
  EXPECT_EQ(discovery_api::to_text(discovery_api::suggestions()), "Found on this host:\n  Nothing on this host that a module is suggested for.");
}
