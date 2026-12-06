// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "commands.hpp"

#include <gtest/gtest.h>

#include <memory>

#include "plugins/plugin_interface.hpp"

// Mock logger for testing
class MockCommandsLogger : public nsclient::logging::log_interface {
 public:
  void trace(const std::string&, const char*, int, const std::string&) override {}
  void debug(const std::string&, const char*, int, const std::string&) override {}
  void info(const std::string&, const char*, int, const std::string&) override {}
  void warning(const std::string&, const char*, int, const std::string&) override {}
  void error(const std::string&, const char*, int, const std::string&) override {}
  void critical(const std::string&, const char*, int, const std::string&) override {}
  bool should_trace() const override { return false; }
  bool should_debug() const override { return false; }
  bool should_info() const override { return false; }
  bool should_warning() const override { return false; }
  bool should_error() const override { return false; }
  bool should_critical() const override { return false; }
};

// Mock plugin for testing; hasCommandHandler() must be true or add_plugin() ignores it.
class MockCommandPlugin : public nsclient::core::plugin_interface {
  std::string module_;

 public:
  MockCommandPlugin(unsigned int id, const std::string& alias, const std::string& module) : plugin_interface(id, alias), module_(module) {}
  bool load_plugin(NSCAPI::moduleLoadMode) override { return true; }
  bool has_start() override { return false; }
  bool start_plugin() override { return true; }
  bool has_prepare_shutdown() override { return false; }
  void prepare_shutdown_plugin() override {}
  void unload_plugin() override {}
  std::string getName() override { return module_; }
  std::string getDescription() override { return "Mock plugin for testing"; }
  std::string get_version() override { return "1.0.0"; }
  bool hasCommandHandler() override { return true; }
  NSCAPI::nagiosReturn handleCommand(std::string, std::string&) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasNotificationHandler() override { return false; }
  NSCAPI::nagiosReturn handleNotification(const char*, std::string&, std::string&) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  NSCAPI::nagiosReturn handle_schedule(const std::string&) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasMessageHandler() override { return false; }
  void handleMessage(const char*, unsigned int) override {}
  bool has_on_event() override { return false; }
  NSCAPI::nagiosReturn on_event(const std::string&) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasMetricsFetcher() override { return false; }
  bool hasFactsFetcher() override { return false; }
  NSCAPI::nagiosReturn fetchFacts(const std::string&, std::string&) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  NSCAPI::nagiosReturn fetchMetrics(std::string&) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasMetricsSubmitter() override { return false; }
  NSCAPI::nagiosReturn submitMetrics(const std::string&) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool has_command_line_exec() override { return false; }
  int commandLineExec(bool, std::string&, std::string&) override { return 0; }
  bool has_routing_handler() override { return false; }
  bool route_message(const char*, const char*, unsigned int, char**, char**, unsigned int*) override { return false; }
  bool is_duplicate(boost::filesystem::path file, std::string alias) override { return module_ == file.string() && get_alias() == alias; }
  std::string getModule() override { return module_; }
  void on_log_message(const std::string&) override {}
};

class CommandsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    logger_ = std::make_shared<MockCommandsLogger>();
    commands_ = std::make_unique<nsclient::commands>(logger_);
    plugin_a_ = std::make_shared<MockCommandPlugin>(1, "alias_a", "ModuleA");
    plugin_b_ = std::make_shared<MockCommandPlugin>(2, "alias_b", "ModuleB");
    commands_->add_plugin(plugin_a_);
    commands_->add_plugin(plugin_b_);
  }
  nsclient::logging::log_client_accessor logger_;
  std::unique_ptr<nsclient::commands> commands_;
  std::shared_ptr<MockCommandPlugin> plugin_a_;
  std::shared_ptr<MockCommandPlugin> plugin_b_;
};

TEST_F(CommandsTest, RegisterAndResolveCommand) {
  commands_->register_command(1, "check_foo", "foo check");
  EXPECT_EQ(commands_->get("check_foo"), plugin_a_);
  // Lookup is case-insensitive.
  EXPECT_EQ(commands_->get("Check_Foo"), plugin_a_);
  EXPECT_EQ(commands_->describe("check_foo").plugin_id, 1u);
}

TEST_F(CommandsTest, RegisterAndResolveAlias) {
  commands_->register_alias(1, "check_foo_alias", "foo alias");
  EXPECT_EQ(commands_->get("check_foo_alias"), plugin_a_);
  EXPECT_EQ(commands_->describe("check_foo_alias").plugin_id, 1u);
}

TEST_F(CommandsTest, CommandsAreStableUnlessRegisteredAsExperimental) {
  commands_->register_command(1, "check_stable", "a settled check");
  commands_->register_command(1, "check_new", "a young check", true);
  EXPECT_FALSE(commands_->describe("check_stable").experimental);
  EXPECT_TRUE(commands_->describe("check_new").experimental);
}

TEST_F(CommandsTest, AliasCarriesTheExperimentalFlagOfItsCommand) {
  commands_->register_alias(1, "check_new_alias", "Alternative name for: check_new", true);
  EXPECT_TRUE(commands_->describe("check_new_alias").experimental);
}

TEST_F(CommandsTest, ReRegisteringACommandReplacesTheExperimentalFlag) {
  // A module that drops the flag (the check settled) must not leave the old
  // value behind: register_command overwrites the whole description entry.
  commands_->register_command(1, "check_foo", "foo check", true);
  ASSERT_TRUE(commands_->describe("check_foo").experimental);
  commands_->register_command(1, "check_foo", "foo check");
  EXPECT_FALSE(commands_->describe("check_foo").experimental);
}

TEST_F(CommandsTest, UnregisterCommand) {
  commands_->register_command(1, "check_foo", "foo check");
  commands_->unregister_command(1, "check_foo");
  EXPECT_EQ(commands_->get("check_foo"), nullptr);
  EXPECT_EQ(commands_->describe("check_foo").description, "Command not found: check_foo");
}

TEST_F(CommandsTest, UnregisterUnknownCommandIsANoOp) {
  commands_->register_command(1, "check_foo", "foo check");
  // Never registered: must not crash (used to erase(end())) and must not
  // disturb what is registered.
  commands_->unregister_command(1, "check_never_registered");
  EXPECT_EQ(commands_->get("check_foo"), plugin_a_);
}

TEST_F(CommandsTest, UnregisterTwiceIsANoOp) {
  commands_->register_command(1, "check_foo", "foo check");
  commands_->unregister_command(1, "check_foo");
  commands_->unregister_command(1, "check_foo");
  EXPECT_EQ(commands_->get("check_foo"), nullptr);
}

TEST_F(CommandsTest, UnregisterLeavesCommandTakenOverByAnotherPlugin) {
  commands_->register_command(1, "check_shared", "owned by A");
  // Plugin B takes over the same name (register_command allows this).
  commands_->register_command(2, "check_shared", "owned by B");
  // When A unregisters, B's registration must survive.
  commands_->unregister_command(1, "check_shared");
  EXPECT_EQ(commands_->get("check_shared"), plugin_b_);
  EXPECT_EQ(commands_->describe("check_shared").plugin_id, 2u);
  EXPECT_EQ(commands_->describe("check_shared").description, "owned by B");
}

TEST_F(CommandsTest, UnregisterAlias) {
  // CheckHelpers withdraws an alias that left the ini through the same call
  // as a command; it has to stop resolving.
  commands_->register_alias(1, "check_als", "an alias");
  commands_->unregister_command(1, "check_als");
  EXPECT_EQ(commands_->get("check_als"), nullptr);
  EXPECT_EQ(commands_->describe("check_als").description, "Command not found: check_als");
  EXPECT_TRUE(commands_->list_aliases().empty());
}

TEST_F(CommandsTest, UnregisterLeavesAliasTakenOverByAnotherPlugin) {
  commands_->register_alias(1, "check_als", "owned by A");
  commands_->register_alias(2, "check_als", "owned by B");
  commands_->unregister_command(1, "check_als");
  EXPECT_EQ(commands_->get("check_als"), plugin_b_);
  EXPECT_EQ(commands_->describe("check_als").description, "owned by B");
}

TEST_F(CommandsTest, UnregisterDropsCommandAndAliasOfTheSameName) {
  commands_->register_command(1, "check_both", "a command");
  commands_->register_alias(1, "check_both", "an alias");
  commands_->unregister_command(1, "check_both");
  EXPECT_EQ(commands_->get("check_both"), nullptr);
  EXPECT_TRUE(commands_->list_commands().empty());
  EXPECT_TRUE(commands_->list_aliases().empty());
}

TEST_F(CommandsTest, UnregisterAliasWithdrawsTheAlias) {
  commands_->register_alias(1, "check_als", "an alias");
  commands_->unregister_alias(1, "check_als");
  EXPECT_EQ(commands_->get("check_als"), nullptr);
  EXPECT_EQ(commands_->describe("check_als").description, "Command not found: check_als");
  EXPECT_TRUE(commands_->list_aliases().empty());
}

TEST_F(CommandsTest, UnregisterAliasLeavesACommandOfTheSameName) {
  // Only the alias goes; the command, and the description the two share,
  // stay.
  commands_->register_command(1, "check_both", "a command");
  commands_->register_alias(1, "check_both", "an alias");
  commands_->unregister_alias(1, "check_both");
  EXPECT_EQ(commands_->get("check_both"), plugin_a_);
  EXPECT_EQ((std::list<std::string>{"check_both"}), commands_->list_commands());
  EXPECT_TRUE(commands_->list_aliases().empty());
  EXPECT_EQ(commands_->describe("check_both").plugin_id, 1u);
}

TEST_F(CommandsTest, UnregisterAliasIgnoresAPlainCommand) {
  commands_->register_command(1, "check_foo", "foo check");
  commands_->unregister_alias(1, "check_foo");
  EXPECT_EQ(commands_->get("check_foo"), plugin_a_);
  EXPECT_EQ(commands_->describe("check_foo").description, "foo check");
}

TEST_F(CommandsTest, UnregisterAliasLeavesAliasTakenOverByAnotherPlugin) {
  commands_->register_alias(1, "check_als", "owned by A");
  commands_->register_alias(2, "check_als", "owned by B");
  commands_->unregister_alias(1, "check_als");
  EXPECT_EQ(commands_->get("check_als"), plugin_b_);
  EXPECT_EQ(commands_->describe("check_als").description, "owned by B");
}

TEST_F(CommandsTest, RemovePluginDropsItsCommandsAndAliases) {
  commands_->register_command(1, "check_cmd", "a command");
  commands_->register_alias(1, "check_als", "an alias");
  commands_->remove_plugin(1);
  EXPECT_EQ(commands_->get("check_cmd"), nullptr);
  EXPECT_EQ(commands_->get("check_als"), nullptr);
  EXPECT_EQ(commands_->describe("check_cmd").description, "Command not found: check_cmd");
  EXPECT_EQ(commands_->describe("check_als").description, "Command not found: check_als");
}

TEST_F(CommandsTest, RemovePluginKeepsDescriptionTakenOverViaAlias) {
  commands_->register_command(1, "check_shared", "owned by A");
  // B registers an alias with the same name, taking over the description.
  commands_->register_alias(2, "check_shared", "owned by B");
  commands_->remove_plugin(1);
  // A's command is gone but the name still resolves through B's alias,
  // and B's description must not have been deleted with A.
  EXPECT_EQ(commands_->get("check_shared"), plugin_b_);
  EXPECT_EQ(commands_->describe("check_shared").plugin_id, 2u);
  EXPECT_EQ(commands_->describe("check_shared").description, "owned by B");
}

TEST_F(CommandsTest, RemovePluginAliasKeepsDescriptionTakenOverViaCommand) {
  commands_->register_alias(1, "check_shared", "owned by A");
  // B registers a command with the same name, taking over the description.
  commands_->register_command(2, "check_shared", "owned by B");
  commands_->remove_plugin(1);
  EXPECT_EQ(commands_->get("check_shared"), plugin_b_);
  EXPECT_EQ(commands_->describe("check_shared").plugin_id, 2u);
  EXPECT_EQ(commands_->describe("check_shared").description, "owned by B");
}

TEST_F(CommandsTest, RemoveAllClearsEverything) {
  commands_->register_command(1, "check_cmd", "a command");
  commands_->register_alias(2, "check_als", "an alias");
  commands_->remove_all();
  EXPECT_EQ(commands_->get("check_cmd"), nullptr);
  EXPECT_EQ(commands_->get("check_als"), nullptr);
}

// ===== [/settings/core] disabled checks =====================================

TEST_F(CommandsTest, DisabledCommandIsGone) {
  commands_->register_command(1, "check_foo", "foo check");
  commands_->register_command(1, "check_bar", "bar check");
  commands_->set_disabled({"check_foo"});

  EXPECT_EQ(commands_->get("check_foo"), nullptr);
  EXPECT_EQ(commands_->describe("check_foo").description, "Command not found: check_foo");
  EXPECT_TRUE(commands_->describe("check_foo").name.empty());
  EXPECT_EQ(commands_->list_commands(), std::list<std::string>{"check_bar"});
  EXPECT_EQ(commands_->list_all(), std::list<std::string>{"check_bar"});
  EXPECT_TRUE(commands_->is_disabled("check_foo"));
  // The neighbour is untouched.
  EXPECT_EQ(commands_->get("check_bar"), plugin_a_);
  EXPECT_FALSE(commands_->is_disabled("check_bar"));
}

TEST_F(CommandsTest, DisabledCommandsMatchWithoutRegardToCase) {
  commands_->register_command(1, "Check_Foo", "foo check");
  commands_->set_disabled({"CHECK_FOO"});
  EXPECT_EQ(commands_->get("check_foo"), nullptr);
  EXPECT_EQ(commands_->get("Check_Foo"), nullptr);
}

TEST_F(CommandsTest, DisabledCommandsMayUseWildcards) {
  commands_->register_command(1, "check_nscp", "a");
  commands_->register_command(1, "check_nscp_version", "b");
  commands_->register_command(1, "check_cpu", "c");
  commands_->register_command(1, "check_cp", "d");
  commands_->set_disabled({"check_nscp*", "check_cp?"});
  EXPECT_EQ(commands_->get("check_nscp"), nullptr);
  EXPECT_EQ(commands_->get("check_nscp_version"), nullptr);
  EXPECT_EQ(commands_->get("check_cpu"), nullptr);
  // `?` is exactly one character.
  EXPECT_EQ(commands_->get("check_cp"), plugin_a_);
}

TEST_F(CommandsTest, DisablingACommandCoversOneRegisteredLater) {
  // The list is read before any module loads.
  commands_->set_disabled({"check_foo"});
  commands_->register_command(1, "check_foo", "foo check");
  EXPECT_EQ(commands_->get("check_foo"), nullptr);
  EXPECT_TRUE(commands_->list_commands().empty());
}

TEST_F(CommandsTest, LiftingTheEntryBringsTheCommandBack) {
  // A settings reload does not make modules register again.
  commands_->register_command(1, "check_foo", "foo check");
  commands_->set_disabled({"check_foo"});
  ASSERT_EQ(commands_->get("check_foo"), nullptr);
  commands_->set_disabled({});
  EXPECT_EQ(commands_->get("check_foo"), plugin_a_);
  EXPECT_EQ(commands_->describe("check_foo").description, "foo check");
  EXPECT_EQ(commands_->list_commands(), std::list<std::string>{"check_foo"});
}

TEST_F(CommandsTest, DisablingACommandDisablesItsOtherNames) {
  commands_->register_command(1, "check_drivesize", "drive size");
  commands_->register_alias(1, "check_drive", "Alternative name for: check_drivesize", false, "Check_DriveSize");
  commands_->register_alias(1, "check_unrelated", "an alias of nothing in particular");
  commands_->set_disabled({"check_drivesize"});

  EXPECT_EQ(commands_->get("check_drive"), nullptr);
  EXPECT_TRUE(commands_->is_disabled("check_drive"));
  EXPECT_EQ(commands_->list_aliases(), std::list<std::string>{"check_unrelated"});
  EXPECT_EQ(commands_->get("check_unrelated"), plugin_a_);
}

TEST_F(CommandsTest, DisablingAnAlternativeNameLeavesTheCommand) {
  commands_->register_command(1, "check_drivesize", "drive size");
  commands_->register_alias(1, "check_drive", "Alternative name for: check_drivesize", false, "check_drivesize");
  commands_->set_disabled({"check_drive"});
  EXPECT_EQ(commands_->get("check_drive"), nullptr);
  EXPECT_EQ(commands_->get("check_drivesize"), plugin_a_);
}

TEST_F(CommandsTest, DisablingACommandLeavesACommandThatSharesItsAliasName) {
  // B's alternative name for check_y is also a command of A's. The two share
  // one description, which now names check_y as its target.
  commands_->register_command(1, "check_x", "A's own command");
  commands_->register_command(2, "check_y", "B's command");
  commands_->register_alias(2, "check_x", "Alternative name for: check_y", false, "check_y");
  commands_->set_disabled({"check_y"});

  EXPECT_EQ(commands_->get("check_y"), nullptr);
  EXPECT_EQ(commands_->get("check_x"), plugin_a_);
  EXPECT_FALSE(commands_->is_disabled("check_x"));
  EXPECT_EQ(commands_->list_commands(), std::list<std::string>{"check_x"});
}

TEST_F(CommandsTest, ACommandNobodyRegisteredCanStillBeToldFromADisabledOne) {
  commands_->set_disabled({"check_foo"});
  EXPECT_TRUE(commands_->is_disabled("check_foo"));
  EXPECT_FALSE(commands_->is_disabled("check_nothing"));
}
