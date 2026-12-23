// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The systemd service source, run against a stand-in `systemctl` first on PATH:
// which units are asked for, how the answers become rows, and the process
// metrics read from the real /proc for a unit whose main process is this test.

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <boost/filesystem.hpp>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "check_service.h"

using checks::check_svc_filter::active_units;
using checks::check_svc_filter::enumerate_services;
using checks::check_svc_filter::filter_obj;
using checks::check_svc_filter::get_service_info;
using checks::check_svc_filter::is_unit_active;

namespace {

namespace fs = boost::filesystem;

class ServiceSourceLinux : public ::testing::Test {
 protected:
  fs::path root_;
  std::string path_;
  bool had_path_ = false;

  void SetUp() override {
    const char *path = std::getenv("PATH");
    had_path_ = path != nullptr;
    if (had_path_) path_ = path;
    root_ = fs::temp_directory_path() / fs::unique_path("nscp-systemctl-%%%%%%%%");
    fs::create_directories(root_);

    unit("web", "Id=web.service\nDescription=Web server\nLoadState=loaded\nActiveState=active\nSubState=running\nUnitFileState=enabled\nMainPID=" +
                    std::to_string(getpid()) + "\nTasksCurrent=4\n");
    unit("once", "Id=once.service\nLoadState=loaded\nActiveState=active\nSubState=exited\nUnitFileState=enabled\nMainPID=0\n");
    unit("broken", "Id=broken.service\nLoadState=loaded\nActiveState=failed\nSubState=failed\nUnitFileState=enabled\nMainPID=0\n");
    unit("idle", "Id=idle.service\nLoadState=loaded\nActiveState=inactive\nSubState=dead\nUnitFileState=disabled\nMainPID=0\n");
    // No UnitFileState: a unit made by a generator, asked about separately.
    unit("generated", "Id=generated.service\nLoadState=loaded\nActiveState=active\nSubState=exited\nMainPID=0\n");

    // Only shell builtins, because PATH holds nothing but this script.
    std::ofstream script((root_ / "systemctl").string().c_str());
    script << "#!/bin/sh\n"
              "echo \"$*\" >> '"
           << root_.string()
           << "/calls'\n"
              "case \"$1\" in\n"
              "list-units)\n"
              "  for u in web once broken idle; do echo \"$u.service loaded x x Some unit\"; done\n"
              "  echo 'absent.service not-found inactive dead absent.service';;\n"
              "show)\n"
              "  while [ \"$1\" != -- ]; do shift; done; shift\n"
              "  for u in \"$@\"; do\n"
              "    f='"
           << root_.string()
           << "'/${u%.service}.unit\n"
              "    if [ -f \"$f\" ]; then while IFS= read -r l; do echo \"$l\"; done < \"$f\"\n"
              "    else printf 'Id=%s\\nLoadState=not-found\\nActiveState=inactive\\nSubState=dead\\n' \"$u\"; fi\n"
              "    echo\n"
              "  done;;\n"
              "is-enabled) echo generated;;\n"
              "esac\n";
    script.close();
    ASSERT_EQ(chmod((root_ / "systemctl").string().c_str(), 0700), 0);
    ASSERT_EQ(setenv("PATH", root_.string().c_str(), 1), 0);
  }
  void TearDown() override {
    if (had_path_)
      setenv("PATH", path_.c_str(), 1);
    else
      unsetenv("PATH");
    boost::system::error_code ec;
    fs::remove_all(root_, ec);
  }

  void unit(const std::string &name, const std::string &properties) const { std::ofstream((root_ / (name + ".unit")).string().c_str()) << properties; }
  // Every systemctl command line so far.
  std::vector<std::string> calls() const {
    std::vector<std::string> out;
    std::ifstream in((root_ / "calls").string().c_str());
    std::string line;
    while (std::getline(in, line)) out.push_back(line);
    return out;
  }
};

std::vector<std::string> names(const std::vector<filter_obj> &services) {
  std::vector<std::string> out;
  for (const filter_obj &s : services) out.push_back(s.name);
  return out;
}

typedef std::vector<std::string> strings;

TEST_F(ServiceSourceLinux, EnumeratesInstalledServicesInOneShow) {
  // absent.service is only a reference from another unit, not a service.
  EXPECT_EQ(names(enumerate_services("all")), (strings{"web", "once", "broken", "idle"}));
  EXPECT_EQ(calls().size(), 2u);  // list-units and a single bulk show
}

TEST_F(ServiceSourceLinux, TheStateFilterSelectsOnTheActiveState) {
  EXPECT_EQ(names(enumerate_services("active")), (strings{"web", "once"}));
  EXPECT_EQ(names(enumerate_services("inactive")), strings{"idle"});
  EXPECT_EQ(names(enumerate_services("failed")), strings{"broken"});
}

TEST_F(ServiceSourceLinux, ARunningServiceCarriesItsProcessMetrics) {
  const filter_obj web = get_service_info("web");
  EXPECT_EQ(web.name, "web");
  EXPECT_EQ(web.desc, "Web server");
  EXPECT_EQ(web.state, "running");
  EXPECT_EQ(web.pid, getpid());
  EXPECT_EQ(web.tasks, 4);
  ASSERT_TRUE(web.has_metrics);
  EXPECT_GT(web.rss, 0);
  EXPECT_GE(web.vms, web.rss);
  EXPECT_GE(web.cpu, 0.0);
  EXPECT_GE(web.age, 0);
  EXPECT_GT(web.created, 0);
  EXPECT_LE(web.created, static_cast<long long>(std::time(nullptr)) + 1);
}

TEST_F(ServiceSourceLinux, AServiceWithoutARunningProcessHasNoMetrics) {
  for (const std::string name : {"once", "broken", "idle"}) EXPECT_FALSE(get_service_info(name).has_metrics) << name;
}

TEST_F(ServiceSourceLinux, TheServiceSuffixIsOptionalAndNeverShown) {
  EXPECT_EQ(get_service_info("web.service").name, "web");
  EXPECT_EQ(get_service_info("web").name, "web");
  for (const std::string &call : calls()) EXPECT_EQ(call, "show --no-pager -- web.service");
}

TEST_F(ServiceSourceLinux, AMissingStartTypeIsAskedForSeparately) {
  EXPECT_EQ(get_service_info("generated").start_type, "generated");
  EXPECT_EQ(calls().back(), "is-enabled -- generated.service");
}

TEST_F(ServiceSourceLinux, AnUnknownServiceIsNotFoundAndStopped) {
  const filter_obj missing = get_service_info("nosuch");
  EXPECT_EQ(missing.name, "nosuch");
  EXPECT_EQ(missing.load_state, "not-found");
  EXPECT_EQ(missing.state, "stopped");
}

TEST_F(ServiceSourceLinux, AnUnsafeNameNeverReachesSystemctl) {
  for (const std::string name : {"--help", "a b", "x;reboot", "../etc"}) {
    EXPECT_EQ(get_service_info(name).load_state, "") << name;
    EXPECT_FALSE(is_unit_active(name)) << name;
    EXPECT_TRUE(active_units({name}).empty()) << name;
  }
  EXPECT_TRUE(calls().empty());
}

TEST_F(ServiceSourceLinux, OnlyAnActiveUnitIsActive) {
  EXPECT_TRUE(is_unit_active("web.service"));
  EXPECT_TRUE(is_unit_active("once.service"));
  EXPECT_FALSE(is_unit_active("broken.service"));
  EXPECT_FALSE(is_unit_active("idle.service"));
  EXPECT_FALSE(is_unit_active("nosuch.service"));
}

TEST_F(ServiceSourceLinux, ActiveUnitsKeepTheCallersSpellingAndForkOnce) {
  EXPECT_EQ(active_units({"web", "once.service", "idle", "nosuch", "a b"}), (std::set<std::string>{"web", "once.service"}));
  EXPECT_EQ(calls().size(), 1u);
}

TEST_F(ServiceSourceLinux, CheckServiceReportsTheFailedUnit) {
  PB::Commands::QueryRequestMessage::Request request;
  request.add_arguments("exclude=once");
  PB::Commands::QueryResponseMessage::Response response;
  checks::check_service(request, &response);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::CRITICAL);
  ASSERT_EQ(response.lines_size(), 1);
  EXPECT_EQ(response.lines(0).message(), "CRITICAL: broken=stopped");
}

TEST_F(ServiceSourceLinux, CheckServiceByNameLooksAtThatServiceOnly) {
  PB::Commands::QueryRequestMessage::Request request;
  request.add_arguments("service=web");
  PB::Commands::QueryResponseMessage::Response response;
  checks::check_service(request, &response);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK);
  EXPECT_EQ(calls().size(), 1u);
}

TEST_F(ServiceSourceLinux, FetchOnlyListsEveryServiceOnePerLine) {
  PB::Commands::QueryRequestMessage::Request request;
  request.add_arguments("fetch-only");
  PB::Commands::QueryResponseMessage::Response response;
  checks::check_service(request, &response);
  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK);
  std::string body;
  for (const auto &line : response.lines()) body += line.message() + "\n";
  EXPECT_NE(body.find("web running/enabled Web"), std::string::npos) << body;
  EXPECT_NE(body.find("broken stopped/enabled broken"), std::string::npos) << body;
}

}  // namespace
