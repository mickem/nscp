// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <client/discovery_renderer.hpp>
#include <string>

namespace {
PB::Discovery::DiscoveryResponseMessage::Response *payload_of(PB::Discovery::DiscoveryResponseMessage &message) { return message.add_payload(); }

void add_record(PB::Facts::List *list, const std::string &id, const std::string &object) {
  PB::Facts::Object *record = list->add_values()->mutable_object_value();
  PB::Facts::Field *f = record->add_fields();
  f->set_key("id");
  f->mutable_value()->set_string_value(id);
  f = record->add_fields();
  f->set_key("object");
  f->mutable_value()->set_string_value(object);
}
}  // namespace

TEST(DiscoveryRenderer, ListsProbesWithKindAndModule) {
  PB::Discovery::DiscoveryResponseMessage message;
  PB::Discovery::Probe *probe = payload_of(message)->add_probes();
  probe->set_name("pdh.counters");
  probe->set_kind("detail");
  probe->set_module("CheckSystem");
  probe->set_description("Performance counters on this host");
  const std::string out = client::render_discovery_list(message.SerializeAsString());
  EXPECT_NE(out.find("pdh.counters (detail, CheckSystem): Performance counters on this host"), std::string::npos) << out;
}

TEST(DiscoveryRenderer, SaysSoWhenNothingAnswers) {
  PB::Discovery::DiscoveryResponseMessage message;
  payload_of(message);
  EXPECT_EQ(client::render_discovery_list(message.SerializeAsString()), "No loaded module answers any discovery probe.");
  EXPECT_EQ(client::render_discovery_list(""), "Discovery is not available in this agent.");
}

TEST(DiscoveryRenderer, RendersRecordsIdFirst) {
  PB::Discovery::DiscoveryResponseMessage message;
  PB::Discovery::DiscoveryResponseMessage::Response *payload = payload_of(message);
  payload->set_found(true);
  payload->set_probe("pdh.counters");
  payload->set_module("CheckSystem");
  add_record(payload->mutable_records(), "\\Memory\\Available Bytes", "Memory");
  const std::string out = client::render_discovery_run(message.SerializeAsString(), "pdh.counters");
  EXPECT_NE(out.find("Probe: pdh.counters (CheckSystem)"), std::string::npos) << out;
  EXPECT_NE(out.find("Records: 1"), std::string::npos) << out;
  EXPECT_NE(out.find("- \\Memory\\Available Bytes"), std::string::npos) << out;
  EXPECT_NE(out.find("object: Memory"), std::string::npos) << out;
}

TEST(DiscoveryRenderer, AnUnknownProbePointsAtTheList) {
  PB::Discovery::DiscoveryResponseMessage message;
  payload_of(message)->set_found(false);
  EXPECT_EQ(client::render_discovery_run(message.SerializeAsString(), "no.such"), "No loaded module answers the probe no.such (see: discover)");
}

TEST(DiscoveryRenderer, AFailedProbeSaysWhy) {
  PB::Discovery::DiscoveryResponseMessage message;
  PB::Discovery::DiscoveryResponseMessage::Response *payload = payload_of(message);
  payload->set_found(true);
  payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
  payload->mutable_result()->set_message("access denied");
  EXPECT_EQ(client::render_discovery_run(message.SerializeAsString(), "pdh.counters"), "Probe pdh.counters failed: access denied");
}

TEST(DiscoveryRenderer, NamesTheAliasWhenAModuleIsLoadedUnderOne) {
  PB::Discovery::DiscoveryResponseMessage message;
  PB::Discovery::Probe *probe = payload_of(message)->add_probes();
  probe->set_name("mssql.databases");
  probe->set_kind("detail");
  probe->set_module("CheckMSSQL");
  probe->set_instance("reporting");
  const std::string out = client::render_discovery_list(message.SerializeAsString());
  EXPECT_NE(out.find("mssql.databases (detail, reporting = CheckMSSQL)"), std::string::npos) << out;
}

TEST(DiscoveryRenderer, SeveralAnsweringListsThemAndSaysHowToPick) {
  PB::Discovery::DiscoveryResponseMessage message;
  PB::Discovery::DiscoveryResponseMessage::Response *payload = payload_of(message);
  payload->set_found(true);
  payload->set_ambiguous(true);
  for (const char *instance : {"CheckMSSQL", "reporting"}) {
    PB::Discovery::Probe *p = payload->add_probes();
    p->set_name("mssql.databases");
    p->set_module("CheckMSSQL");
    p->set_instance(instance);
  }
  EXPECT_EQ(client::render_discovery_run(message.SerializeAsString(), "mssql.databases"),
            "Several modules answer mssql.databases:\n  CheckMSSQL\n  reporting (CheckMSSQL)\nName one: discover mssql.databases <module>");
}

TEST(DiscoveryRenderer, RecommendationsListModuleEvidenceChecksAndNotes) {
  PB::Discovery::DiscoveryResponseMessage message;
  PB::Discovery::DiscoveryResponseMessage::Response *payload = message.add_payload();
  PB::Discovery::Recommendation *r = payload->add_recommendations();
  r->set_module("CheckDocker");
  r->set_loaded(true);
  r->add_commands("check_docker");
  r->add_commands("check_docker_info");
  r->set_evidence("The Docker service is running (service docker).");
  PB::Discovery::Recommendation *b = payload->add_recommendations();
  b->set_module("CheckDisk");
  b->add_commands("check_drivesize");
  b->set_evidence("Free space on the drives: worth watching on every host.");
  b->set_baseline(true);
  payload->add_notes("host.software: no package manager");
  EXPECT_EQ(client::render_discovery_recommendations(message.SerializeAsString()),
            "Found on this host:\n  CheckDocker (loaded): The Docker service is running (service docker).\n"
            "    checks: check_docker, check_docker_info\n"
            "For every host:\n  CheckDisk: Free space on the drives: worth watching on every host.\n"
            "    checks: check_drivesize\nNote: host.software: no package manager");
  EXPECT_EQ(client::render_discovery_recommendations(""), "Recommendations are not available in this agent.");
}
