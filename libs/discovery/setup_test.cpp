// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <discovery/setup.hpp>
#include <functional>
#include <map>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <nscapi/protobuf/registry.hpp>
#include <set>
#include <string>
#include <vector>

namespace json = boost::json;
namespace ds = discovery_setup;
namespace ts = target_settings;

namespace {

// A configuration held in a map, standing in for the agent's.
struct fake_host {
  std::map<std::pair<std::string, std::string>, std::string> keys;
  // Modules the configuration loads under another name.
  std::set<std::string> aliased;

  void set(const std::string &path, const std::string &key, const std::string &value) { keys[std::make_pair(path, key)] = value; }

  ds::host host() const {
    ds::host on;
    on.current = [this](const std::string &path, const std::string &key, std::string &value) {
      const auto it = keys.find(std::make_pair(path, key));
      if (it == keys.end()) return false;
      value = it->second;
      return true;
    };
    on.hash_password = [](const std::string &password) { return "hashed(" + password + ")"; };
    on.sections = [this](const std::string &path) {
      std::set<std::string> found;
      for (const auto &k : keys) {
        if (k.first.first.compare(0, path.size() + 1, path + "/") != 0) continue;
        found.insert(k.first.first.substr(path.size() + 1, k.first.first.find('/', path.size() + 1) - path.size() - 1));
      }
      return std::vector<std::string>(found.begin(), found.end());
    };
    on.loaded = [this](const std::string &module) { return aliased.count(module) > 0; };
    return on;
  }

  void apply(const ds::plan &p) {
    for (const ds::change &c : p.changes) set(c.path, c.key, c.value);
  }
};

const ds::change *find(const ds::plan &p, const std::string &path, const std::string &key) {
  for (const ds::change &c : p.changes) {
    if (c.path == path && c.key == key) return &c;
  }
  return nullptr;
}

std::string value_of(const ds::plan &p, const std::string &path, const std::string &key) {
  const ds::change *c = find(p, path, key);
  return c == nullptr ? "<not changed>" : c->value;
}

std::string value_of(const ts::settings &all, const std::string &path, const std::string &key) {
  for (const ts::setting &s : all) {
    if (s.path == path && s.key == key) return s.value;
  }
  return "<not written>";
}

ds::proposal check(const std::string &id, const std::string &module, const std::string &command, const std::string &arguments = "",
                   const std::string &tier = "recommended", const std::string &interval = "5m") {
  ds::proposal p;
  p.id = id;
  p.module = module;
  p.command = command;
  p.arguments = arguments;
  p.tier = tier;
  p.interval = interval;
  p.why = "Because " + id + ".";
  return p;
}

std::string error_of(const std::function<void()> &call) {
  try {
    call();
  } catch (const ds::setup_error &e) {
    return e.what();
  }
  return "";
}

std::string probe_answer(const nscapi::discovery::response &response, const std::string &probe) { return response.serialize(probe); }

}  // namespace

// --- The shared target settings ---------------------------------------------

TEST(TargetSettings, NrpeWritesTheSecurePresetWithItsCertificates) {
  ts::nrpe_server o;
  o.allowed_hosts = "10.0.0.5";
  o.ca = "/etc/nscp/ca.pem";
  const ts::settings all = ts::nrpe_server_settings(o);
  EXPECT_EQ(value_of(all, "/settings/default", "allowed hosts"), "10.0.0.5");
  EXPECT_EQ(value_of(all, "/modules", "NRPEServer"), "enabled");
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "use ssl"), "true");
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "insecure"), "false");
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "allowed ciphers"), ts::nrpe_secure_ciphers);
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "verify mode"), "peer-cert");
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "ca"), "/etc/nscp/ca.pem");
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "allow arguments"), "false");
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "payload length"), "1024");
}

TEST(TargetSettings, NrpeLegacyClearsEveryCertificateKey) {
  ts::nrpe_server o;
  o.insecure = true;
  o.ca = "/etc/nscp/ca.pem";
  o.arguments = "all";
  const ts::settings all = ts::nrpe_server_settings(o);
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "insecure"), "true");
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "allowed ciphers"), ts::nrpe_insecure_ciphers);
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "ca"), "");
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "certificate"), "");
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "verify mode"), "");
  EXPECT_EQ(value_of(all, ts::nrpe_server_path, "allow nasty characters"), "true");
}

TEST(TargetSettings, NscaLeavesPortAndHostnameAloneWhenNotGiven) {
  ts::nsca_client o;
  o.address = "mon.example.com";
  o.password = "key";
  const ts::settings all = ts::nsca_client_settings(o);
  EXPECT_EQ(value_of(all, ts::nsca_target_path, "address"), "mon.example.com");
  EXPECT_EQ(value_of(all, ts::nsca_target_path, "encryption"), "aes256");
  EXPECT_EQ(value_of(all, ts::nsca_target_path, "port"), "<not written>");
  EXPECT_EQ(value_of(all, ts::nsca_client_path, "hostname"), "<not written>");
  for (const ts::setting &s : all) EXPECT_EQ(s.secret, s.key == "password") << s.key;
}

TEST(TargetSettings, CheckmkEnablesTheModulesItsAgentDumpNeeds) {
  ts::checkmk_server o;
  o.allowed_hosts = "10.0.0.5";
  const ts::settings all = ts::checkmk_server_settings(o);
  for (const char *module : {"CheckMKServer", "CheckSystem", "CheckDisk"}) EXPECT_EQ(value_of(all, "/modules", module), "enabled");
  EXPECT_EQ(value_of(all, ts::checkmk_server_path, "port"), "6556");
}

// --- Targets ----------------------------------------------------------------

TEST(SetupTargets, EveryTargetHasANameAndUniqueQuestions) {
  std::set<std::string> ids;
  for (const ds::target &t : ds::targets()) {
    EXPECT_TRUE(ids.insert(t.id).second) << t.id;
    EXPECT_FALSE(t.name.empty());
    EXPECT_FALSE(t.becomes.empty());
    std::set<std::string> questions;
    for (const ds::question &q : t.questions) EXPECT_TRUE(questions.insert(q.id).second) << t.id << "/" << q.id;
    EXPECT_EQ(t.how == ds::delivery::schedule, !t.channel.empty()) << t.id;
  }
}

TEST(SetupTargets, AnUnknownTargetNamesTheOnesThereAre) {
  const std::string error = error_of([] { ds::find_target("zabbix"); });
  EXPECT_NE(error.find("nrpe"), std::string::npos);
  EXPECT_NE(error.find("graphite"), std::string::npos);
}

TEST(SetupTargets, Icinga2IsTwoTargetsAndSaysSo) {
  const std::string error = error_of([] { ds::find_target("icinga2"); });
  EXPECT_NE(error.find("icinga2-agent"), std::string::npos);
  EXPECT_NE(error.find("icinga2-passive"), std::string::npos);
  EXPECT_EQ(ds::find_target("ICINGA2-Agent").id, "icinga2-agent");
}

// --- The plan ---------------------------------------------------------------

TEST(SetupPlan, NrpeDeliversChecksAsAliasesWithArgumentsOff) {
  fake_host config;
  ds::selection chosen;
  chosen.answers["allowed-hosts"] = "10.0.0.5";
  chosen.modules = {"CheckSystem", "CheckDisk"};
  chosen.checks = {check("cpu", "CheckSystem", "check_cpu"), check("disk_c", "CheckDisk", "check_drivesize", "drive=C:")};
  chosen.answers["tls"] = "encrypted";
  const ds::plan p = ds::make_plan(ds::find_target("nrpe"), chosen, config.host());

  EXPECT_EQ(value_of(p, "/modules", "NRPEServer"), "enabled");
  EXPECT_EQ(value_of(p, "/modules", "CheckHelpers"), "enabled");
  EXPECT_EQ(value_of(p, "/modules", "CheckDisk"), "enabled");
  EXPECT_EQ(value_of(p, "/settings/check helpers/alias", "cpu"), "check_cpu");
  EXPECT_EQ(value_of(p, "/settings/check helpers/alias", "disk_c"), "check_drivesize drive=C:");
  EXPECT_EQ(value_of(p, ts::nrpe_server_path, "allow arguments"), "false");
  EXPECT_EQ(value_of(p, ts::nrpe_server_path, "verify mode"), "none");
  EXPECT_EQ(p.checks.size(), 2u);
}

TEST(SetupPlan, NrpeCertificateModeNeedsACa) {
  fake_host config;
  ds::selection chosen;
  chosen.answers["tls"] = "certificate";
  EXPECT_NE(error_of([&] { ds::make_plan(ds::find_target("nrpe"), chosen, config.host()); }).find("ca=<file>"), std::string::npos);
  chosen.answers["ca"] = "/etc/nscp/ca.pem";
  const ds::plan p = ds::make_plan(ds::find_target("nrpe"), chosen, config.host());
  EXPECT_EQ(value_of(p, ts::nrpe_server_path, "verify mode"), "peer-cert");
  EXPECT_EQ(value_of(p, ts::nrpe_server_path, "ca"), "/etc/nscp/ca.pem");
}

TEST(SetupPlan, NrpeKeepsArgumentsTheOperatorAllowedAndSaysSo) {
  fake_host config;
  config.set(ts::nrpe_server_path, "allow arguments", "true");
  ds::selection chosen;
  chosen.answers["tls"] = "encrypted";
  const ds::plan p = ds::make_plan(ds::find_target("nrpe"), chosen, config.host());
  EXPECT_EQ(find(p, ts::nrpe_server_path, "allow arguments"), nullptr);
  bool said = false;
  for (const std::string &n : p.notes) said = said || n.find("keeps accepting arguments") != std::string::npos;
  EXPECT_TRUE(said);

  // `yes` is how the server itself reads the key: kept too, not rewritten.
  fake_host yes;
  yes.set(ts::nrpe_server_path, "allow arguments", "yes");
  yes.set(ts::nrpe_server_path, "allow nasty characters", "Yes");
  const ds::plan kept = ds::make_plan(ds::find_target("nrpe"), chosen, yes.host());
  EXPECT_EQ(value_of(kept, ts::nrpe_server_path, "allow arguments"), "true");
  EXPECT_EQ(find(kept, ts::nrpe_server_path, "allow arguments")->previous, "yes");
  EXPECT_EQ(value_of(kept, ts::nrpe_server_path, "allow nasty characters"), "true");
  EXPECT_NE(ds::to_text(kept).find("keeps accepting arguments"), std::string::npos);
}

// --- Secure unless told otherwise ----------------------------------------------

TEST(SetupPlan, NrpeWithNothingSaidIsTwoWayTlsAndALowerModeHasToBeAskedFor) {
  fake_host config;
  // Nothing said and no CA: no plan, and the error names every way on.
  const std::string error = error_of([&] { ds::make_plan(ds::find_target("nrpe"), ds::selection(), config.host()); });
  EXPECT_NE(error.find("--set ca=<file>"), std::string::npos);
  EXPECT_NE(error.find("--set tls=encrypted"), std::string::npos);
  EXPECT_NE(error.find("--set tls=legacy"), std::string::npos);

  // A CA and nothing else: callers are verified.
  ds::selection chosen;
  chosen.answers["ca"] = "/etc/nscp/ca.pem";
  const ds::plan p = ds::make_plan(ds::find_target("nrpe"), chosen, config.host());
  EXPECT_EQ(value_of(p, ts::nrpe_server_path, "verify mode"), "peer-cert");
  EXPECT_EQ(value_of(p, ts::nrpe_server_path, "insecure"), "false");
  for (const std::string &n : p.notes) EXPECT_EQ(n.find("tls="), std::string::npos) << n;

  // The lower modes work when named, and the plan says what they are.
  ds::selection legacy;
  legacy.answers["tls"] = "legacy";
  const ds::plan old = ds::make_plan(ds::find_target("nrpe"), legacy, config.host());
  EXPECT_EQ(value_of(old, ts::nrpe_server_path, "insecure"), "true");
  EXPECT_NE(ds::to_text(old).find("nobody is verified"), std::string::npos);
}

TEST(SetupPlan, NrpeRunAgainKeepsTheModeTheHostWasSetUpIn) {
  for (const std::string mode : {"certificate", "encrypted", "legacy"}) {
    fake_host config;
    ds::selection first;
    first.answers["tls"] = mode;
    if (mode == "certificate") first.answers["ca"] = "/etc/nscp/ca.pem";
    config.apply(ds::make_plan(ds::find_target("nrpe"), first, config.host()));
    // Run again to add a check, naming no mode: nothing about TLS changes.
    ds::selection again;
    again.checks = {check("cpu", "CheckSystem", "check_cpu")};
    const ds::plan p = ds::make_plan(ds::find_target("nrpe"), again, config.host());
    for (const ds::change &c : p.changes) EXPECT_NE(c.path, std::string(ts::nrpe_server_path)) << mode << ": " << c.key;
    EXPECT_NE(find(p, "/settings/check helpers/alias", "cpu"), nullptr) << mode;
  }
  // As `nscp nrpe install` leaves it: verify mode peer-cert.
  fake_host installed;
  installed.set(ts::nrpe_server_path, "verify mode", "peer-cert");
  installed.set(ts::nrpe_server_path, "ca", "/etc/nscp/ca.pem");
  const ds::plan p = ds::make_plan(ds::find_target("nrpe"), ds::selection(), installed.host());
  EXPECT_EQ(find(p, ts::nrpe_server_path, "verify mode"), nullptr);
  EXPECT_EQ(find(p, ts::nrpe_server_path, "ca"), nullptr);
  std::string mode;
  const ds::target &nrpe = ds::find_target("nrpe");
  EXPECT_TRUE(ds::configured(nrpe, nrpe.questions[2], installed.host(), mode));
  EXPECT_EQ(mode, "certificate");
  EXPECT_FALSE(ds::configured(nrpe, nrpe.questions[2], fake_host().host(), mode));
}

TEST(SetupPlan, NscaNeedsAPasswordUnlessNoEncryptionIsAskedFor) {
  fake_host config;
  ds::selection chosen;
  chosen.answers["address"] = "mon.example.com";
  const std::string error = error_of([&] { ds::make_plan(ds::find_target("nsca"), chosen, config.host()); });
  EXPECT_NE(error.find("--set password="), std::string::npos);
  EXPECT_NE(error.find("--set encryption=none"), std::string::npos);
  chosen.answers["encryption"] = "none";
  const ds::plan p = ds::make_plan(ds::find_target("nsca"), chosen, config.host());
  EXPECT_EQ(value_of(p, ts::nsca_target_path, "encryption"), "none");
  EXPECT_NE(ds::to_text(p).find("sent unencrypted"), std::string::npos);
}

TEST(SetupPlan, AnHttpUrlIsSaidToBeUnencrypted) {
  fake_host config;
  ds::selection nrdp;
  nrdp.answers = {{"address", "http://mon.example.com/nrdp/"}, {"token", "t"}};
  EXPECT_NE(ds::to_text(ds::make_plan(ds::find_target("nrdp"), nrdp, config.host())).find("sent unencrypted"), std::string::npos);
  nrdp.answers["address"] = "https://mon.example.com/nrdp/";
  EXPECT_EQ(ds::to_text(ds::make_plan(ds::find_target("nrdp"), nrdp, config.host())).find("sent unencrypted"), std::string::npos);
}

TEST(SetupPlan, APassiveTargetDeliversChecksAsScheduleEntriesOnItsChannel) {
  fake_host config;
  ds::selection chosen;
  chosen.answers["address"] = "mon.example.com";
  chosen.answers["password"] = "key";
  chosen.checks = {check("cpu", "CheckSystem", "check_cpu"), check("os_updates", "CheckSystem", "check_os_updates", "", "optional", "6h")};
  const ds::plan p = ds::make_plan(ds::find_target("nsca"), chosen, config.host());

  EXPECT_EQ(value_of(p, "/modules", "NSCAClient"), "enabled");
  EXPECT_EQ(value_of(p, "/modules", "Scheduler"), "enabled");
  EXPECT_EQ(value_of(p, "/settings/scheduler/schedules/cpu", "command"), "check_cpu");
  EXPECT_EQ(value_of(p, "/settings/scheduler/schedules/cpu", "interval"), "5m");
  EXPECT_EQ(value_of(p, "/settings/scheduler/schedules/cpu", "channel"), "NSCA");
  EXPECT_EQ(value_of(p, "/settings/scheduler/schedules/os_updates", "interval"), "6h");
}

TEST(SetupPlan, AMissingAnswerIsNamedWithHowToGiveIt) {
  fake_host config;
  const std::string error = error_of([&] { ds::make_plan(ds::find_target("nsca"), ds::selection(), config.host()); });
  EXPECT_NE(error.find("--set address="), std::string::npos);
  // Optional ones are not asked for.
  EXPECT_EQ(error.find("--set port="), std::string::npos);
}

TEST(SetupPlan, AnAnswerNoQuestionAsksForIsRefused) {
  fake_host config;
  ds::selection chosen;
  chosen.answers["server"] = "mon.example.com";
  const std::string error = error_of([&] { ds::make_plan(ds::find_target("nsca"), chosen, config.host()); });
  EXPECT_NE(error.find("server"), std::string::npos);
  EXPECT_NE(error.find("address"), std::string::npos);
}

TEST(SetupPlan, ApplyingAPlanTwiceChangesNothingTheSecondTime) {
  fake_host config;
  ds::selection chosen;
  chosen.answers["address"] = "mon.example.com";
  chosen.answers["password"] = "key";
  chosen.modules = {"CheckSystem"};
  chosen.checks = {check("cpu", "CheckSystem", "check_cpu")};
  const ds::plan first = ds::make_plan(ds::find_target("nsca"), chosen, config.host());
  EXPECT_FALSE(first.changes.empty());
  config.apply(first);

  // The second run names nothing: the answers are read back.
  ds::selection again;
  again.modules = chosen.modules;
  again.checks = chosen.checks;
  const ds::plan second = ds::make_plan(ds::find_target("nsca"), again, config.host());
  EXPECT_TRUE(second.changes.empty()) << ds::to_text(second);
}

TEST(SetupPlan, AChangedValueCarriesWhatItReplaces) {
  fake_host config;
  config.set(ts::nsca_target_path, "address", "old.example.com");
  ds::selection chosen;
  chosen.answers["address"] = "new.example.com";
  chosen.answers["password"] = "key";
  const ds::plan p = ds::make_plan(ds::find_target("nsca"), chosen, config.host());
  const ds::change *c = find(p, ts::nsca_target_path, "address");
  ASSERT_NE(c, nullptr);
  EXPECT_TRUE(c->replaces);
  EXPECT_EQ(c->previous, "old.example.com");
  EXPECT_NE(ds::to_text(p).find("~ address = new.example.com (was: old.example.com)"), std::string::npos);
}

TEST(SetupPlan, AModuleTheConfigurationDisablesIsLeftAloneWithItsChecks) {
  fake_host config;
  config.set("/modules", "CheckDisk", "disabled");
  config.set("/modules", "CheckSystem", "1");
  ds::selection chosen;
  chosen.modules = {"CheckDisk", "CheckSystem"};
  chosen.checks = {check("disk_c", "CheckDisk", "check_drivesize", "drive=C:"), check("cpu", "CheckSystem", "check_cpu")};
  chosen.answers["tls"] = "encrypted";
  const ds::plan p = ds::make_plan(ds::find_target("nrpe"), chosen, config.host());
  EXPECT_EQ(find(p, "/modules", "CheckDisk"), nullptr);
  // `1` already enables it: not rewritten as `enabled`.
  EXPECT_EQ(find(p, "/modules", "CheckSystem"), nullptr);
  EXPECT_EQ(find(p, "/settings/check helpers/alias", "disk_c"), nullptr);
  EXPECT_NE(find(p, "/settings/check helpers/alias", "cpu"), nullptr);
  ASSERT_EQ(p.checks.size(), 1u);
  EXPECT_NE(ds::to_text(p).find("CheckDisk is left alone"), std::string::npos);
}

TEST(SetupPlan, AModuleTheTargetNeedsIsEnabledAndSaidNotLeftAlone) {
  fake_host config;
  config.set("/modules", "CheckDisk", "disabled");
  ds::selection chosen;
  chosen.answers["allowed-hosts"] = "10.0.0.5";
  // Also picked as a check module: still one story, not two.
  chosen.modules = {"CheckDisk"};
  const ds::plan p = ds::make_plan(ds::find_target("checkmk"), chosen, config.host());
  EXPECT_EQ(value_of(p, "/modules", "CheckDisk"), "enabled");
  const std::string text = ds::to_text(p);
  EXPECT_EQ(text.find("left alone"), std::string::npos);
  EXPECT_NE(text.find("CheckDisk is enabled, though the configuration says \"CheckDisk = disabled\""), std::string::npos);
}

TEST(SetupPlan, AModuleLoadedUnderAnAliasIsNotEnabledASecondTime) {
  fake_host config;
  config.set("/modules", "sched", "Scheduler");
  config.aliased = {"Scheduler"};
  ds::selection chosen;
  chosen.answers = {{"address", "mon.example.com"}, {"password", "key"}};
  const ds::plan p = ds::make_plan(ds::find_target("nsca"), chosen, config.host());
  EXPECT_EQ(find(p, "/modules", "Scheduler"), nullptr);
  EXPECT_EQ(value_of(p, "/modules", "NSCAClient"), "enabled");
}

TEST(SetupPlan, PrometheusRunAgainFindsTheScrapeUserItMade) {
  fake_host config;
  ds::selection first;
  first.answers = {{"user", "scraper"}, {"password", "x"}};
  config.apply(ds::make_plan(ds::find_target("prometheus"), first, config.host()));
  const ds::plan again = ds::make_plan(ds::find_target("prometheus"), ds::selection(), config.host());
  EXPECT_TRUE(again.changes.empty());
  // A new password goes to that user, not to a second one.
  ds::selection changed;
  changed.answers["password"] = "y";
  const ds::plan p = ds::make_plan(ds::find_target("prometheus"), changed, config.host());
  EXPECT_EQ(value_of(p, "/settings/WEB/server/users/scraper", "password"), "hashed(y)");
  EXPECT_EQ(find(p, "/settings/WEB/server/users/prometheus", "role"), nullptr);
}

TEST(SetupPlan, SecretsAreNeverShown) {
  fake_host config;
  config.set(ts::nsca_target_path, "password", "old-key");
  ds::selection chosen;
  chosen.answers["address"] = "mon.example.com";
  chosen.answers["password"] = "s3cret-key";
  const ds::plan p = ds::make_plan(ds::find_target("nsca"), chosen, config.host());
  ASSERT_NE(find(p, ts::nsca_target_path, "password"), nullptr);
  EXPECT_EQ(value_of(p, ts::nsca_target_path, "password"), "s3cret-key");
  for (const std::string &shown : {ds::to_text(p), ds::to_json(p)}) {
    EXPECT_EQ(shown.find("s3cret-key"), std::string::npos);
    EXPECT_EQ(shown.find("old-key"), std::string::npos);
    EXPECT_NE(shown.find("***"), std::string::npos);
  }
}

TEST(SetupPlan, PrometheusAddsAScrapeUserWithTheMetricsRoleAndAHashedPassword) {
  fake_host config;
  ds::selection chosen;
  chosen.answers["password"] = "scrape-me";
  chosen.checks = {check("cpu", "CheckSystem", "check_cpu")};
  const ds::plan p = ds::make_plan(ds::find_target("prometheus"), chosen, config.host());
  EXPECT_EQ(value_of(p, "/modules", "WEBServer"), "enabled");
  EXPECT_EQ(value_of(p, "/settings/WEB/server/users/prometheus", "role"), "metrics");
  EXPECT_EQ(value_of(p, "/settings/WEB/server/users/prometheus", "password"), "hashed(scrape-me)");
  // Scraped, so no check is delivered one by one - and the plan says so.
  EXPECT_TRUE(p.checks.empty());
  EXPECT_NE(ds::to_text(p).find("takes no checks one by one"), std::string::npos);

  // Without a password the second time, the stored hash is kept as it is.
  config.apply(p);
  const ds::plan second = ds::make_plan(ds::find_target("prometheus"), ds::selection(), config.host());
  EXPECT_TRUE(second.changes.empty()) << ds::to_text(second);
}

TEST(SetupPlan, PrometheusNeedsAPasswordForANewUser) {
  fake_host config;
  EXPECT_NE(error_of([&] { ds::make_plan(ds::find_target("prometheus"), ds::selection(), config.host()); }).find("--set password="), std::string::npos);
}

TEST(SetupPlan, TheOtherTargetsDeliverWhereTheirModuleReads) {
  fake_host config;
  ds::selection agent;
  agent.answers["parent-host"] = "icinga.example.com";
  agent.answers["parent-endpoint"] = "icinga-master";
  agent.checks = {check("cpu", "CheckSystem", "check_cpu")};
  const ds::plan a = ds::make_plan(ds::find_target("icinga2-agent"), agent, config.host());
  EXPECT_EQ(value_of(a, ts::icinga_agent_commands_path, "cpu"), "check_cpu");
  EXPECT_EQ(value_of(a, ts::icinga_agent_path, "parent port"), "5665");

  ds::selection op5;
  op5.answers = {{"server", "https://op5.example.com"}, {"user", "monitor"}, {"password", "pw"}};
  op5.checks = {check("cpu", "CheckSystem", "check_cpu")};
  const ds::plan o = ds::make_plan(ds::find_target("op5"), op5, config.host());
  EXPECT_EQ(value_of(o, ts::op5_checks_path, "cpu"), "check_cpu");
  EXPECT_EQ(value_of(o, "/modules", "Op5Client"), "enabled");
  EXPECT_EQ(value_of(o, ts::op5_path, "interval"), "5m");

  ds::selection passive;
  passive.answers = {{"address", "icinga.example.com"}, {"username", "nscp"}, {"password", "pw"}};
  const ds::plan i = ds::make_plan(ds::find_target("icinga2-passive"), passive, config.host());
  EXPECT_EQ(value_of(i, ts::icinga_target_path, "ensure objects"), "true");

  ds::selection graphite;
  graphite.answers["address"] = "graphite.example.com";
  graphite.checks = {check("cpu", "CheckSystem", "check_cpu")};
  const ds::plan g = ds::make_plan(ds::find_target("graphite"), graphite, config.host());
  EXPECT_EQ(value_of(g, "/settings/scheduler/schedules/cpu", "channel"), "GRAPHITE");
}

TEST(SetupPlan, JsonNamesTheTargetTheChecksAndEveryChange) {
  fake_host config;
  ds::selection chosen;
  chosen.answers["allowed-hosts"] = "10.0.0.5";
  chosen.answers["tls"] = "encrypted";
  chosen.checks = {check("cpu", "CheckSystem", "check_cpu")};
  const json::object root = json::parse(ds::to_json(ds::make_plan(ds::find_target("nrpe"), chosen, config.host()))).as_object();
  EXPECT_EQ(root.at("target").as_object().at("id").as_string(), "nrpe");
  ASSERT_EQ(root.at("checks").as_array().size(), 1u);
  EXPECT_EQ(root.at("checks").as_array()[0].as_object().at("why").as_string(), "Because cpu.");
  bool alias = false;
  for (const json::value &c : root.at("changes").as_array()) {
    const json::object &change = c.as_object();
    alias = alias || (change.at("path").as_string() == "/settings/check helpers/alias" && change.at("key").as_string() == "cpu");
    EXPECT_FALSE(change.contains("previous"));
  }
  EXPECT_TRUE(alias);
  EXPECT_TRUE(root.at("notes").is_array());
}

// --- Proposals --------------------------------------------------------------

TEST(SetupProposals, SelectingWhatWasFoundByNameOrNotAtAll) {
  ds::proposals all;
  ds::proposal every = check("cpu", "CheckSystem", "check_cpu", "", "optional");
  every.baseline = true;
  all.found = {check("disk_c", "CheckDisk", "check_drivesize", "drive=C:"), check("disk_e", "CheckDisk", "check_drivesize", "drive=E:", "optional"), every};
  const std::vector<ds::proposal> preselected = ds::select(all, "recommended");
  ASSERT_EQ(preselected.size(), 1u);
  EXPECT_EQ(preselected[0].id, "disk_c");
  EXPECT_EQ(ds::select(all, "").size(), 1u);
  EXPECT_EQ(ds::select(all, "found").size(), 2u);
  EXPECT_EQ(ds::select(all, "all").size(), 3u);
  EXPECT_TRUE(ds::select(all, "none").empty());
  // A check every host is offered is added by naming it.
  const std::vector<ds::proposal> named = ds::select(all, "cpu, disk_c,cpu");
  ASSERT_EQ(named.size(), 2u);
  EXPECT_EQ(named[0].id, "cpu");
  EXPECT_NE(error_of([&] { ds::select(all, "cpu,disk_z"); }).find("disk_z"), std::string::npos);
}

// --- Server-side definitions ------------------------------------------------

namespace {
ds::reader reader_of(const fake_host &config) {
  ds::reader from;
  from.keys = [&config](const std::string &path) {
    std::vector<std::string> out;
    for (const auto &k : config.keys) {
      if (k.first.first == path) out.push_back(k.first.second);
    }
    return out;
  };
  from.sections = [&config](const std::string &path) {
    std::set<std::string> seen;
    std::vector<std::string> out;
    for (const auto &k : config.keys) {
      if (k.first.first.compare(0, path.size() + 1, path + "/") != 0) continue;
      const std::string child = k.first.first.substr(path.size() + 1);
      if (child.find('/') == std::string::npos && seen.insert(child).second) out.push_back(child);
    }
    return out;
  };
  from.get = [&config](const std::string &path, const std::string &key, const std::string &fallback) {
    const auto it = config.keys.find(std::make_pair(path, key));
    return it == config.keys.end() || it->second.empty() ? fallback : it->second;
  };
  return from;
}
}  // namespace

TEST(SetupExport, NrpeExportsOneServicePerAlias) {
  fake_host config;
  config.set("/settings/check helpers/alias", "cpu", "check_cpu");
  config.set("/settings/check helpers/alias", "disk_c", "check_drivesize drive=C:");
  const ds::target to = ds::find_target("nrpe");
  const std::string text = ds::export_definitions(to, ds::read_delivered(to, reader_of(config), "web01"));
  EXPECT_NE(text.find("host_name               web01"), std::string::npos);
  EXPECT_NE(text.find("check_command           check_nrpe!cpu"), std::string::npos);
  EXPECT_NE(text.find("check_command           check_nrpe!disk_c"), std::string::npos);
}

TEST(SetupExport, APassiveTargetExportsItsOwnSchedulesWithFreshnessFromTheInterval) {
  fake_host config;
  config.set("/settings/scheduler/schedules/cpu", "command", "check_cpu");
  config.set("/settings/scheduler/schedules/cpu", "interval", "5m");
  config.set("/settings/scheduler/schedules/cpu", "channel", "NSCA");
  config.set("/settings/scheduler/schedules/perf", "command", "check_cpu");
  config.set("/settings/scheduler/schedules/perf", "channel", "GRAPHITE");
  config.set("/settings/scheduler/schedules/default", "interval", "1h");
  // No channel of its own: the default one, which is NSCA.
  config.set("/settings/scheduler/schedules/uptime", "command", "check_uptime");
  const ds::target to = ds::find_target("nsca");
  const ds::delivered what = ds::read_delivered(to, reader_of(config), "web01");
  ASSERT_EQ(what.checks.size(), 2u);
  const std::string text = ds::export_definitions(to, what);
  EXPECT_NE(text.find("service_description     cpu"), std::string::npos);
  EXPECT_NE(text.find("freshness_threshold     600"), std::string::npos);
  EXPECT_NE(text.find("freshness_threshold     7200"), std::string::npos);
  EXPECT_EQ(text.find("perf"), std::string::npos);
  EXPECT_NE(text.find("passive_checks_enabled  1"), std::string::npos);
}

TEST(SetupExport, PrometheusExportsAScrapeJobForTheMetricsUser) {
  fake_host config;
  config.set("/settings/WEB/server", "port", "9443");
  config.set("/settings/WEB/server/users/admin", "role", "full");
  config.set("/settings/WEB/server/users/scraper", "role", "metrics");
  const ds::target to = ds::find_target("prometheus");
  const std::string text = ds::export_definitions(to, ds::read_delivered(to, reader_of(config), "web01"));
  EXPECT_NE(text.find("metrics_path: /api/v2/openmetrics"), std::string::npos);
  EXPECT_NE(text.find("username: scraper"), std::string::npos);
  EXPECT_NE(text.find("web01:9443"), std::string::npos);
}

TEST(SetupExport, ATargetThatNeedsNothingSaysSoAndAnEmptyOneSaysHowToFillIt) {
  fake_host config;
  const ds::target passive = ds::find_target("icinga2-passive");
  EXPECT_NE(ds::export_definitions(passive, ds::read_delivered(passive, reader_of(config), "web01")).find("creates the host"), std::string::npos);
  const ds::target nrpe = ds::find_target("nrpe");
  EXPECT_NE(ds::export_definitions(nrpe, ds::read_delivered(nrpe, reader_of(config), "web01")).find("nscp setup --target nrpe"), std::string::npos);
}

TEST(SetupExport, TheIcingaAgentExportsACommandAndAServicePerCheck) {
  fake_host config;
  config.set("/settings/Icinga/agent/commands", "cpu", "check_cpu");
  config.set("/settings/Icinga/agent", "endpoint name", "web01.example.com");
  const ds::target to = ds::find_target("icinga2-agent");
  const std::string text = ds::export_definitions(to, ds::read_delivered(to, reader_of(config), "web01"));
  EXPECT_NE(text.find("object CheckCommand \"cpu\""), std::string::npos);
  EXPECT_NE(text.find("command_endpoint = \"web01.example.com\""), std::string::npos);
}
