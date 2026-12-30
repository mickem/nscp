// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_os_updates.h"

#include <gtest/gtest.h>

#include <string>

using os_updates::filter_obj;

// ============================================================================
// filter_obj basic behavior
// ============================================================================

TEST(CheckOsUpdates, filter_obj_defaults) {
  filter_obj obj;
  EXPECT_EQ(obj.count, 0);
  EXPECT_EQ(obj.security, 0);
  EXPECT_EQ(obj.manager, "");
  EXPECT_TRUE(obj.packages.empty());
  EXPECT_EQ(obj.show(), "no updates available");
}

TEST(CheckOsUpdates, filter_obj_show_with_updates) {
  filter_obj obj;
  obj.count = 5;
  obj.security = 2;
  EXPECT_EQ(obj.show(), "5 updates available (2 security)");
}

TEST(CheckOsUpdates, filter_obj_show_no_security) {
  filter_obj obj;
  obj.count = 3;
  obj.security = 0;
  EXPECT_EQ(obj.show(), "3 updates available");
}

TEST(CheckOsUpdates, filter_obj_packages_string) {
  filter_obj obj;
  obj.packages.push_back(os_updates::package_update("a", "1", "src", false));
  obj.packages.push_back(os_updates::package_update("b", "2", "src", true));
  EXPECT_EQ(obj.get_packages(), "a, b");
}

// ============================================================================
// apt parser
// ============================================================================

TEST(CheckOsUpdates, parse_apt_empty) {
  filter_obj obj = os_updates::parse_apt_output("");
  EXPECT_EQ(obj.manager, "apt");
  EXPECT_EQ(obj.count, 0);
  EXPECT_EQ(obj.security, 0);
}

TEST(CheckOsUpdates, parse_apt_listing_only) {
  filter_obj obj = os_updates::parse_apt_output("Listing... Done\n");
  EXPECT_EQ(obj.count, 0);
}

TEST(CheckOsUpdates, parse_apt_basic) {
  std::string output =
      "Listing... Done\n"
      "curl/jammy-updates,jammy-updates 7.81.0-1ubuntu1.16 amd64 [upgradable from: 7.81.0-1ubuntu1.15]\n"
      "openssl/jammy-security,jammy-security 3.0.2-0ubuntu1.18 amd64 [upgradable from: 3.0.2-0ubuntu1.17]\n"
      "python3/jammy-updates,jammy-updates 3.10.6-1~22.04 amd64 [upgradable from: 3.10.4-0ubuntu2]\n";
  filter_obj obj = os_updates::parse_apt_output(output);
  EXPECT_EQ(obj.manager, "apt");
  EXPECT_EQ(obj.count, 3);
  EXPECT_EQ(obj.security, 1);
  ASSERT_EQ(obj.packages.size(), 3u);
  EXPECT_EQ(obj.packages[0].name, "curl");
  EXPECT_EQ(obj.packages[0].version, "7.81.0-1ubuntu1.16");
  EXPECT_FALSE(obj.packages[0].security);
  EXPECT_EQ(obj.packages[1].name, "openssl");
  EXPECT_TRUE(obj.packages[1].security);
  EXPECT_EQ(obj.packages[2].name, "python3");
  EXPECT_FALSE(obj.packages[2].security);
}

TEST(CheckOsUpdates, parse_apt_skips_warnings) {
  std::string output =
      "WARNING: apt does not have a stable CLI interface.\n"
      "Listing...\n"
      "vim/jammy-security 9.0 amd64 [upgradable from: 8.2]\n";
  filter_obj obj = os_updates::parse_apt_output(output);
  EXPECT_EQ(obj.count, 1);
  EXPECT_EQ(obj.security, 1);
}

// ============================================================================
// dnf/yum parser
// ============================================================================

TEST(CheckOsUpdates, parse_dnf_empty) {
  filter_obj obj = os_updates::parse_dnf_output("");
  EXPECT_EQ(obj.manager, "dnf");
  EXPECT_EQ(obj.count, 0);
}

TEST(CheckOsUpdates, parse_dnf_basic) {
  std::string output =
      "Last metadata expiration check: 0:10:42 ago on Mon Jan 01 12:00:00 2024.\n"
      "\n"
      "kernel.x86_64                  5.14.0-362.18.1.el9_3   baseos\n"
      "openssl.x86_64                 1:3.0.7-25.el9_3        rhel-9-security\n"
      "vim-common.x86_64              2:8.2.2637-20.el9_1     appstream\n";
  filter_obj obj = os_updates::parse_dnf_output(output);
  EXPECT_EQ(obj.manager, "dnf");
  EXPECT_EQ(obj.count, 3);
  EXPECT_EQ(obj.security, 1);
  ASSERT_EQ(obj.packages.size(), 3u);
  EXPECT_EQ(obj.packages[0].name, "kernel");
  EXPECT_EQ(obj.packages[0].version, "5.14.0-362.18.1.el9_3");
  EXPECT_EQ(obj.packages[0].source, "baseos");
  EXPECT_FALSE(obj.packages[0].security);
  EXPECT_EQ(obj.packages[1].name, "openssl");
  EXPECT_TRUE(obj.packages[1].security);
}

TEST(CheckOsUpdates, parse_dnf_skips_obsoletes_section) {
  std::string output =
      "kernel.x86_64                  5.14.0-362.18.1.el9_3   baseos\n"
      "Obsoleting Packages\n"
      "  oldpkg.x86_64                  1.0-1.el9               baseos\n"
      "      replacing oldpkg-thing.x86_64 0.9-1.el9\n";
  filter_obj obj = os_updates::parse_dnf_output(output);
  EXPECT_EQ(obj.count, 1);
  ASSERT_EQ(obj.packages.size(), 1u);
  EXPECT_EQ(obj.packages[0].name, "kernel");
}

// ============================================================================
// zypper parser
// ============================================================================

TEST(CheckOsUpdates, parse_zypper_basic) {
  std::string output =
      "S | Repository                 | Name        | Current Version | Available Version | Arch\n"
      "--+----------------------------+-------------+-----------------+-------------------+------\n"
      "v | SLES15-SP4-Updates         | curl        | 7.79.1-150400.4 | 7.79.1-150400.5   | x86_64\n"
      "v | SLES15-SP4-Security        | openssl     | 1.1.1l-150400.7 | 1.1.1l-150400.8   | x86_64\n";
  filter_obj obj = os_updates::parse_zypper_output(output);
  EXPECT_EQ(obj.manager, "zypper");
  EXPECT_EQ(obj.count, 2);
  // Both rows have repo names containing "Updates" or "Security" -> security flag set
  EXPECT_EQ(obj.security, 2);
  ASSERT_EQ(obj.packages.size(), 2u);
  EXPECT_EQ(obj.packages[0].name, "curl");
  EXPECT_EQ(obj.packages[1].name, "openssl");
}

TEST(CheckOsUpdates, parse_zypper_empty) {
  filter_obj obj = os_updates::parse_zypper_output("");
  EXPECT_EQ(obj.count, 0);
}

// ============================================================================
// pacman parser
// ============================================================================

TEST(CheckOsUpdates, parse_pacman_basic) {
  std::string output =
      "linux 6.6.7.arch1-1 -> 6.6.8.arch1-1\n"
      "openssl 3.2.0-1 -> 3.2.0-2\n";
  filter_obj obj = os_updates::parse_pacman_output(output);
  EXPECT_EQ(obj.manager, "pacman");
  EXPECT_EQ(obj.count, 2);
  EXPECT_EQ(obj.security, 0);  // pacman has no security distinction
  ASSERT_EQ(obj.packages.size(), 2u);
  EXPECT_EQ(obj.packages[0].name, "linux");
  EXPECT_EQ(obj.packages[0].version, "6.6.8.arch1-1");
  EXPECT_EQ(obj.packages[1].name, "openssl");
  EXPECT_EQ(obj.packages[1].version, "3.2.0-2");
}

TEST(CheckOsUpdates, parse_pacman_empty) {
  filter_obj obj = os_updates::parse_pacman_output("");
  EXPECT_EQ(obj.count, 0);
}

// ============================================================================
// fetch_updates dispatch with an injected exec function
// ============================================================================

TEST(CheckOsUpdates, fetch_updates_unknown_manager) {
  filter_obj obj = os_updates::fetch_updates("", [](const std::string &) -> std::string { return ""; });
  EXPECT_EQ(obj.manager, "none");
  EXPECT_EQ(obj.count, 0);
}

TEST(CheckOsUpdates, fetch_updates_dispatches_to_apt) {
  std::string captured_cmd;
  auto fake_exec = [&](const std::string &cmd) -> std::string {
    captured_cmd = cmd;
    return "Listing...\nvim/jammy-security 9.0 amd64 [upgradable from: 8.2]\n";
  };
  filter_obj obj = os_updates::fetch_updates("apt", fake_exec);
  EXPECT_NE(captured_cmd.find("apt list"), std::string::npos);
  EXPECT_EQ(obj.manager, "apt");
  EXPECT_EQ(obj.count, 1);
  EXPECT_EQ(obj.security, 1);
}

TEST(CheckOsUpdates, fetch_updates_dispatches_to_yum) {
  auto fake_exec = [](const std::string &) -> std::string { return "kernel.x86_64                  5.14.0-1   baseos\n"; };
  filter_obj obj = os_updates::fetch_updates("yum", fake_exec);
  EXPECT_EQ(obj.manager, "yum");
  EXPECT_EQ(obj.count, 1);
}

TEST(CheckOsUpdates, fetch_updates_dispatches_to_pacman) {
  auto fake_exec = [](const std::string &) -> std::string { return "linux 6.0 -> 6.1\n"; };
  filter_obj obj = os_updates::fetch_updates("pacman", fake_exec);
  EXPECT_EQ(obj.manager, "pacman");
  EXPECT_EQ(obj.count, 1);
}

// ============================================================================
// detect_manager - smoke test (doesn't assert any specific manager since the
// runner environment varies).
// ============================================================================

TEST(CheckOsUpdates, detect_manager_returns_known_or_empty) {
  std::string mgr = os_updates::detect_manager();
  if (!mgr.empty()) {
    EXPECT_TRUE(mgr == "apt" || mgr == "dnf" || mgr == "yum" || mgr == "zypper" || mgr == "pacman" || mgr == "softwareupdate") << "got: " << mgr;
  }
}

// ============================================================================
// macOS: the cached list and softwareupdate --list
// ============================================================================

namespace {
plist::value recommended(const std::string &name, const std::string &version, const std::string &identifier) {
  plist::value u;
  u.kind = plist::value::dict;
  u.members["Display Name"] = plist::value::make_string(name);
  u.members["Display Version"] = plist::value::make_string(version);
  u.members["Identifier"] = plist::value::make_string(identifier);
  u.members["Product Key"] = plist::value::make_string("062-00001");
  return u;
}
}  // namespace

TEST(CheckOsUpdates, parse_software_update_plist) {
  plist::value root;
  root.kind = plist::value::dict;
  root.members["LastSuccessfulDate"] = plist::value::make_date(1718000000);
  plist::value list;
  list.kind = plist::value::array;
  list.items.push_back(recommended("macOS Sonoma 14.5", "14.5", "MSU_UPDATE_23F79_patch_14.5"));
  list.items.push_back(recommended("Background Security Improvement", "14.5 (a)", "MSU_UPDATE_BSI"));
  list.items.push_back(recommended("Command Line Tools for Xcode", "15.3", "Command Line Tools for Xcode-15.3"));
  root.members["RecommendedUpdates"] = list;

  const os_updates::filter_obj obj = os_updates::parse_software_update_plist(root);
  EXPECT_EQ(obj.manager, "softwareupdate");
  EXPECT_EQ(obj.count, 3);
  EXPECT_EQ(obj.security, 1);
  EXPECT_EQ(obj.last_checked, 1718000000);
  ASSERT_TRUE(obj.get_last_checked());
  EXPECT_EQ(obj.packages[0].name, "macOS Sonoma 14.5");
  EXPECT_EQ(obj.packages[0].version, "14.5");
  EXPECT_FALSE(obj.packages[0].security);
  EXPECT_TRUE(obj.packages[1].security);
}

TEST(CheckOsUpdates, parse_software_update_plist_without_updates) {
  plist::value root;
  root.kind = plist::value::dict;
  root.members["LastSuccessfulDate"] = plist::value::make_date(1718000000);
  const os_updates::filter_obj obj = os_updates::parse_software_update_plist(root);
  EXPECT_EQ(obj.count, 0);
  EXPECT_EQ(obj.last_checked, 1718000000);
}

TEST(CheckOsUpdates, last_checked_is_unknown_on_linux_managers) {
  EXPECT_FALSE(os_updates::parse_apt_output("Listing... Done\n").get_last_checked());
}

TEST(CheckOsUpdates, parse_softwareupdate_output) {
  const std::string out =
      "Software Update Tool\n"
      "\n"
      "Finding available software\n"
      "Software Update found the following new or updated software:\n"
      "* Label: macOS Sonoma 14.5-23F79\n"
      "\tTitle: macOS Sonoma 14.5, Version: 14.5, Size: 6834924KiB, Recommended: YES, Action: restart, \n"
      "* Label: Rapid Security Response 14.5 (a)-23F79a\n"
      "\tTitle: Rapid Security Response 14.5 (a), Version: 14.5 (a), Size: 102400KiB, Recommended: YES, Action: restart, \n"
      "* Label: Command Line Tools for Xcode-15.3\n"
      "\tTitle: Command Line Tools for Xcode, Version: 15.3, Size: 751430KiB, Recommended: YES, \n";
  const os_updates::filter_obj obj = os_updates::parse_softwareupdate_output(out);
  EXPECT_EQ(obj.manager, "softwareupdate");
  ASSERT_EQ(obj.count, 3);
  EXPECT_EQ(obj.security, 1);
  EXPECT_EQ(obj.packages[0].name, "macOS Sonoma 14.5");
  EXPECT_EQ(obj.packages[0].version, "14.5");
  EXPECT_EQ(obj.packages[0].source, "macOS Sonoma 14.5-23F79");
  EXPECT_EQ(obj.packages[1].version, "14.5 (a)");
  EXPECT_TRUE(obj.packages[1].security);
}

TEST(CheckOsUpdates, parse_softwareupdate_output_old_format) {
  const std::string out =
      "Software Update found the following new or updated software:\n"
      "   * Safari12.1.1Mojave-12.1.1\n"
      "\tSafari (12.1.1), 67140K [recommended]\n"
      "   * Security Update 2019-003-10.13.6\n"
      "\tSecurity Update 2019-003 (10.13.6), 1943960K [recommended] [restart]\n";
  const os_updates::filter_obj obj = os_updates::parse_softwareupdate_output(out);
  ASSERT_EQ(obj.count, 2);
  EXPECT_EQ(obj.packages[0].name, "Safari");
  EXPECT_EQ(obj.packages[0].version, "12.1.1");
  EXPECT_EQ(obj.security, 1);
}

TEST(CheckOsUpdates, parse_softwareupdate_output_no_updates) {
  EXPECT_EQ(os_updates::parse_softwareupdate_output("Software Update Tool\n\nFinding available software\nNo new software available.\n").count, 0);
  EXPECT_EQ(os_updates::parse_softwareupdate_output("").count, 0);
}

TEST(CheckOsUpdates, a_rapid_security_response_counts_as_security_by_its_version) {
  plist::value root;
  root.kind = plist::value::dict;
  plist::value list;
  list.kind = plist::value::array;
  list.items.push_back(recommended("macOS Ventura 13.4.1 (a)", "13.4.1 (a)", "MSU_UPDATE_22F770820d"));
  list.items.push_back(recommended("macOS Ventura 13.5", "13.5", "MSU_UPDATE_22G74"));
  root.members["RecommendedUpdates"] = list;
  const os_updates::filter_obj obj = os_updates::parse_software_update_plist(root);
  EXPECT_EQ(obj.count, 2);
  EXPECT_EQ(obj.security, 1);
  EXPECT_TRUE(obj.packages[0].security);
  EXPECT_FALSE(obj.packages[1].security);
}

// ---------- Lines the parsers do not expect ----------

TEST(CheckOsUpdates, parse_apt_ignores_lines_that_are_not_packages) {
  const filter_obj o = os_updates::parse_apt_output(
      "Listing... Done\n"
      "E: could not open lock/file\n"
      "no-slash-here 1.0 amd64\n"
      "trailing/slash-only\n"
      "curl/stable 8.5.0\n");
  // Only the last is a package; its version runs to the end of the line.
  ASSERT_EQ(1u, o.packages.size()) << o.get_packages();
  EXPECT_EQ("curl", o.packages[0].name);
  EXPECT_EQ("8.5.0", o.packages[0].version);
  EXPECT_FALSE(o.packages[0].security);
}

TEST(CheckOsUpdates, parse_dnf_keeps_dots_in_names_and_takes_names_without_an_arch) {
  const filter_obj o = os_updates::parse_dnf_output(
      "Last metadata expiration check: 0:10:00 ago\n"
      "python3.11.x86_64  3.11.9-1.fc39  updates\n"
      "noarch-less        1.0            base-security\n"
      "two columns\n");
  ASSERT_EQ(2u, o.packages.size()) << o.get_packages();
  EXPECT_EQ("python3.11", o.packages[0].name);
  EXPECT_EQ("noarch-less", o.packages[1].name);
  EXPECT_EQ(1, o.security);
}

TEST(CheckOsUpdates, parse_zypper_ignores_short_rows) {
  const filter_obj o = os_updates::parse_zypper_output(
      "S | Repository | Name | Available Version | Arch\n"
      "--+------------+------+-------------------+-------\n"
      "v | only | three\n"
      "v | repo-oss | vim | 9.1 | x86_64\n");
  ASSERT_EQ(1u, o.packages.size()) << o.get_packages();
  EXPECT_EQ("vim", o.packages[0].name);
}

TEST(CheckOsUpdates, parse_pacman_takes_the_new_version_and_copes_without_one) {
  const filter_obj o = os_updates::parse_pacman_output("linux 6.6.1 -> 6.6.2\nvim 9.1\nlonely\n");
  ASSERT_EQ(3u, o.packages.size());
  EXPECT_EQ("6.6.2", o.packages[0].version);
  EXPECT_EQ("9.1", o.packages[1].version);
  EXPECT_EQ("", o.packages[2].version);
  EXPECT_EQ(0, o.security);
}

TEST(CheckOsUpdates, fetch_updates_runs_the_command_of_the_manager_it_is_given) {
  std::string command;
  const auto run = [&command](const std::string &answer) {
    return [&command, answer](const std::string &c) {
      command = c;
      return answer;
    };
  };
  filter_obj o = os_updates::fetch_updates("dnf", run("curl.x86_64 8.5.0 updates-security\n"));
  EXPECT_EQ("dnf", o.manager);
  EXPECT_EQ(1, o.count);
  EXPECT_EQ(1, o.security);
  EXPECT_EQ(0u, command.find("dnf ")) << command;

  o = os_updates::fetch_updates("zypper", run("v | repo-oss | vim | 9.1 | x86_64\n"));
  EXPECT_EQ("zypper", o.manager);
  EXPECT_EQ(1, o.count);
  // Without this a pending licence question would hang the check.
  EXPECT_NE(std::string::npos, command.find("--non-interactive")) << command;
}
