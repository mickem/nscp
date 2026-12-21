// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <discovery/check_recommender.hpp>
#include <set>
#include <string>
#include <vector>

namespace dc = discovery_checks;

namespace {

bool everything(const std::string &) { return true; }

const dc::check *find(const std::vector<dc::check> &all, const std::string &id) {
  for (const dc::check &c : all) {
    if (c.id == id) return &c;
  }
  return nullptr;
}

dc::service service(const std::string &name, const std::string &start_type, const std::string &state) {
  dc::service s;
  s.name = name;
  s.start_type = start_type;
  s.state = state;
  return s;
}

dc::volume volume(const std::string &id, const std::string &type, const std::string &filesystem = "", const unsigned long long size = 0) {
  dc::volume v;
  v.id = id;
  v.type = type;
  v.filesystem = filesystem;
  v.size_bytes = size;
  return v;
}

dc::task task(const std::string &id, const std::string &name, const bool enabled = true, const bool hidden = false) {
  dc::task t;
  t.id = id;
  t.name = name;
  t.enabled = enabled;
  t.hidden = hidden;
  return t;
}

std::vector<dc::check> found_only(const std::vector<dc::check> &all) {
  std::vector<dc::check> out;
  for (const dc::check &c : all) {
    if (!c.baseline) out.push_back(c);
  }
  return out;
}

}  // namespace

// --- Nothing found -----------------------------------------------------------

TEST(CheckRecommender, AnEmptyHostGetsOnlyWhatEveryHostIsOfferedAndNoneOfItRecommended) {
  const std::vector<dc::check> all = dc::recommend(dc::host(), everything);
  ASSERT_FALSE(all.empty());
  for (const dc::check &c : all) {
    EXPECT_TRUE(c.baseline) << c.id;
    EXPECT_EQ(c.tier, dc::tier_optional) << c.id;
  }
  const dc::check *cpu = find(all, "cpu");
  ASSERT_NE(cpu, nullptr);
  EXPECT_EQ(cpu->command_line(), "check_cpu");
  EXPECT_EQ(cpu->module, "CheckSystem");
}

TEST(CheckRecommender, OnlyModulesTheInstallationHasAreProposedFor) {
  dc::host host;
  host.volumes = {volume("/", "fixed")};
  host.tasks = {task("\\Backup", "Backup")};
  const std::vector<dc::check> all = dc::recommend(host, [](const std::string &m) { return m == "CheckSystem"; });
  for (const dc::check &c : all) EXPECT_EQ(c.module, "CheckSystem") << c.id;
}

// --- Services ----------------------------------------------------------------

TEST(CheckRecommender, AnAutomaticServiceOfKnownSoftwareGetsARunningCheck) {
  dc::host host;
  host.services = {service("nginx", "enabled", "running"), service("MSSQL$PROD", "auto", "stopped"), service("postgresql@14-main", "enabled", "")};
  const std::vector<dc::check> all = dc::recommend(host, everything);

  const dc::check *nginx = find(all, "service_nginx");
  ASSERT_NE(nginx, nullptr);
  EXPECT_EQ(nginx->command_line(), "check_service service=nginx");
  EXPECT_EQ(nginx->tier, dc::tier_recommended);
  EXPECT_FALSE(nginx->baseline);
  EXPECT_EQ(nginx->why, "nginx: the service nginx starts automatically and is running.");

  // Meant to run and not running is exactly what the check is for.
  const dc::check *sql = find(all, "service_mssql_prod");
  ASSERT_NE(sql, nullptr);
  EXPECT_EQ(sql->arguments, "service=MSSQL$PROD");
  EXPECT_EQ(sql->why, "SQL Server: the service MSSQL$PROD starts automatically and is stopped now.");

  // A platform that reports no state says nothing about it.
  const dc::check *pg = find(all, "service_postgresql_14_main");
  ASSERT_NE(pg, nullptr);
  EXPECT_EQ(pg->why, "PostgreSQL: the service postgresql@14-main starts automatically.");
}

TEST(CheckRecommender, AServiceStartedByHandOrUnknownSoftwareGetsNone) {
  dc::host host;
  host.services = {service("nginx", "demand", "running"), service("redis", "disabled", "stopped"), service("AcmeAgent", "auto", "running")};
  EXPECT_TRUE(found_only(dc::recommend(host, everything)).empty());
}

TEST(CheckRecommender, StartTypesOfEveryPlatform) {
  for (const char *how : {"auto", "auto_trigger", "delayed", "delayed_trigger", "enabled", "enabled-runtime", "Auto"}) {
    EXPECT_TRUE(dc::starts_automatically(how)) << how;
  }
  for (const char *how : {"demand", "disabled", "static", "masked", "on-demand", "boot", "system", "unknown", ""}) {
    EXPECT_FALSE(dc::starts_automatically(how)) << how;
  }
}

TEST(CheckRecommender, AServiceNameThatNeedsQuotingIsQuotedAndOneThatCannotBeWrittenIsLeftOut) {
  dc::host host;
  host.services = {service("Apache2 4", "auto", "running"), service("Apache2\"x", "auto", "running")};
  const std::vector<dc::check> all = found_only(dc::recommend(host, everything));
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].id, "service_apache2_4");
  EXPECT_EQ(all[0].arguments, "\"service=Apache2 4\"");
}

// --- Volumes -----------------------------------------------------------------

TEST(CheckRecommender, FixedVolumesAreRecommendedAndTheRestOptionalOrSkipped) {
  dc::host host;
  host.volumes = {volume("C:\\", "fixed", "NTFS", 256ull << 30), volume("E:\\", "removable"), volume("Z:\\", "remote", "CIFS"), volume("D:\\", "cdrom"),
                  volume("/var/log", "fixed", "ext4", 20ull << 30), volume("/", "fixed"), volume("/mnt/my disk", "fixed")};
  const std::vector<dc::check> all = found_only(dc::recommend(host, everything));
  ASSERT_EQ(all.size(), 5u);

  const dc::check *c = find(all, "disk_c");
  ASSERT_NE(c, nullptr);
  EXPECT_EQ(c->command_line(), "check_drivesize drive=C:");
  EXPECT_EQ(c->tier, dc::tier_recommended);
  EXPECT_EQ(c->why, "Fixed volume C: (NTFS, 256 GB): free space.");
  EXPECT_EQ(c->module, "CheckDisk");

  EXPECT_EQ(find(all, "disk_e")->tier, dc::tier_optional);
  EXPECT_EQ(find(all, "disk_z")->tier, dc::tier_optional);
  EXPECT_NE(find(all, "disk_z")->why.find("waits on the server"), std::string::npos);
  EXPECT_EQ(find(all, "disk_var_log")->arguments, "drive=/var/log");
  EXPECT_EQ(find(all, "disk_root")->arguments, "drive=/");
  // A cd-rom is not watched, and a path with a space cannot be an alias argument.
  EXPECT_EQ(find(all, "disk_d"), nullptr);
  EXPECT_EQ(find(all, "disk_mnt_my_disk"), nullptr);
}

TEST(CheckRecommender, DriveIdsAndArguments) {
  EXPECT_EQ(dc::drive_id("C:\\"), "disk_c");
  EXPECT_EQ(dc::drive_id("/"), "disk_root");
  EXPECT_EQ(dc::drive_id("/var/log"), "disk_var_log");
  EXPECT_EQ(dc::drive_argument("C:\\"), "C:");
  EXPECT_EQ(dc::drive_argument("c:"), "c:");
  EXPECT_EQ(dc::drive_argument("/home"), "/home");
  EXPECT_EQ(dc::drive_argument("C:\\mount\\data\\"), "");
  EXPECT_EQ(dc::drive_argument(""), "");
}

// --- A module's own checks ----------------------------------------------------

TEST(CheckRecommender, SoftwareInUseGetsItsModulesChecksRecommended) {
  dc::host host;
  host.services = {service("MSSQLSERVER", "auto", "running")};
  const std::vector<dc::check> all = dc::recommend(host, everything);
  const dc::check *backup = find(all, "mssql_backup");
  ASSERT_NE(backup, nullptr);
  EXPECT_EQ(backup->module, "CheckMSSQL");
  EXPECT_EQ(backup->command_line(), "check_mssql_backup");
  EXPECT_EQ(backup->tier, dc::tier_recommended);
  EXPECT_EQ(backup->why, "SQL Server: the service MSSQLSERVER is running.");
  EXPECT_NE(find(all, "mssql_jobs"), nullptr);
  // And the service itself, from the same evidence.
  EXPECT_NE(find(all, "service_mssqlserver"), nullptr);
}

TEST(CheckRecommender, SoftwareOnlyInstalledGetsItsModulesChecksOffered) {
  dc::host host;
  host.software = {"docker-ce"};
  host.services = {service("mysql", "demand", "stopped")};
  const std::vector<dc::check> all = dc::recommend(host, everything);
  const dc::check *docker = find(all, "docker");
  ASSERT_NE(docker, nullptr);
  EXPECT_EQ(docker->tier, dc::tier_optional);
  EXPECT_EQ(docker->why, "Docker: docker-ce is installed. Optional: nothing of it was seen running.");
  const dc::check *mysql = find(all, "mysql");
  ASSERT_NE(mysql, nullptr);
  EXPECT_EQ(mysql->tier, dc::tier_optional);
  EXPECT_NE(mysql->why.find("the service mysql is installed (stopped)"), std::string::npos);
}

// --- Scheduled tasks -----------------------------------------------------------

TEST(CheckRecommender, TheOperatorsEnabledTasksGetALastResultCheck) {
  dc::host host;
  host.tasks = {task("\\Backup\\Nightly", "Nightly"),
                task("\\Microsoft\\Windows\\Defrag\\ScheduledDefrag", "ScheduledDefrag"),
                task("\\Old", "Old", false),
                task("\\Sneaky", "Sneaky", true, true),
                task("\\GoogleUpdateTaskMachineCore", "GoogleUpdateTaskMachineCore"),
                task("\\It's", "It's"),
                // A systemd timer: listed by the probe, not proposed for.
                task("logrotate.timer", "logrotate"),
                task("\\Reports\\Month end", "")};
  const std::vector<dc::check> all = found_only(dc::recommend(host, everything));
  ASSERT_EQ(all.size(), 3u);

  const dc::check *nightly = find(all, "task_nightly");
  ASSERT_NE(nightly, nullptr);
  EXPECT_EQ(nightly->command_line(), "check_tasksched \"filter=title = 'Nightly'\"");
  EXPECT_EQ(nightly->tier, dc::tier_recommended);
  EXPECT_EQ(nightly->module, "CheckTaskSched");
  EXPECT_EQ(nightly->why, "Scheduled task \\Backup\\Nightly is enabled: the result of its last run.");

  const dc::check *updater = find(all, "task_googleupdatetaskmachinecore");
  ASSERT_NE(updater, nullptr);
  EXPECT_EQ(updater->tier, dc::tier_optional);

  // The name falls back to the last part of the path.
  EXPECT_EQ(find(all, "task_month_end")->arguments, "\"filter=title = 'Month end'\"");
}

// --- Events ---------------------------------------------------------------------

TEST(CheckRecommender, ARoleTheHostHasGetsItsKnownBadEvents) {
  dc::host host;
  host.services = {service("W3SVC", "auto", "running"), service("NTDS", "auto", "running"), service("ClusSvc", "demand", "stopped")};
  const std::vector<dc::check> all = dc::recommend(host, everything);

  const dc::check *iis = find(all, "events_iis_web_server");
  ASSERT_NE(iis, nullptr);
  EXPECT_EQ(iis->command_line(),
            "check_eventlog file=System scan-range=-24h \"filter=id in (5002, 5009, 5010, 5011) and source like 'WAS'\" \"critical=count > 0\"");
  EXPECT_EQ(iis->tier, dc::tier_recommended);
  EXPECT_EQ(iis->module, "CheckEventLog");
  EXPECT_NE(iis->why.find("service W3SVC"), std::string::npos);

  // A log with a space in its name is one quoted argument, and no source means any.
  const dc::check *ad = find(all, "events_active_directory_domain_services");
  ASSERT_NE(ad, nullptr);
  EXPECT_EQ(ad->arguments, "\"file=Directory Service\" scan-range=-24h \"filter=id in (1311, 1864, 2042)\" \"critical=count > 0\"");

  // Installed but neither running nor automatic: not a role of this host.
  EXPECT_EQ(find(all, "events_failover_cluster"), nullptr);
}

TEST(CheckRecommender, NoEventChecksWithoutTheEventLogModule) {
  dc::host host;
  host.services = {service("W3SVC", "auto", "running")};
  const std::vector<dc::check> all = dc::recommend(host, [](const std::string &m) { return m != "CheckEventLog"; });
  EXPECT_EQ(find(all, "events_iis_web_server"), nullptr);
  EXPECT_NE(find(all, "service_w3svc"), nullptr);
}

TEST(CheckRecommender, TheGeneralDriveCheckIsLeftOutOnlyWhenEveryVolumeGotItsOwn) {
  dc::host host;
  host.volumes = {volume("C:\\", "fixed"), volume("D:\\", "fixed"), volume("E:\\", "cdrom")};
  // A check per drive (a cd-rom does not fill up): no "all drives" beside them.
  EXPECT_NE(find(dc::recommend(host, everything), "disk_c"), nullptr);
  EXPECT_EQ(find(dc::recommend(host, everything), "drivesize"), nullptr);

  // A volume mounted in a folder cannot be written on an alias line and got
  // no check: only the general one watches it.
  host.volumes.push_back(volume("C:\\mount\\data\\", "fixed"));
  EXPECT_NE(find(dc::recommend(host, everything), "drivesize"), nullptr);
  host.volumes.pop_back();
  // The same for a kind of volume no check is proposed for.
  host.volumes.push_back(volume("R:\\", "ramdisk"));
  EXPECT_NE(find(dc::recommend(host, everything), "drivesize"), nullptr);
  // And with no volume found at all.
  EXPECT_NE(find(dc::recommend(dc::host(), everything), "drivesize"), nullptr);
}

TEST(CheckRecommender, AFoundServiceOrEventCheckDoesNotStandInForTheGeneralOne) {
  dc::host host;
  host.services = {service("W3SVC", "auto", "running"), service("sshd", "auto", "running")};
  const std::vector<dc::check> all = dc::recommend(host, everything);
  EXPECT_NE(find(all, "service_w3svc"), nullptr);
  EXPECT_NE(find(all, "events_iis_web_server"), nullptr);
  // One service is not every service, and four event ids are not the log.
  EXPECT_NE(find(all, "service"), nullptr);
  EXPECT_NE(find(all, "eventlog"), nullptr);
}

// --- Ids ---------------------------------------------------------------------------

TEST(CheckRecommender, NamesAnIdCannotCarryStillGetTheirOwnCheck) {
  dc::host host;
  // Two tasks named in Cyrillic and one in CJK: nothing in them an id keeps.
  host.tasks = {task("\\\xd0\x91\xd1\x8d\xd0\xba\xd0\xb0\xd0\xbf", "\xd0\x91\xd1\x8d\xd0\xba\xd0\xb0\xd0\xbf"),
                task("\\\xd0\x9e\xd1\x82\xd1\x87\xd1\x91\xd1\x82", "\xd0\x9e\xd1\x82\xd1\x87\xd1\x91\xd1\x82"),
                task("\\\xe5\xa4\x87\xe4\xbb\xbd", "\xe5\xa4\x87\xe4\xbb\xbd")};
  std::vector<std::string> notes;
  const std::vector<dc::check> all = found_only(dc::recommend(host, everything, &notes));
  ASSERT_EQ(all.size(), 3u);
  EXPECT_TRUE(notes.empty());
  std::set<std::string> ids;
  for (const dc::check &c : all) {
    EXPECT_TRUE(dc::valid_id(c.id)) << c.id;
    EXPECT_EQ(c.id.compare(0, 6, "task_x"), 0) << c.id;
    EXPECT_EQ(c.id.size(), 14u) << c.id;
    EXPECT_TRUE(ids.insert(c.id).second) << c.id;
  }
  // The same host gives the same ids.
  EXPECT_EQ(found_only(dc::recommend(host, everything))[0].id, all[0].id);
}

TEST(CheckRecommender, NamesThatMakeTheSameIdAreNumberedAndTheSameCheckIsOne) {
  dc::host host;
  host.services = {service("nginx", "enabled", "running")};
  // Differ only in what an id drops: two checks. The same title in two
  // folders is one check, which watches both.
  host.tasks = {task("\\Nightly backup", "Nightly backup"), task("\\Nightly-backup", "Nightly-backup"), task("\\A\\Job", "Job"), task("\\B\\Job", "Job")};
  const std::vector<dc::check> all = found_only(dc::recommend(host, everything));
  ASSERT_NE(find(all, "task_nightly_backup"), nullptr);
  ASSERT_NE(find(all, "task_nightly_backup_2"), nullptr);
  EXPECT_EQ(find(all, "task_nightly_backup")->arguments, "\"filter=title = 'Nightly backup'\"");
  EXPECT_EQ(find(all, "task_nightly_backup_2")->arguments, "\"filter=title = 'Nightly-backup'\"");
  EXPECT_NE(find(all, "task_job"), nullptr);
  EXPECT_EQ(find(all, "task_job_2"), nullptr);
}

TEST(CheckRecommender, ALongNameIsCutToAnIdThatStaysItsOwn) {
  dc::host host;
  const std::string name(80, 'a');
  host.tasks = {task("\\" + name + "1", name + "1"), task("\\" + name + "2", name + "2")};
  const std::vector<dc::check> all = found_only(dc::recommend(host, everything));
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].id.size(), 64u);
  EXPECT_TRUE(dc::valid_id(all[0].id));
  EXPECT_TRUE(dc::valid_id(all[1].id));
  EXPECT_NE(all[0].id, all[1].id);
}

// --- The whole list -------------------------------------------------------------

TEST(CheckRecommender, IdsAreUniqueUsableAndFoundComesBeforeEveryHost) {
  dc::host host;
  host.services = {service("MSSQLSERVER", "auto", "running"), service("W3SVC", "auto", "running"), service("docker", "enabled", "running")};
  host.volumes = {volume("C:\\", "fixed"), volume("c:\\", "fixed")};
  host.tasks = {task("\\A\\Job", "Job"), task("\\B\\Job", "Job")};
  const std::vector<dc::check> all = dc::recommend(host, everything);
  std::set<std::string> ids;
  bool baseline = false;
  for (const dc::check &c : all) {
    EXPECT_TRUE(dc::valid_id(c.id)) << c.id;
    EXPECT_TRUE(ids.insert(c.id).second) << c.id;
    EXPECT_FALSE(c.why.empty()) << c.id;
    EXPECT_EQ(c.interval, "5m") << c.id;
    // Once the every-host checks start, nothing found follows.
    if (baseline) {
      EXPECT_TRUE(c.baseline) << c.id;
    }
    baseline = baseline || c.baseline;
  }
  EXPECT_TRUE(baseline);
}

TEST(CheckRecommender, EveryRuleNamesWhatItIsAndASourceForItsEvents) {
  for (const dc::software_rule &r : dc::software()) {
    EXPECT_FALSE(r.what.empty());
    EXPECT_FALSE(r.services.empty()) << r.what;
    if (!r.event_ids.empty()) {
      EXPECT_FALSE(r.event_log.empty()) << r.what;
      EXPECT_FALSE(r.event_what.empty()) << r.what;
    }
  }
}
