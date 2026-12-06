// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "presence_services_linux.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace {
const presence::service *find(const std::vector<presence::service> &list, const std::string &name) {
  const auto it = std::find_if(list.begin(), list.end(), [&](const presence::service &s) { return s.name == name; });
  return it == list.end() ? nullptr : &*it;
}
}  // namespace

TEST(presence_services_linux, a_disabled_never_started_service_is_listed_as_stopped) {
  std::vector<std::string> shown;
  const auto services = presence::systemd_services([&](const std::vector<std::string> &argv) {
    if (argv[0] == "list-unit-files") return std::string("mysql.service disabled enabled\ngetty@.service enabled enabled\ndocker.service enabled enabled\n");
    // Only what is loaded: the disabled mysql.service is not.
    if (argv[0] == "list-units") return std::string("docker.service loaded active running Docker\n");
    shown.assign(argv.begin() + 4, argv.end());
    return std::string(
        "Id=docker.service\nDescription=Docker\nUnitFileState=enabled\nLoadState=loaded\nActiveState=active\nSubState=running\n\n"
        "Id=mysql.service\nDescription=MySQL\nUnitFileState=disabled\nLoadState=loaded\nActiveState=inactive\nSubState=dead\n\n");
  });
  // Templates are not asked about; both services are, once each.
  EXPECT_EQ(shown, (std::vector<std::string>{"docker.service", "mysql.service"}));
  ASSERT_EQ(services.size(), 2u);
  ASSERT_NE(find(services, "docker"), nullptr);
  EXPECT_EQ(find(services, "docker")->state, "running");
  ASSERT_NE(find(services, "mysql"), nullptr);
  EXPECT_EQ(find(services, "mysql")->state, "stopped");
}

TEST(presence_services_linux, a_running_unit_with_a_static_unit_file_runs) {
  const auto services = presence::systemd_services([](const std::vector<std::string> &argv) {
    if (argv[0] == "list-unit-files") return std::string("dbus.service static -\n");
    if (argv[0] == "list-units") return std::string();
    return std::string("Id=dbus.service\nDescription=D-Bus\nUnitFileState=static\nLoadState=loaded\nActiveState=active\nSubState=running\n\n");
  });
  ASSERT_EQ(services.size(), 1u);
  EXPECT_EQ(services[0].state, "running");
}
