// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Preparing the destination of a layout migration: what is looked at, what is
// refused and - the part that is easy to get wrong - that nothing is restricted
// until the look has come back clean. The ACL calls are faked, so the folder
// can be put in states that take an administrator and a second account to
// produce for real.

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <fstream>
#include <list>
#include <nscp/layout_migration.hpp>
#include <set>
#include <string>

namespace fs = boost::filesystem;
using nscp::paths::adoption;
using nscp::paths::destination_policy;

class LayoutDestinationTest : public ::testing::Test {
 protected:
  fs::path root_, from_, to_;
  // What the fake ACL answers and records.
  std::set<std::string> open_entries_;  // entries that are NOT restricted
  bool everything_open_ = false;
  int protect_calls_ = 0;
  int reset_calls_ = 0;
  nscp::paths::destination_acl acl_;

  void SetUp() override {
    root_ = fs::temp_directory_path() / fs::unique_path("nscp-destination-%%%%-%%%%");
    from_ = root_ / "install";
    to_ = root_ / "shared";
    fs::create_directories(from_);
    acl_.is_protected = [this](const std::string &path, std::list<std::string> &errors) {
      if (everything_open_ || open_entries_.count(path) > 0) {
        errors.push_back("owned by someone else");
        return false;
      }
      return true;
    };
    acl_.protect_directory = [this](const std::string &, std::list<std::string> &) {
      ++protect_calls_;
      return true;
    };
    acl_.reset_to_inherited = [this](const std::string &, std::list<std::string> &) {
      ++reset_calls_;
      return true;
    };
  }
  void TearDown() override {
    boost::system::error_code ignored;
    fs::remove_all(root_, ignored);
  }
  void write(const fs::path &path, const std::string &content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path.string().c_str());
    out << content;
  }
  std::string read(const fs::path &path) {
    std::ifstream in(path.string().c_str());
    std::string content;
    std::getline(in, content);
    return content;
  }
};

TEST_F(LayoutDestinationTest, AMissingDestinationIsCreatedAndRestricted) {
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::never, acl_);
  ASSERT_TRUE(prepared.ok) << prepared.error;
  EXPECT_TRUE(fs::is_directory(to_));
  EXPECT_EQ(protect_calls_, 1);
  EXPECT_EQ(prepared.policy, destination_policy::require_pristine);
  EXPECT_FALSE(prepared.adopted_leftover);
}

TEST_F(LayoutDestinationTest, WhatIsToBeSaidAboutTheAccessIsPassedOn) {
  acl_.protect_directory = [](const std::string &, std::list<std::string> &errors) {
    errors.push_back("left the entry");
    return true;
  };
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::always, acl_);
  ASSERT_TRUE(prepared.ok) << prepared.error;
  EXPECT_EQ(prepared.access_note, "left the entry");
  EXPECT_TRUE(prepared.log.empty());
}

TEST_F(LayoutDestinationTest, AnEmptyFolderSomeoneElseMadeIsTakenOver) {
  fs::create_directories(to_);
  everything_open_ = true;
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::if_restricted, acl_);
  ASSERT_TRUE(prepared.ok) << prepared.error;
  EXPECT_EQ(protect_calls_, 1);
  EXPECT_EQ(prepared.policy, destination_policy::require_pristine) << "nothing was there to adopt";
}

// The reinstall: the uninstall kept nsclient.ini in a folder only an
// administrator can write to.
TEST_F(LayoutDestinationTest, ARestrictedLeftoverIsAdopted) {
  write(to_ / "nsclient.ini", "KEPT");
  write(to_ / "log" / "nsclient.log", "LOG");
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::if_restricted, acl_);
  ASSERT_TRUE(prepared.ok) << prepared.error;
  EXPECT_TRUE(prepared.adopted_leftover);
  EXPECT_EQ(prepared.policy, destination_policy::adopt_existing);

  write(from_ / "nsclient.ini", "DEFAULT-TEMPLATE");
  const nscp::paths::migration_report report = nscp::paths::apply_prepared_migration(from_.string(), to_.string(), prepared, acl_);
  EXPECT_TRUE(report.ok());
  EXPECT_EQ(read(to_ / "nsclient.ini"), "KEPT");
  EXPECT_EQ(reset_calls_, 0);
}

// The planted folder. Refused - and, the point of the whole sequence, refused
// without being restricted: a restricted folder is what the next look trusts.
TEST_F(LayoutDestinationTest, APopulatedOpenFolderIsRefusedAndNotRestricted) {
  write(to_ / "nsclient.ini", "PLANTED");
  everything_open_ = true;
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::if_restricted, acl_);
  EXPECT_FALSE(prepared.ok);
  EXPECT_NE(prepared.error.find("already contains files"), std::string::npos) << prepared.error;
  EXPECT_EQ(protect_calls_, 0) << "a refused folder must be left as it was found";
  EXPECT_EQ(read(to_ / "nsclient.ini"), "PLANTED");
}

// A restricted folder says nothing about a file in it that carries its own
// owner: the folder may have been tightened around content that was already
// there.
TEST_F(LayoutDestinationTest, ARestrictedFolderHoldingAnOpenFileIsRefused) {
  write(to_ / "nsclient.ini", "WHOSE?");
  open_entries_.insert((to_ / "nsclient.ini").string());
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::if_restricted, acl_);
  EXPECT_FALSE(prepared.ok);
  EXPECT_NE(prepared.error.find("nsclient.ini is not restricted"), std::string::npos) << prepared.error;
  EXPECT_EQ(protect_calls_, 0);
}

TEST_F(LayoutDestinationTest, TheCheckReachesIntoSubfolders) {
  write(to_ / "nsclient.ini", "OURS");
  write(to_ / "security" / "agent-state.json", "WHOSE?");
  open_entries_.insert((to_ / "security" / "agent-state.json").string());
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::if_restricted, acl_);
  EXPECT_FALSE(prepared.ok);
  EXPECT_NE(prepared.error.find("agent-state.json"), std::string::npos) << prepared.error;
}

// A live installation with a configuration of its own (the CLI, or an upgrade
// of a legacy host): a leftover is never adopted over it, however restricted.
TEST_F(LayoutDestinationTest, NeverAdoptRefusesEvenARestrictedLeftover) {
  write(to_ / "nsclient.ini", "STALE");
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::never, acl_);
  EXPECT_FALSE(prepared.ok);
  EXPECT_EQ(protect_calls_, 0);
}

TEST_F(LayoutDestinationTest, AnAlreadyModernInstallationKeepsItsFolderWithoutBeingAsked) {
  write(to_ / "nsclient.ini", "LIVE");
  everything_open_ = true;  // not looked at
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::always, acl_);
  ASSERT_TRUE(prepared.ok) << prepared.error;
  EXPECT_EQ(prepared.policy, destination_policy::adopt_existing);
  EXPECT_EQ(protect_calls_, 1);
}

// An unreadable source used to end the dry run before it looked at the
// destination, so the refusal was skipped and the folder restricted anyway.
// The look no longer depends on the source at all.
TEST_F(LayoutDestinationTest, TheRefusalDoesNotDependOnTheSource) {
  write(to_ / "nsclient.ini", "PLANTED");
  everything_open_ = true;
  fs::remove_all(from_);
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::if_restricted, acl_);
  EXPECT_FALSE(prepared.ok);
  EXPECT_EQ(protect_calls_, 0);
}

// A file that turns up between the look and the lockdown: the migration
// refuses, and the restriction comes off again.
TEST_F(LayoutDestinationTest, AFileAppearingAfterTheLookTakesTheRestrictionOffAgain) {
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::if_restricted, acl_);
  ASSERT_TRUE(prepared.ok) << prepared.error;
  write(to_ / "nsclient.ini", "RACED-IN");
  write(from_ / "nsclient.ini", "REAL");

  const nscp::paths::migration_report report = nscp::paths::apply_prepared_migration(from_.string(), to_.string(), prepared, acl_);
  EXPECT_FALSE(report.ok());
  EXPECT_TRUE(report.destination_not_pristine);
  EXPECT_EQ(reset_calls_, 1);
  EXPECT_EQ(read(from_ / "nsclient.ini"), "REAL") << "nothing was moved";
}

TEST_F(LayoutDestinationTest, AnOrdinaryFailureLeavesTheRestrictionOn) {
  // Secrets may already have moved; exposing them would be the worse outcome.
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::never, acl_);
  ASSERT_TRUE(prepared.ok) << prepared.error;
  fs::remove_all(from_);
  const nscp::paths::migration_report report = nscp::paths::apply_prepared_migration(from_.string(), to_.string(), prepared, acl_);
  EXPECT_FALSE(report.ok());
  EXPECT_EQ(reset_calls_, 0);
}

TEST_F(LayoutDestinationTest, ARefusedPreparationMigratesNothing) {
  write(to_ / "nsclient.ini", "PLANTED");
  everything_open_ = true;
  write(from_ / "nsclient.ini", "REAL");
  const nscp::paths::prepared_destination prepared = nscp::paths::prepare_destination(to_.string(), adoption::never, acl_);
  const nscp::paths::migration_report report = nscp::paths::apply_prepared_migration(from_.string(), to_.string(), prepared, acl_);
  EXPECT_FALSE(report.ok());
  EXPECT_EQ(read(from_ / "nsclient.ini"), "REAL");
}

// What tells a reinstall from a live legacy installation.
TEST_F(LayoutDestinationTest, AnInstallFolderWithOnlyShippedFilesHasNoStateOfItsOwn) {
  EXPECT_FALSE(nscp::paths::has_state_of_its_own((root_ / "not-there").string()));
  write(from_ / "nscp.exe", "PROGRAM");
  write(from_ / "boot.ini", "[layout]");
  write(from_ / "security" / "nrpe_dh_2048.pem", "SHIPPED");
  write(from_ / "security" / "windows-ca.pem", "REGENERATED");
  EXPECT_FALSE(nscp::paths::has_state_of_its_own(from_.string()));
}

TEST_F(LayoutDestinationTest, AConfigurationAnIdentityOrACertificateIsStateOfItsOwn) {
  write(from_ / "nsclient.ini", "CONFIG");
  EXPECT_TRUE(nscp::paths::has_state_of_its_own(from_.string()));
  fs::remove(from_ / "nsclient.ini");

  write(from_ / "security" / "certificate.pem", "CERT");
  EXPECT_TRUE(nscp::paths::has_state_of_its_own(from_.string()));
  fs::remove(from_ / "security" / "certificate.pem");

  fs::create_directories(from_ / "fleet");
  EXPECT_TRUE(nscp::paths::has_state_of_its_own(from_.string()));
}
