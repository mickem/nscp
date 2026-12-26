// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The docker.containers diagnostics table, driven through an injected fetcher
// serving canned daemon payloads: what the listing and the inspect contribute
// to a row, which rows come first, how a refresh that fails is reported, and
// the section the table renders to.

#include "docker_diagnostics.hpp"

#include <gtest/gtest.h>

#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "docker_client.hpp"

namespace {

typedef PB::Diagnostics::DiagnosticsMessage message_type;

// A daemon answering by path; a path it has no answer for is a 404, as a
// container removed between the listing and its inspect would be.
struct routed_daemon {
  std::map<std::string, std::string> routes;
  std::vector<std::string> requested;

  docker_checks::fetcher fetcher() {
    return [this](const std::string &path) -> std::string {
      requested.push_back(path);
      const auto it = routes.find(path);
      if (it == routes.end()) throw docker_checks::docker_http_error(404, "Not Found");
      return it->second;
    };
  }
};

const char *const LISTING = R"json([
  {"Id": "aaa111", "Names": ["/web"], "Image": "nginx:1.25", "State": "running", "Status": "Up 3 hours (healthy)"},
  {"Id": "bbb222", "Names": ["/worker"], "Image": "acme/worker:2", "State": "restarting", "Status": "Restarting (137) 5 seconds ago"},
  {"Id": "ccc333", "Names": ["/job"], "Image": "alpine:3", "State": "exited", "Status": "Exited (1) 2 minutes ago"},
  {"Id": "ddd444", "Names": ["/cache"], "Image": "redis:7", "State": "exited", "Status": "Exited (0) 1 hour ago"}
])json";

std::string inspect(const long long restarts, const char *status, const long long exit_code, const bool oom, const char *started) {
  return std::string(R"json({"Id": "x", "RestartCount": )json") + std::to_string(restarts) + R"json(, "State": {"Status": ")json" + status +
         R"json(", "ExitCode": )json" + std::to_string(exit_code) + R"json(, "OOMKilled": )json" + (oom ? "true" : "false") + R"json(, "StartedAt": ")json" +
         started + R"json("}})json";
}

routed_daemon four_containers() {
  routed_daemon daemon;
  daemon.routes["/containers/json?all=true"] = LISTING;
  daemon.routes["/containers/aaa111/json"] = inspect(0, "running", 0, false, "2026-12-13T05:00:00.123456789Z");
  daemon.routes["/containers/bbb222/json"] = inspect(12, "restarting", 137, true, "2026-12-13T08:00:00Z");
  daemon.routes["/containers/ccc333/json"] = inspect(0, "exited", 1, false, "2026-12-13T07:58:00Z");
  daemon.routes["/containers/ddd444/json"] = inspect(0, "exited", 0, false, "2026-12-13T07:00:00Z");
  return daemon;
}

const PB::Diagnostics::Section &only_section(const message_type &m) {
  if (m.sections_size() != 1) throw std::runtime_error("expected exactly one section, got: " + m.DebugString());
  return m.sections(0);
}

std::string cell(const PB::Diagnostics::Row &row, const int column) {
  const PB::Diagnostics::Cell &c = row.cells(column);
  switch (c.value_case()) {
    case PB::Diagnostics::Cell::kS:
      return c.s();
    case PB::Diagnostics::Cell::kI:
      return std::to_string(c.i());
    case PB::Diagnostics::Cell::kB:
      return c.b() ? "true" : "false";
    case PB::Diagnostics::Cell::kF:
      return std::to_string(c.f());
    default:
      return "null";
  }
}

}  // namespace

// ----------------------------------------------------------------------------
// Parsing
// ----------------------------------------------------------------------------

TEST(DockerDiagnostics, TheListingGivesNameImageStateAndStatus) {
  const std::vector<docker_diagnostics::container_row> rows = docker_diagnostics::parse_list(LISTING);
  ASSERT_EQ(rows.size(), 4u);
  EXPECT_EQ(rows[0].container_id, "aaa111");
  EXPECT_EQ(rows[0].name, "web");
  EXPECT_EQ(rows[0].image, "nginx:1.25");
  EXPECT_EQ(rows[0].state, "running");
  EXPECT_EQ(rows[0].status, "Up 3 hours (healthy)");
  EXPECT_FALSE(rows[0].inspected);
}

TEST(DockerDiagnostics, AContainerWithSeveralNamesListsThemAll) {
  const std::vector<docker_diagnostics::container_row> rows =
      docker_diagnostics::parse_list(R"json([{"Id": "aaa111", "Names": ["/web", "/www"], "Image": "nginx", "State": "running"}])json");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].name, "web,www");
}

TEST(DockerDiagnostics, AContainerWithoutANameIsListedByItsId) {
  const std::vector<docker_diagnostics::container_row> rows =
      docker_diagnostics::parse_list(R"json([{"Id": "aaa111", "Image": "nginx", "State": "running"}])json");
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].name, "aaa111");
}

TEST(DockerDiagnostics, AListingThatIsNotAListIsAnError) {
  EXPECT_THROW(docker_diagnostics::parse_list(R"json({"message": "no"})json"), std::runtime_error);
  EXPECT_THROW(docker_diagnostics::parse_list("not json"), std::runtime_error);
}

TEST(DockerDiagnostics, TheInspectAddsRestartsExitAndStart) {
  docker_diagnostics::container_row row;
  row.state = "exited";
  docker_diagnostics::apply_inspect(row, inspect(3, "exited", 137, true, "2026-12-13T08:00:00Z"));
  EXPECT_TRUE(row.inspected);
  EXPECT_EQ(row.restart_count, 3);
  EXPECT_EQ(row.exit_code, 137);
  EXPECT_TRUE(row.oom_killed);
  // 2026-12-13T08:00:00Z
  EXPECT_EQ(row.started, 1797148800);
}

TEST(DockerDiagnostics, TheInspectPrefersItsOwnFresherState) {
  docker_diagnostics::container_row row;
  row.state = "running";
  docker_diagnostics::apply_inspect(row, inspect(0, "exited", 0, false, "2026-12-13T08:00:00Z"));
  EXPECT_EQ(row.state, "exited");
}

TEST(DockerDiagnostics, AContainerThatNeverStartedHasNoStart) {
  docker_diagnostics::container_row row;
  docker_diagnostics::apply_inspect(row, inspect(0, "created", 0, false, "0001-01-01T00:00:00Z"));
  EXPECT_TRUE(row.inspected);
  EXPECT_EQ(row.started, 0);
}

TEST(DockerDiagnostics, AnInspectThatIsNotAnObjectLeavesTheRowUninspected) {
  docker_diagnostics::container_row row;
  docker_diagnostics::apply_inspect(row, "[]");
  EXPECT_FALSE(row.inspected);
  docker_diagnostics::apply_inspect(row, "garbage");
  EXPECT_FALSE(row.inspected);
}

// ----------------------------------------------------------------------------
// Ordering
// ----------------------------------------------------------------------------

TEST(DockerDiagnostics, TheTroubledContainersComeFirst) {
  routed_daemon daemon = four_containers();
  const docker_diagnostics::sample s = docker_diagnostics::gather(daemon.fetcher(), "/var/run/docker.sock", 1000);
  ASSERT_TRUE(s.error.empty()) << s.error;
  ASSERT_EQ(s.rows.size(), 4u);
  // OOM-killed and restarting, exited with an error, exited cleanly, running.
  EXPECT_EQ(s.rows[0].name, "worker");
  EXPECT_EQ(s.rows[1].name, "job");
  EXPECT_EQ(s.rows[2].name, "cache");
  EXPECT_EQ(s.rows[3].name, "web");
  EXPECT_EQ(s.captured_at, 1000);
  EXPECT_FALSE(s.truncated);
}

TEST(DockerDiagnostics, TheRankIsTheTroubleNotTheState) {
  docker_diagnostics::container_row oom;
  oom.inspected = true;
  oom.oom_killed = true;
  oom.state = "exited";
  docker_diagnostics::container_row restarting;
  restarting.state = "restarting";
  docker_diagnostics::container_row failed;
  failed.inspected = true;
  failed.state = "exited";
  failed.exit_code = 1;
  docker_diagnostics::container_row bumpy;
  bumpy.inspected = true;
  bumpy.state = "running";
  bumpy.restart_count = 2;
  docker_diagnostics::container_row stopped;
  stopped.inspected = true;
  stopped.state = "exited";
  docker_diagnostics::container_row fine;
  fine.inspected = true;
  fine.state = "running";
  EXPECT_EQ(docker_diagnostics::trouble_rank(oom), 0);
  EXPECT_EQ(docker_diagnostics::trouble_rank(restarting), 1);
  EXPECT_EQ(docker_diagnostics::trouble_rank(failed), 2);
  EXPECT_EQ(docker_diagnostics::trouble_rank(bumpy), 3);
  EXPECT_EQ(docker_diagnostics::trouble_rank(stopped), 4);
  EXPECT_EQ(docker_diagnostics::trouble_rank(fine), 5);
}

TEST(DockerDiagnostics, EqualTroubleOrdersByRestartsThenRecentStartThenName) {
  std::vector<docker_diagnostics::container_row> rows(4);
  for (docker_diagnostics::container_row &r : rows) {
    r.inspected = true;
    r.state = "running";
  }
  rows[0].name = "b";
  rows[0].restart_count = 1;
  rows[0].started = 100;
  rows[1].name = "a";
  rows[1].restart_count = 1;
  rows[1].started = 100;
  rows[2].name = "c";
  rows[2].restart_count = 1;
  rows[2].started = 200;
  rows[3].name = "d";
  rows[3].restart_count = 5;
  rows[3].started = 50;
  const docker_diagnostics::sample s = docker_diagnostics::make_sample(rows, 1);
  ASSERT_EQ(s.rows.size(), 4u);
  EXPECT_EQ(s.rows[0].name, "d");
  EXPECT_EQ(s.rows[1].name, "c");
  EXPECT_EQ(s.rows[2].name, "a");
  EXPECT_EQ(s.rows[3].name, "b");
}

TEST(DockerDiagnostics, MoreContainersThanRowsIsTruncated) {
  std::vector<docker_diagnostics::container_row> rows(3);
  rows[0].name = "a";
  rows[1].name = "b";
  rows[2].name = "c";
  const docker_diagnostics::sample s = docker_diagnostics::make_sample(rows, 1, 2);
  EXPECT_EQ(s.rows.size(), 2u);
  EXPECT_TRUE(s.truncated);
}

// ----------------------------------------------------------------------------
// The refresh
// ----------------------------------------------------------------------------

TEST(DockerDiagnostics, ARefreshListsOnceAndInspectsEveryContainer) {
  routed_daemon daemon = four_containers();
  docker_diagnostics::gather(daemon.fetcher(), "/var/run/docker.sock", 1);
  ASSERT_EQ(daemon.requested.size(), 5u);
  EXPECT_EQ(daemon.requested[0], "/containers/json?all=true");
  // The containers that are not running are inspected first.
  EXPECT_EQ(daemon.requested[1], "/containers/bbb222/json");
  EXPECT_EQ(daemon.requested[2], "/containers/ccc333/json");
  EXPECT_EQ(daemon.requested[3], "/containers/ddd444/json");
  EXPECT_EQ(daemon.requested[4], "/containers/aaa111/json");
}

TEST(DockerDiagnostics, AContainerRemovedBetweenListingAndInspectIsDropped) {
  routed_daemon daemon = four_containers();
  daemon.routes.erase("/containers/ccc333/json");
  const docker_diagnostics::sample s = docker_diagnostics::gather(daemon.fetcher(), "/var/run/docker.sock", 1);
  ASSERT_TRUE(s.error.empty()) << s.error;
  ASSERT_EQ(s.rows.size(), 3u);
  for (const docker_diagnostics::container_row &r : s.rows) EXPECT_NE(r.name, "job");
}

TEST(DockerDiagnostics, ADaemonThatRefusesAnInspectFailsTheRefresh) {
  routed_daemon daemon = four_containers();
  daemon.routes["/containers/json?all=true"] = LISTING;
  docker_checks::fetcher refusing = [&daemon](const std::string &path) -> std::string {
    if (path.find("/containers/aaa111/json") == 0) throw docker_checks::docker_http_error(500, "Internal Server Error");
    return daemon.fetcher()(path);
  };
  try {
    docker_diagnostics::gather(refusing, "/var/run/docker.sock", 1);
    FAIL() << "a 500 is not a vanished container";
  } catch (const std::runtime_error &e) {
    EXPECT_NE(std::string(e.what()).find("returned HTTP 500 for /containers/aaa111/json"), std::string::npos) << e.what();
  }
}

TEST(DockerDiagnostics, AnUnreachableDaemonNamesTheEndpoint) {
  docker_checks::fetcher down = [](const std::string &) -> std::string { throw std::runtime_error("connect: No such file or directory"); };
  try {
    docker_diagnostics::gather(down, "/var/run/docker.sock", 1);
    FAIL() << "the daemon was down";
  } catch (const std::runtime_error &e) {
    EXPECT_EQ(std::string(e.what()), "Failed to connect to docker daemon at '/var/run/docker.sock': connect: No such file or directory");
  }
}

TEST(DockerDiagnostics, OnlySoManyContainersAreInspected) {
  routed_daemon daemon;
  std::string listing = "[";
  for (std::size_t i = 0; i < docker_diagnostics::max_inspected + 5; ++i) {
    const std::string id = "c" + std::to_string(i);
    if (i > 0) listing += ",";
    listing += R"json({"Id": ")json" + id + R"json(", "Names": ["/)json" + id + R"json("], "Image": "img", "State": "running", "Status": "Up"})json";
    daemon.routes["/containers/" + id + "/json"] = inspect(0, "running", 0, false, "2026-12-13T08:00:00Z");
  }
  listing += "]";
  daemon.routes["/containers/json?all=true"] = listing;
  const docker_diagnostics::sample s = docker_diagnostics::gather(daemon.fetcher(), "/var/run/docker.sock", 1);
  ASSERT_TRUE(s.error.empty()) << s.error;
  EXPECT_EQ(daemon.requested.size(), 1u + docker_diagnostics::max_inspected);
  // Every container is still listed; the ones past the cap without their inspect.
  std::size_t inspected = 0;
  for (const docker_diagnostics::container_row &r : s.rows) {
    if (r.inspected) ++inspected;
  }
  EXPECT_EQ(inspected, (std::min)(docker_diagnostics::max_inspected, s.rows.size()));
  EXPECT_TRUE(s.truncated);
  EXPECT_EQ(s.rows.size(), nscapi::diagnostics::max_rows);
}

// ----------------------------------------------------------------------------
// The section
// ----------------------------------------------------------------------------

TEST(DockerDiagnostics, NothingBeforeTheFirstRefresh) {
  message_type m;
  docker_diagnostics::add_section(&m, docker_diagnostics::sample());
  EXPECT_EQ(m.sections_size(), 0);
}

TEST(DockerDiagnostics, TheSectionHasTheDocumentedColumns) {
  routed_daemon daemon = four_containers();
  message_type m;
  docker_diagnostics::add_section(&m, docker_diagnostics::gather(daemon.fetcher(), "/var/run/docker.sock", 1000));
  const PB::Diagnostics::Section &s = only_section(m);
  EXPECT_EQ(s.name(), "docker.containers");
  EXPECT_EQ(s.captured_at(), 1000);
  EXPECT_FALSE(s.truncated());
  EXPECT_TRUE(s.error().empty());
  ASSERT_EQ(s.columns_size(), 8);
  EXPECT_EQ(s.columns(0).name(), "name");
  EXPECT_EQ(s.columns(1).name(), "image");
  EXPECT_EQ(s.columns(2).name(), "state");
  EXPECT_EQ(s.columns(3).name(), "status");
  EXPECT_EQ(s.columns(4).name(), "restart_count");
  EXPECT_EQ(s.columns(4).type(), PB::Diagnostics::Column::INT);
  EXPECT_EQ(s.columns(5).name(), "exit_code");
  EXPECT_EQ(s.columns(6).name(), "oom_killed");
  EXPECT_EQ(s.columns(6).type(), PB::Diagnostics::Column::BOOL);
  EXPECT_EQ(s.columns(7).name(), "started");
  EXPECT_EQ(s.columns(7).type(), PB::Diagnostics::Column::TIMESTAMP);

  ASSERT_EQ(s.rows_size(), 4);
  const PB::Diagnostics::Row &worker = s.rows(0);
  ASSERT_EQ(worker.cells_size(), 8);
  EXPECT_EQ(cell(worker, 0), "worker");
  EXPECT_EQ(cell(worker, 1), "acme/worker:2");
  EXPECT_EQ(cell(worker, 2), "restarting");
  EXPECT_EQ(cell(worker, 3), "Restarting (137) 5 seconds ago");
  EXPECT_EQ(cell(worker, 4), "12");
  EXPECT_EQ(cell(worker, 5), "137");
  EXPECT_EQ(cell(worker, 6), "true");
  EXPECT_EQ(cell(worker, 7), "1797148800");
}

TEST(DockerDiagnostics, AnUninspectedContainerHasNullDetails) {
  docker_diagnostics::container_row row;
  row.name = "web";
  row.image = "nginx";
  row.state = "running";
  row.status = "Up";
  message_type m;
  docker_diagnostics::add_section(&m, docker_diagnostics::make_sample({row}, 1));
  const PB::Diagnostics::Section &s = only_section(m);
  ASSERT_EQ(s.rows_size(), 1);
  ASSERT_EQ(s.rows(0).cells_size(), 8);
  EXPECT_EQ(cell(s.rows(0), 4), "null");
  EXPECT_EQ(cell(s.rows(0), 5), "null");
  EXPECT_EQ(cell(s.rows(0), 6), "null");
  EXPECT_EQ(cell(s.rows(0), 7), "null");
}

TEST(DockerDiagnostics, AFailedRefreshIsReportedAsTheSectionsError) {
  message_type m;
  docker_diagnostics::add_section(&m, docker_diagnostics::failed_sample("Failed to connect to docker daemon at '/var/run/docker.sock': down", 7));
  const PB::Diagnostics::Section &s = only_section(m);
  EXPECT_EQ(s.error(), "Failed to connect to docker daemon at '/var/run/docker.sock': down");
  EXPECT_EQ(s.rows_size(), 0);
  EXPECT_EQ(s.captured_at(), 7);
}

TEST(DockerDiagnostics, ATruncatedSampleMarksTheSection) {
  std::vector<docker_diagnostics::container_row> rows(2);
  rows[0].name = "a";
  rows[1].name = "b";
  message_type m;
  docker_diagnostics::add_section(&m, docker_diagnostics::make_sample(rows, 1, 1));
  const PB::Diagnostics::Section &s = only_section(m);
  EXPECT_TRUE(s.truncated());
  EXPECT_EQ(s.rows_size(), 1);
}

// ----------------------------------------------------------------------------
// The collector
// ----------------------------------------------------------------------------

TEST(DockerDiagnostics, TheCollectorRefreshesOnStartAndStopsOnRequest) {
  routed_daemon daemon = four_containers();
  docker_diagnostics::collector c(daemon.fetcher(), "/var/run/docker.sock", std::chrono::seconds(3600));
  EXPECT_EQ(c.get().captured_at, 0);
  c.start();
  // The first refresh is immediate; wait for it rather than for the interval.
  docker_diagnostics::sample s;
  for (int i = 0; i < 200 && s.captured_at == 0; ++i) {
    boost::this_thread::sleep_for(boost::chrono::milliseconds(25));
    s = c.get();
  }
  c.stop();
  ASSERT_NE(s.captured_at, 0) << "the first refresh did not happen";
  ASSERT_TRUE(s.error.empty()) << s.error;
  EXPECT_EQ(s.rows.size(), 4u);
}

TEST(DockerDiagnostics, ASeededCollectorHoldsTheSampleUntilItRefreshes) {
  docker_diagnostics::container_row row;
  row.name = "old";
  const docker_diagnostics::sample previous = docker_diagnostics::make_sample({row}, 5);
  routed_daemon daemon;
  docker_diagnostics::collector c(daemon.fetcher(), "/var/run/docker.sock", std::chrono::seconds(3600));
  c.seed(previous);
  ASSERT_EQ(c.get().rows.size(), 1u);
  EXPECT_EQ(c.get().rows[0].name, "old");
}

TEST(DockerDiagnostics, ADaemonThatCannotBeReadFillsTheError) {
  docker_checks::fetcher down = [](const std::string &) -> std::string { throw std::runtime_error("down"); };
  docker_diagnostics::collector c(down, "/var/run/docker.sock", std::chrono::seconds(3600));
  c.start();
  docker_diagnostics::sample s;
  for (int i = 0; i < 200 && s.captured_at == 0; ++i) {
    boost::this_thread::sleep_for(boost::chrono::milliseconds(25));
    s = c.get();
  }
  c.stop();
  ASSERT_NE(s.captured_at, 0);
  EXPECT_EQ(s.error, "Failed to connect to docker daemon at '/var/run/docker.sock': down");
  EXPECT_TRUE(s.rows.empty());
}
