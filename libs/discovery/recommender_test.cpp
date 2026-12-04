// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <discovery/recommender.hpp>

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
// What was found, without the baseline modules every host gets.
std::vector<recommendation> found(const std::vector<recommendation> &list) {
  std::vector<recommendation> out;
  for (const recommendation &r : list) {
    if (!r.baseline) out.push_back(r);
  }
  return out;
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
  const std::vector<recommendation> list = found(recommend(host, all_available, none_loaded));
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
  const std::vector<recommendation> list = found(recommend(host, all_available, [](const std::string &m) { return m == "CheckMySQL"; }));
  ASSERT_EQ(list.size(), 1u);
  EXPECT_TRUE(list[0].loaded);
}

TEST(DiscoveryRecommender, NothingRecognisedIsNothingSuggested) {
  observed host;
  host.services = {{"sshd", "running"}};
  host.software = {"openssh-server"};
  EXPECT_TRUE(found(recommend(host, all_available, none_loaded)).empty());
}

TEST(DiscoveryRecommender, MariaDbClientLibrariesAreNotAServer) {
  observed host;
  host.software = {"MariaDB Connector C 64-bit", "MariaDB ODBC Driver 64-bit"};
  EXPECT_EQ(find(recommend(host, all_available, none_loaded), "CheckMySQL"), nullptr);
  host.software.insert("MariaDB 11.4 (x64)");
  const std::vector<recommendation> list = recommend(host, all_available, none_loaded);
  const recommendation *r = find(list, "CheckMySQL");
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->evidence, "MySQL or MariaDB is installed (MariaDB 11.4 (x64)).");
}

TEST(DiscoveryRecommender, ProcessActivationAloneIsNotIis) {
  observed host;
  host.services = {{"WAS", "running"}};
  const std::vector<recommendation> list = recommend(host, all_available, none_loaded);
  EXPECT_EQ(find(list, "CheckWindowsApps"), nullptr);
}

TEST(DiscoveryRecommender, TheBasicHealthModulesAreSuggestedForEveryHostAfterWhatWasFound) {
  observed host;
  host.services = {{"docker", "running"}};
  const std::vector<recommendation> list =
      recommend(host, [](const std::string &m) { return m != "CheckEventLog"; }, [](const std::string &m) { return m == "CheckSystem"; });
  ASSERT_EQ(list.size(), 3u);
  EXPECT_EQ(list[0].module, "CheckDocker");
  EXPECT_FALSE(list[0].baseline);
  EXPECT_EQ(list[1].module, "CheckSystem");
  EXPECT_TRUE(list[1].baseline);
  EXPECT_TRUE(list[1].loaded);
  EXPECT_EQ(list[2].module, "CheckDisk");
  // CheckEventLog cannot be loaded here (a Linux host), so it is not offered.
  EXPECT_EQ(find(list, "CheckEventLog"), nullptr);
}

TEST(DiscoveryRecommender, RancherDesktopIsADockerHost) {
  for (const std::string package : {"Rancher Desktop", "rancher-desktop"}) {
    observed host;
    host.software = {package};
    const std::vector<recommendation> list = recommend(host, all_available, none_loaded);
    const recommendation *r = find(list, "CheckDocker");
    ASSERT_NE(r, nullptr) << package;
    EXPECT_EQ(r->evidence, "Docker is installed (" + package + ").");
  }
}

TEST(DiscoveryRecommender, AProxmoxVeNodeIsRecognisedByItsServicesOrItsPackage) {
  observed host;
  host.services = {{"pveproxy", "running"}, {"pvedaemon", "running"}, {"pve-cluster", "running"}, {"ssh", "running"}};
  host.software = {"pve-manager", "proxmox-ve"};
  std::vector<recommendation> list = found(recommend(host, all_available, none_loaded));
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].module, "CheckProxmox");
  EXPECT_EQ(list[0].evidence, "The Proxmox VE service is running (service pve-cluster).");
  EXPECT_EQ(list[0].commands, (std::vector<std::string>{"check_proxmox", "check_proxmox_nodes", "check_proxmox_storage", "check_proxmox_vms"}));

  host.services = {{"pveproxy", "stopped"}};
  list = recommend(host, all_available, none_loaded);
  const recommendation *r = find(list, "CheckProxmox");
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->evidence, "Proxmox VE is installed (pve-manager).") << "the package says more than a stopped service";

  host.software.clear();
  list = recommend(host, all_available, none_loaded);
  r = find(list, "CheckProxmox");
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->evidence, "The Proxmox VE service is installed but not running (service pveproxy).");

  // The client tools alone (proxmox-backup-client, a PBS host) are not a node.
  observed other;
  other.software = {"proxmox-backup-client", "proxmox-backup-server"};
  EXPECT_EQ(find(recommend(other, all_available, none_loaded), "CheckProxmox"), nullptr);
}

TEST(DiscoveryRecommender, AnUnknownOrOtherStateIsNotCalledStopped) {
  observed host;
  host.services = {{"com.docker.service", ""}};
  std::vector<recommendation> list = recommend(host, all_available, none_loaded);
  const recommendation *r = find(list, "CheckDocker");
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->evidence, "The Docker service is installed (service com.docker.service).");

  host.services = {{"MSSQLSERVER", "paused"}};
  list = recommend(host, all_available, none_loaded);
  r = find(list, "CheckMSSQL");
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->evidence, "The SQL Server service is installed (service MSSQLSERVER, paused).");
}
