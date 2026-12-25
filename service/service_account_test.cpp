// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <nscp/service_account.hpp>
#include <string>
#include <vector>

// Which account the service runs as, and what is said when that account cannot
// use what a command made or is not known. No Windows here: the lookup is handed in.
namespace sa = nsclient::service_account;
using kind = sa::identity::kind;

namespace {
// A machine with these accounts on it; remembers what was asked for.
struct accounts {
  std::string sid;
  std::string asked;
  sa::identity of(const std::string &start_name) {
    asked.clear();
    return sa::from_start_name(start_name, "HOST", [this](const std::string &name, std::string &out, std::string &error) {
      asked = name;
      out = sid;
      if (sid.empty()) error = "no such account";
      return !sid.empty();
    });
  }
};
const char *const user_sid = "S-1-5-21-1-2-3-1001";
}  // namespace

TEST(ServiceAccount, LocalSystemIsKnownUnderAnyOfItsNames) {
  accounts machine;
  for (const char *name : {"", "LocalSystem", "localsystem", ".\\LocalSystem", "NT AUTHORITY\\SYSTEM"}) {
    const sa::identity who = machine.of(name);
    EXPECT_EQ(who.type, kind::local_system) << name;
    EXPECT_EQ(machine.asked, "") << "looked up " << name;
  }
  // Also when the lookup is what says so.
  machine.sid = "S-1-5-18";
  EXPECT_EQ(machine.of("AUTORITE NT\\Systeme").type, kind::local_system);
}

TEST(ServiceAccount, TheBuiltInServiceAccountsAreKnownWithoutALookup) {
  // Their display names are localised; the names in a service's configuration
  // are not, and need not resolve on this machine.
  accounts machine;
  EXPECT_EQ(machine.of("NT AUTHORITY\\LocalService").sid, "S-1-5-19");
  EXPECT_EQ(machine.of("NT AUTHORITY\\NetworkService").sid, "S-1-5-20");
  EXPECT_EQ(machine.of("nt authority\\network service").sid, "S-1-5-20");
  EXPECT_EQ(machine.asked, "");
}

TEST(ServiceAccount, AnAccountOfItsOwnIsLookedUp) {
  accounts machine;
  machine.sid = user_sid;
  const sa::identity who = machine.of("CORP\\svc-nscp");
  EXPECT_EQ(who.type, kind::account);
  EXPECT_EQ(who.name, "CORP\\svc-nscp");
  EXPECT_EQ(who.sid, user_sid);
  EXPECT_EQ(machine.asked, "CORP\\svc-nscp");

  // "." is the service manager's shorthand, not a domain a lookup knows.
  EXPECT_EQ(machine.of(".\\svc").sid, user_sid);
  EXPECT_EQ(machine.asked, "HOST\\svc");

  machine.sid = "S-1-5-80-11-22-33-44-55";
  EXPECT_EQ(machine.of("NT SERVICE\\NSCP").sid, machine.sid);
}

TEST(ServiceAccount, AnAccountThatCannotBeLookedUpIsNotGuessedAt) {
  accounts machine;
  const sa::identity who = machine.of("CORP\\gone");
  EXPECT_EQ(who.type, kind::unknown);
  EXPECT_EQ(who.problem, "the service runs as CORP\\gone, which could not be looked up: no such account");
}

TEST(ServiceAccount, AWellKnownGroupIsNeverTheService) {
  // Everyone, Authenticated Users, Interactive, Users, Administrators, every
  // service, every app container, Domain Users' well-known relatives.
  for (const char *sid : {"S-1-1-0", "S-1-5-11", "S-1-5-4", "S-1-5-32-545", "S-1-5-32-544", "S-1-5-80-0", "S-1-15-2-1", "S-1-5-7", ""}) {
    EXPECT_FALSE(sa::is_service_sid(sid)) << sid;
    accounts machine;
    machine.sid = sid;
    EXPECT_EQ(machine.of("somebody").type, kind::unknown) << sid;
  }
}

TEST(ServiceAccount, TheProgramOfAService) {
  EXPECT_EQ(sa::executable_of("\"C:\\Program Files\\NSClient++\\nscp.exe\" service --run --name NSCP"), "C:\\Program Files\\NSClient++\\nscp.exe");
  EXPECT_EQ(sa::executable_of("C:\\Program Files\\NSClient++\\nscp.EXE service --run"), "C:\\Program Files\\NSClient++\\nscp.EXE");
  EXPECT_EQ(sa::executable_of("C:\\nscp\\agent"), "C:\\nscp\\agent");
  EXPECT_EQ(sa::executable_of("\"C:\\broken"), "C:\\broken");
  EXPECT_EQ(sa::executable_of("  "), "");
}

TEST(ServiceAccount, OnlyTheAgentLooksForAServiceThatRunsItsOwnProgram) {
  using choice = sa::service_choice;
  const std::string nscp = "\"C:\\Program Files\\NSClient++\\nscp.exe\" service --run --name NSCP";
  // The installer's custom actions: msiexec.exe is also the program of the
  // Windows Installer service, which is not the one asked about.
  for (const char *host :
       {"C:\\Windows\\System32\\msiexec.exe", "c:\\windows\\syswow64\\msiexec.exe", "C:\\tests\\plugins_test.exe", "C:\\x\\my-nscp.exe", ""}) {
    EXPECT_EQ(sa::choose_service(true, nscp, host), choice::by_default_name) << host;
    EXPECT_EQ(sa::choose_service(false, "", host), choice::not_installed) << host;
  }
  // The agent's own service, however its command line is written.
  for (const char *own : {"C:\\Program Files\\NSClient++\\nscp.exe", "c:\\program files\\nsclient++\\NSCP.EXE"}) {
    EXPECT_EQ(sa::choose_service(true, nscp, own), choice::by_default_name) << own;
    EXPECT_EQ(sa::choose_service(true, "c:\\PROGRAM FILES\\NSClient++\\nscp.exe service --run", own), choice::by_default_name) << own;
  }
  // The default name is another installation's, or nobody's.
  EXPECT_EQ(sa::choose_service(true, nscp, "D:\\second\\nscp.exe"), choice::by_own_program);
  EXPECT_EQ(sa::choose_service(false, "", "D:\\second\\NSCP.exe"), choice::by_own_program);

  EXPECT_TRUE(sa::is_agent_program("nscp.exe"));
  EXPECT_TRUE(sa::is_agent_program("C:/nscp/Nscp.Exe"));
  EXPECT_FALSE(sa::is_agent_program("C:\\nscp.exe\\msiexec.exe"));
}

TEST(ServiceAccount, EntriesThatMayBeForTheServiceAreNotTakenAway) {
  EXPECT_TRUE(sa::may_be_for_service(true, false, {user_sid}));
  // One account may have more than one entry, and more than one may be let in.
  EXPECT_TRUE(sa::may_be_for_service(true, false, {"S-1-5-20", "S-1-5-20"}));
  EXPECT_TRUE(sa::may_be_for_service(true, false, {user_sid, "S-1-5-20"}));

  EXPECT_FALSE(sa::may_be_for_service(true, false, {}));
  EXPECT_FALSE(sa::may_be_for_service(false, false, {user_sid})) << "somebody else's folder";
  EXPECT_FALSE(sa::may_be_for_service(true, true, {user_sid})) << "an entry that may come from the parent";
  EXPECT_FALSE(sa::may_be_for_service(true, false, {user_sid, "S-1-5-32-545"})) << "an account and everybody";
  for (const char *group : {"S-1-1-0", "S-1-5-11", "S-1-5-32-545", "S-1-3-0", "S-1-5-80-0", "<unknown sid>", ""}) {
    EXPECT_FALSE(sa::may_be_for_service(true, false, {group})) << group;
  }
}

TEST(ServiceAccount, WhatIsSaidAboutAKeptEntry) {
  EXPECT_EQ(sa::kept_entry_warning(sa::identity::unknown("no domain controller"), user_sid, "C:\\data"),
            "Could not tell which account the service runs as (no domain controller); left the entry for S-1-5-21-1-2-3-1001 on C:\\data in place");
}

TEST(ServiceAccount, AnAccountThatIsKnownIsNamedWithTheCommandThatLetsItIn) {
  accounts machine;
  machine.sid = user_sid;
  EXPECT_EQ(sa::own_account_warning(machine.of("CORP\\svc"), {{"C:\\data", true}}),
            "The service runs as CORP\\svc, which cannot use C:\\data. Fix it with: icacls \"C:\\data\" /grant \"*S-1-5-21-1-2-3-1001:(OI)(CI)M\"");
  EXPECT_EQ(sa::own_account_warning(machine.of("CORP\\svc"), {{"C:\\cert.pem", false}}),
            "The service runs as CORP\\svc, which cannot use C:\\cert.pem. Fix it with: icacls \"C:\\cert.pem\" /grant \"*S-1-5-21-1-2-3-1001:M\"");
}

TEST(ServiceAccount, TheWarningNamesThePathsTheReasonAndTheCommand) {
  const std::vector<sa::created_path> made{{"C:\\data\\storage", true}, {"C:\\data\\cert.pem", false}};
  EXPECT_EQ(sa::unknown_account_warning(sa::identity::unknown("the service NSCP is not installed"), made),
            "Could not tell which account the service runs as (the service NSCP is not installed). Unless it is LocalSystem, it cannot use "
            "C:\\data\\storage and C:\\data\\cert.pem. Fix it with: icacls \"C:\\data\\storage\" /grant \"ACCOUNT:(OI)(CI)M\" && "
            "icacls \"C:\\data\\cert.pem\" /grant \"ACCOUNT:M\" (where ACCOUNT is the service's)");
}

TEST(ServiceAccount, NothingIsSaidWhenThereIsNothingToSay) {
  accounts machine;
  machine.sid = user_sid;
  EXPECT_EQ(sa::unknown_account_warning(sa::identity::local_system(), {{"C:\\data", true}}), "");
  EXPECT_EQ(sa::unknown_account_warning(machine.of("CORP\\svc"), {{"C:\\data", true}}), "");
  EXPECT_EQ(sa::unknown_account_warning(sa::identity::unknown("why"), {}), "");
  EXPECT_EQ(sa::own_account_warning(sa::identity::local_system(), {{"C:\\data", true}}), "");
  EXPECT_EQ(sa::own_account_warning(sa::identity::unknown("why"), {{"C:\\data", true}}), "");
  EXPECT_EQ(sa::own_account_warning(machine.of("CORP\\svc"), {}), "");
}

TEST(ServiceAccount, WhatAUnixAccountCanUse) {
  // Owner, group and everybody else, each by their own bits.
  EXPECT_TRUE(sa::can_use({100, 100, 0600, false}, 100, 100, true));
  EXPECT_FALSE(sa::can_use({0, 0, 0600, false}, 100, 100, false));
  EXPECT_TRUE(sa::can_use({0, 100, 0640, false}, 100, 100, false));
  EXPECT_FALSE(sa::can_use({0, 100, 0640, false}, 100, 100, true));
  EXPECT_TRUE(sa::can_use({0, 0, 0644, false}, 100, 100, false));
  EXPECT_FALSE(sa::can_use({0, 0, 0644, false}, 100, 100, true));
  // The first that applies decides, not the widest.
  EXPECT_FALSE(sa::can_use({100, 0, 0066, false}, 100, 100, false));
  // A folder has to be entered as well.
  EXPECT_FALSE(sa::can_use({100, 0, 0600, true}, 100, 100, true));
  EXPECT_TRUE(sa::can_use({100, 0, 0700, true}, 100, 100, true));
  EXPECT_TRUE(sa::can_use({0, 0, 0600, false}, 0, 0, true));
}
