// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <discovery/check_suggestions.hpp>
#include <map>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <nscapi/protobuf/registry.hpp>
#include <string>
#include <vector>

namespace json = boost::json;
namespace da = discovery_api;

namespace {
std::string probe_answer(const nscapi::discovery::response &response, const std::string &probe) { return response.serialize(probe); }

discovery_checks::check check(const std::string &id, const std::string &module, const std::string &command, const std::string &arguments = "",
                              const std::string &tier = "recommended") {
  discovery_checks::check p;
  p.id = id;
  p.module = module;
  p.command = command;
  p.arguments = arguments;
  p.tier = tier;
  p.interval = "5m";
  p.why = "Because " + id + ".";
  return p;
}
}  // namespace

namespace {
// An agent whose probes answer what is put in `answers`; anything else is a
// probe no loaded module answers. Every module is available.
struct probe_agent {
  std::map<std::string, std::string> answers;
  std::vector<std::string> asked;

  discovery_api::agent get() {
    discovery_api::agent a;
    a.list = [] { return std::string(); };
    a.run = [this](const std::string &probe, const std::string &) {
      asked.push_back(probe);
      const auto it = answers.find(probe);
      if (it != answers.end()) return it->second;
      PB::Discovery::DiscoveryResponseMessage none;
      PB::Discovery::DiscoveryResponseMessage::Response *payload = none.add_payload();
      payload->set_probe(probe);
      payload->set_found(false);
      payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
      payload->mutable_result()->set_message("No loaded module answers the probe " + probe);
      return none.SerializeAsString();
    };
    a.registry = [](const std::string &) {
      PB::Registry::RegistryResponseMessage message;
      PB::Registry::RegistryResponseMessage::Response *payload = message.add_payload();
      for (const char *module : {"CheckSystem", "CheckDisk", "CheckMSSQL", "CheckTaskSched", "CheckEventLog"}) {
        payload->add_inventory()->set_name(module);
      }
      return message.SerializeAsString();
    };
    return a;
  }
};

const discovery_checks::check *proposed(const da::check_suggestions &all, const std::string &id) {
  for (const discovery_checks::check &p : all.found) {
    if (p.id == id) return &p;
  }
  return nullptr;
}
}  // namespace

TEST(CheckSuggestions, TheFactsTheProbesReportBecomeTheChecks) {
  probe_agent host;
  nscapi::discovery::response services;
  services.record("MSSQLSERVER").value("display_name", "SQL Server (MSSQLSERVER)").value("start_type", "auto").value("state", "running");
  services.record("Themes").value("start_type", "auto").value("state", "running");
  host.answers["host.services"] = probe_answer(services, "host.services");
  host.answers["host.software"] = probe_answer(nscapi::discovery::response(), "host.software");
  nscapi::discovery::response volumes;
  volumes.record("C:\\").value("filesystem", "NTFS").value("type", "fixed").value("size_bytes", 107374182400ll);
  host.answers["host.volumes"] = probe_answer(volumes, "host.volumes");
  nscapi::discovery::response tasks;
  tasks.record("\\Backup\\Nightly").value("name", "Nightly").value("enabled", true).value("hidden", false);
  tasks.record("\\Old").value("name", "Old").value("enabled", false);
  host.answers["host.tasks"] = probe_answer(tasks, "host.tasks");

  const da::check_suggestions all = da::suggest_checks(host.get());
  EXPECT_TRUE(all.notes.empty());
  EXPECT_EQ(host.asked, (std::vector<std::string>{"host.services", "host.software", "host.volumes", "host.tasks"}));

  const discovery_checks::check *service = proposed(all, "service_mssqlserver");
  ASSERT_NE(service, nullptr);
  EXPECT_EQ(service->command_line(), "check_service service=MSSQLSERVER");
  EXPECT_EQ(service->tier, "recommended");
  // A service of nothing the rules know is not proposed.
  EXPECT_EQ(proposed(all, "service_themes"), nullptr);

  const discovery_checks::check *disk = proposed(all, "disk_c");
  ASSERT_NE(disk, nullptr);
  EXPECT_EQ(disk->why, "Fixed volume C: (NTFS, 100 GB): free space.");

  EXPECT_NE(proposed(all, "mssql_backup"), nullptr);
  EXPECT_NE(proposed(all, "task_nightly"), nullptr);
  EXPECT_EQ(proposed(all, "task_old"), nullptr);
  EXPECT_NE(proposed(all, "events_sql_server"), nullptr);

  // What every host is offered is there, apart, and not for the taking.
  const discovery_checks::check *cpu = proposed(all, "cpu");
  ASSERT_NE(cpu, nullptr);
  EXPECT_TRUE(cpu->baseline);
}

TEST(CheckSuggestions, AFailedProbeAndAnUnansweredSystemProbeAreNotes) {
  probe_agent host;
  nscapi::discovery::response failed;
  failed.failed("no volumes could be read\n");
  host.answers["host.volumes"] = probe_answer(failed, "host.volumes");
  const da::check_suggestions all = da::suggest_checks(host.get());
  // The system module answers host.services and host.software on every
  // platform: nobody answering means it is not loaded, and that is said, as
  // `--suggest` says it. host.tasks has no module on some platforms and is
  // simply no facts.
  ASSERT_EQ(all.notes.size(), 3u);
  EXPECT_EQ(all.notes[0], "host.services: No loaded module answers the probe host.services");
  EXPECT_EQ(all.notes[1], "host.software: No loaded module answers the probe host.software");
  EXPECT_EQ(all.notes[2], "host.volumes: no volumes could be read");
  for (const discovery_checks::check &p : all.found) EXPECT_TRUE(p.baseline) << p.id;
}

TEST(CheckSuggestions, ReadingRecordsKeepsTextNumbersAndFlags) {
  probe_agent host;
  nscapi::discovery::response volumes;
  volumes.record("/").value("type", "fixed").value("size_bytes", 42ll).value("label", "");
  host.answers["host.volumes"] = probe_answer(volumes, "host.volumes");
  std::vector<std::string> notes;
  const std::vector<std::map<std::string, std::string>> records = da::read_records(host.get(), "host.volumes", notes);
  ASSERT_EQ(records.size(), 1u);
  EXPECT_EQ(records[0].at("id"), "/");
  EXPECT_EQ(records[0].at("size_bytes"), "42");
  EXPECT_EQ(records[0].count("label"), 0u);
  EXPECT_TRUE(da::read_records(host.get(), "host.tasks", notes).empty());
  EXPECT_TRUE(notes.empty());
}

TEST(CheckSuggestions, TextSaysWhatWasFoundApartFromWhatEveryHostIsOffered) {
  da::check_suggestions all;
  discovery_checks::check every = check("cpu", "CheckSystem", "check_cpu", "", "optional");
  every.baseline = true;
  all.found = {check("disk_c", "CheckDisk", "check_drivesize", "drive=C:"), every};
  const std::string text = da::to_text(all);
  EXPECT_EQ(text,
            "Found on this host:\n  disk_c (recommended): check_drivesize drive=C:\n    Because disk_c.\n"
            "For every host:\n  cpu: check_cpu\n    Because cpu.");
  const json::array checks = json::parse(da::to_json(all)).as_object().at("checks").as_array();
  ASSERT_EQ(checks.size(), 2u);
  EXPECT_FALSE(checks[0].as_object().at("baseline").as_bool());
  EXPECT_TRUE(checks[1].as_object().at("baseline").as_bool());

  all.found = {every};
  EXPECT_NE(da::to_text(all).find("Found on this host:\n  Nothing on this host that a check is proposed for."), std::string::npos);
}
