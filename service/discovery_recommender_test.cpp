// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "discovery_recommender.hpp"

#include <gtest/gtest.h>

using namespace discovery_recommender;

namespace {
const auto all_available = [](const std::string &) { return true; };
const auto none_loaded = [](const std::string &) { return false; };

// The list has to outlive the pointer: keep it in a local, never a temporary.
const recommendation *find(const std::vector<recommendation> &list, const std::string &module) {
  for (const recommendation &r : list) {
    if (r.module == module) return &r;
  }
  return nullptr;
}
}  // namespace

TEST(DiscoveryRecommender, MatchesNamesWithoutCaseAndPrefixesWithAStar) {
  EXPECT_TRUE(matches("W3SVC", "w3svc"));
  EXPECT_FALSE(matches("W3SVC", "W3SVCX"));
  EXPECT_TRUE(matches("MSSQL$*", "MSSQL$SQLEXPRESS"));
  EXPECT_FALSE(matches("MSSQL$*", "MSSQLSERVER"));
  EXPECT_TRUE(matches("mysql-server*", "mysql-server-8.0"));
}

TEST(DiscoveryRecommender, ARunningServiceIsTheStrongSignal) {
  observed host;
  host.services = {{"W3SVC", "running"}, {"Spooler", "running"}};
  const std::vector<recommendation> list = recommend(host, all_available, none_loaded);
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].module, "CheckWindowsApps");
  EXPECT_FALSE(list[0].loaded);
  EXPECT_EQ(list[0].evidence, "The IIS web server service is running (service W3SVC).");
  EXPECT_EQ(list[0].commands.size(), 4u);
}

TEST(DiscoveryRecommender, InstalledSoftwareCountsWhenNoServiceRuns) {
  observed host;
  host.software = {"mysql-server-8.0", "bash"};
  const std::vector<recommendation> list = recommend(host, all_available, none_loaded);
  const recommendation *r = find(list, "CheckMySQL");
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->evidence, "MySQL or MariaDB is installed (mysql-server-8.0).");
}

TEST(DiscoveryRecommender, AStoppedServiceIsStillWorthSaying) {
  observed host;
  host.services = {{"MSSQL$SQLEXPRESS", "stopped"}};
  const std::vector<recommendation> list = recommend(host, all_available, none_loaded);
  const recommendation *r = find(list, "CheckMSSQL");
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->evidence, "The SQL Server service is installed but not running (service MSSQL$SQLEXPRESS).");
}

TEST(DiscoveryRecommender, RunningWinsOverInstalledAndStopped) {
  observed host;
  host.services = {{"docker", "running"}, {"com.docker.service", "stopped"}};
  host.software = {"docker-ce"};
  const std::vector<recommendation> list = recommend(host, all_available, none_loaded);
  const recommendation *r = find(list, "CheckDocker");
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->evidence, "The Docker service is running (service docker).");
}

TEST(DiscoveryRecommender, AModuleThisInstallationCannotLoadIsNotSuggested) {
  observed host;
  host.services = {{"vmms", "running"}, {"docker", "running"}};
  const std::vector<recommendation> list =
      recommend(host, [](const std::string &m) { return m != "CheckHyperV"; }, none_loaded);
  EXPECT_EQ(find(list, "CheckHyperV"), nullptr);
  EXPECT_NE(find(list, "CheckDocker"), nullptr);
}

TEST(DiscoveryRecommender, SaysWhetherAcceptingMeansLoadingAModule) {
  observed host;
  host.services = {{"mysqld", "running"}};
  const std::vector<recommendation> list = recommend(host, all_available, [](const std::string &m) { return m == "CheckMySQL"; });
  ASSERT_EQ(list.size(), 1u);
  EXPECT_TRUE(list[0].loaded);
}

TEST(DiscoveryRecommender, NothingRecognisedIsNothingSuggested) {
  observed host;
  host.services = {{"sshd", "running"}};
  host.software = {"openssh-server"};
  EXPECT_TRUE(recommend(host, all_available, none_loaded).empty());
}
