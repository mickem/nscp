// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Module commands (`nscp <module> <verb>`): how the core resolves the verb
// for a module that declared its commands (exec_registry), what it answers
// itself, and that a module which declared nothing is handed the request as
// it arrived.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/filesystem.hpp>
#include <memory>
#include <nscapi/protobuf/functions_exec.hpp>
#include <nscapi/protobuf/registry.hpp>
#include <nsclient/logger/logger.hpp>
#include <string>
#include <vector>

#include "../exec_registry.hpp"
#include "../path_manager.hpp"
#include "../registry_query_handler.hpp"
#include "plugin_manager.hpp"

namespace {

using nsclient::core::exec_registry;
typedef PB::Commands::ExecuteRequestMessage::Request exec_payload;

class quiet_logger : public nsclient::logging::logger {
 public:
  void trace(const std::string &, const char *, int, const std::string &) override {}
  void debug(const std::string &, const char *, int, const std::string &) override {}
  void info(const std::string &, const char *, int, const std::string &) override {}
  void warning(const std::string &, const char *, int, const std::string &) override {}
  void error(const std::string &, const char *, int, const std::string &) override {}
  void critical(const std::string &, const char *, int, const std::string &) override {}
  bool should_trace() const override { return false; }
  bool should_debug() const override { return false; }
  bool should_info() const override { return false; }
  bool should_warning() const override { return false; }
  bool should_error() const override { return false; }
  bool should_critical() const override { return false; }
  void raw(const std::string &) override {}
  void add_subscriber(nsclient::logging::logging_subscriber_instance) override {}
  nsclient::logging::unsubscribe_result close_subscriber(nsclient::logging::logging_subscriber_instance) override { return {}; }
  void reopen_subscriber(nsclient::logging::logging_subscriber_instance) override {}
  bool drop_subscriber(nsclient::logging::logging_subscriber_instance) override { return false; }
  nsclient::logging::unsubscribe_result remove_subscriber(nsclient::logging::logging_subscriber_instance) override { return {}; }
  std::vector<nsclient::logging::logging_subscriber_instance> clear_subscribers() override { return {}; }
  bool startup() override { return false; }
  bool shutdown() override { return false; }
  void destroy() override {}
  void configure() override {}
  void set_log_level(std::string) override {}
  std::string get_log_level() const override { return ""; }
  void set_backend(std::string) override {}
};

// A module with an exec entry point that records what it was handed and
// answers every payload, the way the generated glue answers a declared verb.
class exec_plugin : public nsclient::core::plugin_interface {
 public:
  exec_plugin(unsigned int id, const std::string &module, const std::string &alias = "") : plugin_interface(id, alias), module_(module) {}

  struct call {
    bool targeted;
    std::string command;
    std::vector<std::string> arguments;
  };
  std::vector<call> calls;
  // Answer nothing, as a module does for a request it does not recognise.
  bool ignore = false;
  // Echo the id of each payload in its answer, as the generated glue does.
  bool echo_ids = false;
  // Leave this command unanswered, and answer the rest last to first.
  std::string unanswered;

  bool has_command_line_exec() override { return true; }
  int commandLineExec(bool targeted, std::string &request, std::string &reply) override {
    PB::Commands::ExecuteRequestMessage message;
    message.ParseFromString(request);
    PB::Commands::ExecuteResponseMessage answer;
    for (const exec_payload &p : message.payload()) {
      calls.push_back(call{targeted, p.command(), std::vector<std::string>(p.arguments().begin(), p.arguments().end())});
      if (!unanswered.empty() && p.command() == unanswered) continue;
      PB::Commands::ExecuteResponseMessage::Response *r = answer.add_payload();
      if (echo_ids) r->set_id(p.id());
      r->set_command(p.command());
      r->set_result(PB::Common::ResultCode::OK);
      r->set_message(module_ + " ran " + p.command());
    }
    if (!unanswered.empty()) std::reverse(answer.mutable_payload()->begin(), answer.mutable_payload()->end());
    if (ignore) return NSCAPI::cmd_return_codes::returnIgnored;
    answer.SerializeToString(&reply);
    return NSCAPI::cmd_return_codes::isSuccess;
  }

  bool load_plugin(NSCAPI::moduleLoadMode) override { return true; }
  bool has_start() override { return false; }
  bool start_plugin() override { return true; }
  bool has_prepare_shutdown() override { return false; }
  void prepare_shutdown_plugin() override {}
  void unload_plugin() override {}
  std::string getName() override { return module_; }
  std::string getDescription() override { return module_; }
  std::string get_version() override { return "1.0.0"; }
  bool hasCommandHandler() override { return false; }
  NSCAPI::nagiosReturn handleCommand(std::string, std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasNotificationHandler() override { return false; }
  NSCAPI::nagiosReturn handleNotification(const char *, std::string &, std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  NSCAPI::nagiosReturn handle_schedule(const std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasMessageHandler() override { return false; }
  void handleMessage(const char *, unsigned int) override {}
  bool has_on_event() override { return false; }
  NSCAPI::nagiosReturn on_event(const std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasMetricsFetcher() override { return false; }
  bool hasFactsFetcher() override { return false; }
  NSCAPI::nagiosReturn fetchFacts(const std::string &, std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  NSCAPI::nagiosReturn fetchMetrics(std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool hasMetricsSubmitter() override { return false; }
  NSCAPI::nagiosReturn submitMetrics(const std::string &) override { return NSCAPI::cmd_return_codes::returnIgnored; }
  bool has_routing_handler() override { return false; }
  bool route_message(const char *, const char *, unsigned int, char **, char **, unsigned int *) override { return false; }
  bool is_duplicate(boost::filesystem::path, std::string) override { return false; }
  std::string getModule() override { return module_; }
  void on_log_message(const std::string &) override {}

 private:
  std::string module_;
};

exec_payload payload(const std::string &command, const std::vector<std::string> &arguments) {
  exec_payload p;
  p.set_command(command);
  for (const std::string &a : arguments) p.add_arguments(a);
  return p;
}

std::vector<std::string> arguments_of(const exec_payload &p) { return std::vector<std::string>(p.arguments().begin(), p.arguments().end()); }

const std::vector<exec_registry::verb> kVerbs = {{"add-user", "Add a user"}, {"install", "Set up"}};

class ExecTest : public ::testing::Test {
 protected:
  std::shared_ptr<quiet_logger> logger_ = std::make_shared<quiet_logger>();
  nsclient::core::path_instance paths_;
  nsclient::core::plugin_mgr_instance plugins_;
  // Declares its commands.
  std::shared_ptr<exec_plugin> web_;
  // Declares nothing: the old contract.
  std::shared_ptr<exec_plugin> legacy_;

  void SetUp() override {
    paths_ = std::make_shared<nsclient::core::path_manager>(logger_);
    plugins_ = std::make_shared<nsclient::core::plugin_manager>(paths_, logger_);
    web_ = std::make_shared<exec_plugin>(1, "WEBServer");
    legacy_ = std::make_shared<exec_plugin>(2, "CheckSystem");
    plugins_->get_plugin_list()->append_plugin(web_);
    plugins_->get_plugin_list()->append_plugin(legacy_);
    plugins_->get_exec_registry()->register_verb(1, "add-user", "Add a user");
    plugins_->get_exec_registry()->register_verb(1, "install", "Set up");
  }

  static std::string request(const std::string &command, const std::vector<std::string> &arguments) {
    std::string buffer;
    nscapi::protobuf::functions::create_simple_exec_request("", command, arguments, buffer);
    return buffer;
  }

  struct result {
    NSCAPI::nagiosReturn code;
    PB::Commands::ExecuteResponseMessage message;
  };
  result exec(const std::string &target, const std::string &command, const std::vector<std::string> &arguments) {
    result r;
    std::string response;
    r.code = plugins_->exec_command(target.c_str(), request(command, arguments), response);
    r.message.ParseFromString(response);
    return r;
  }
};

}  // namespace

// --- exec_registry::resolve: which verb a payload names --------------------

TEST(ExecRegistryResolve, a_verb_in_command_is_dispatched_untouched) {
  exec_payload p = payload("add-user", {"--user", "bob"});
  EXPECT_EQ(exec_registry::resolve(kVerbs, true, p), exec_registry::route::dispatch);
  EXPECT_EQ(p.command(), "add-user");
  EXPECT_EQ(arguments_of(p), (std::vector<std::string>{"--user", "bob"}));
}

TEST(ExecRegistryResolve, a_verb_as_first_argument_moves_to_command) {
  // `nscp web add-user --user bob` arrives with no command.
  exec_payload p = payload("", {"add-user", "--user", "bob"});
  EXPECT_EQ(exec_registry::resolve(kVerbs, true, p), exec_registry::route::dispatch);
  EXPECT_EQ(p.command(), "add-user");
  EXPECT_EQ(arguments_of(p), (std::vector<std::string>{"--user", "bob"}));
}

TEST(ExecRegistryResolve, a_verb_in_command_keeps_an_argument_spelled_like_a_verb) {
  exec_payload p = payload("add-user", {"install"});
  EXPECT_EQ(exec_registry::resolve(kVerbs, true, p), exec_registry::route::dispatch);
  EXPECT_EQ(p.command(), "add-user");
  EXPECT_EQ(arguments_of(p), (std::vector<std::string>{"install"}));
}

TEST(ExecRegistryResolve, nothing_or_help_asks_for_the_list) {
  exec_payload none = payload("", {});
  EXPECT_EQ(exec_registry::resolve(kVerbs, true, none), exec_registry::route::help);
  exec_payload help_argument = payload("", {"help"});
  EXPECT_EQ(exec_registry::resolve(kVerbs, true, help_argument), exec_registry::route::help);
  exec_payload help_flag = payload("", {"--help"});
  EXPECT_EQ(exec_registry::resolve(kVerbs, true, help_flag), exec_registry::route::help);
  exec_payload help_command = payload("help", {});
  EXPECT_EQ(exec_registry::resolve(kVerbs, true, help_command), exec_registry::route::help);
}

TEST(ExecRegistryResolve, an_undeclared_verb_is_unknown_and_named) {
  exec_payload as_argument = payload("", {"remove-user", "--user", "bob"});
  EXPECT_EQ(exec_registry::resolve(kVerbs, true, as_argument), exec_registry::route::unknown);
  EXPECT_EQ(as_argument.command(), "remove-user");
  exec_payload as_command = payload("remove-user", {});
  EXPECT_EQ(exec_registry::resolve(kVerbs, true, as_command), exec_registry::route::unknown);
}

TEST(ExecRegistryResolve, a_broadcast_reaches_a_module_only_for_a_verb_in_command) {
  exec_payload declared = payload("install", {});
  EXPECT_EQ(exec_registry::resolve(kVerbs, false, declared), exec_registry::route::dispatch);
  // The first argument matching a verb is not a request for it: this is what
  // let a broadcast whose first argument was "install" trigger a module.
  exec_payload as_argument = payload("", {"install"});
  EXPECT_EQ(exec_registry::resolve(kVerbs, false, as_argument), exec_registry::route::ignored);
  EXPECT_EQ(as_argument.command(), "");
  exec_payload other = payload("pdh", {"--list"});
  EXPECT_EQ(exec_registry::resolve(kVerbs, false, other), exec_registry::route::ignored);
  exec_payload nothing = payload("", {});
  EXPECT_EQ(exec_registry::resolve(kVerbs, false, nothing), exec_registry::route::ignored);
}

TEST(ExecRegistry, render_lists_every_verb_with_its_description) {
  const std::string text = exec_registry::render("WEBServer", kVerbs);
  EXPECT_NE(text.find("Commands for WEBServer:"), std::string::npos);
  EXPECT_NE(text.find("  add-user  Add a user"), std::string::npos);
  EXPECT_NE(text.find("  install   Set up"), std::string::npos);
}

TEST(ExecRegistry, verbs_belong_to_the_plugin_that_registered_them) {
  exec_registry registry;
  registry.register_verb(1, "install", "one");
  registry.register_verb(2, "install", "two");
  registry.register_verb(2, "show", "");
  EXPECT_EQ(registry.list(1).size(), 1u);
  EXPECT_EQ(registry.list(2).size(), 2u);
  EXPECT_TRUE(registry.list(3).empty());
  registry.unregister_verb(2, "show");
  EXPECT_EQ(registry.list(2).size(), 1u);
  registry.remove_plugin(1);
  EXPECT_TRUE(registry.list(1).empty());
  EXPECT_EQ(registry.plugins(), (std::vector<unsigned int>{2}));
  registry.unregister_verb(2, "install");
  EXPECT_TRUE(registry.plugins().empty());
}

// --- plugin_manager::exec_command ------------------------------------------

TEST_F(ExecTest, a_module_with_declared_commands_is_handed_the_verb_in_command) {
  const result r = exec("WEBServer", "", {"add-user", "--user", "bob"});
  EXPECT_EQ(r.code, NSCAPI::cmd_return_codes::isSuccess);
  ASSERT_EQ(web_->calls.size(), 1u);
  EXPECT_TRUE(web_->calls[0].targeted);
  EXPECT_EQ(web_->calls[0].command, "add-user");
  EXPECT_EQ(web_->calls[0].arguments, (std::vector<std::string>{"--user", "bob"}));
  ASSERT_EQ(r.message.payload_size(), 1);
  EXPECT_EQ(r.message.payload(0).message(), "WEBServer ran add-user");
}

TEST_F(ExecTest, the_core_answers_help_without_calling_the_module) {
  for (const std::vector<std::string> &arguments : {std::vector<std::string>{}, std::vector<std::string>{"help"}}) {
    const result r = exec("WEBServer", "", arguments);
    EXPECT_EQ(r.code, NSCAPI::cmd_return_codes::isSuccess);
    ASSERT_EQ(r.message.payload_size(), 1);
    EXPECT_EQ(r.message.payload(0).result(), PB::Common::ResultCode::OK);
    EXPECT_NE(r.message.payload(0).message().find("add-user  Add a user"), std::string::npos);
  }
  EXPECT_TRUE(web_->calls.empty());
}

TEST_F(ExecTest, the_core_answers_an_unknown_verb_without_calling_the_module) {
  const result r = exec("WEBServer", "", {"remove-user"});
  EXPECT_EQ(r.code, NSCAPI::cmd_return_codes::isSuccess);
  ASSERT_EQ(r.message.payload_size(), 1);
  EXPECT_EQ(r.message.payload(0).result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(r.message.payload(0).message().find("Unknown command: remove-user"), std::string::npos);
  EXPECT_NE(r.message.payload(0).message().find("install"), std::string::npos);
  EXPECT_TRUE(web_->calls.empty());
}

TEST_F(ExecTest, a_broadcast_does_not_reach_a_module_through_its_first_argument) {
  // Only the module that declared nothing sees it, as before.
  const result r = exec("any", "", {"install"});
  EXPECT_TRUE(web_->calls.empty());
  ASSERT_EQ(legacy_->calls.size(), 1u);
  EXPECT_FALSE(legacy_->calls[0].targeted);
  EXPECT_EQ(r.code, NSCAPI::cmd_return_codes::isSuccess);
}

TEST_F(ExecTest, a_broadcast_reaches_a_module_for_a_verb_it_declared) {
  legacy_->ignore = true;
  const result r = exec("all", "install", {"--password", "x"});
  EXPECT_EQ(r.code, NSCAPI::cmd_return_codes::isSuccess);
  ASSERT_EQ(web_->calls.size(), 1u);
  EXPECT_FALSE(web_->calls[0].targeted);
  EXPECT_EQ(web_->calls[0].command, "install");
  ASSERT_EQ(r.message.payload_size(), 1);
  EXPECT_EQ(r.message.payload(0).message(), "WEBServer ran install");
}

TEST_F(ExecTest, a_module_that_declared_nothing_is_handed_the_request_as_it_arrived) {
  const result r = exec("CheckSystem", "", {"pdh", "--list"});
  EXPECT_EQ(r.code, NSCAPI::cmd_return_codes::isSuccess);
  ASSERT_EQ(legacy_->calls.size(), 1u);
  EXPECT_TRUE(legacy_->calls[0].targeted);
  EXPECT_EQ(legacy_->calls[0].command, "");
  EXPECT_EQ(legacy_->calls[0].arguments, (std::vector<std::string>{"pdh", "--list"}));
  EXPECT_TRUE(web_->calls.empty());
}

TEST_F(ExecTest, a_declared_verb_the_module_does_not_answer_is_reported) {
  web_->ignore = true;
  const result r = exec("WEBServer", "install", {});
  EXPECT_EQ(r.code, NSCAPI::cmd_return_codes::isSuccess);
  ASSERT_EQ(r.message.payload_size(), 1);
  EXPECT_EQ(r.message.payload(0).result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(r.message.payload(0).message().find("did not answer"), std::string::npos);
}

TEST_F(ExecTest, payloads_are_answered_in_the_order_they_arrived) {
  PB::Commands::ExecuteRequestMessage message;
  *message.add_payload() = payload("", {"nope"});
  *message.add_payload() = payload("install", {});
  *message.add_payload() = payload("help", {});
  std::string response;
  EXPECT_EQ(plugins_->exec_command("WEBServer", message.SerializeAsString(), response), NSCAPI::cmd_return_codes::isSuccess);
  PB::Commands::ExecuteResponseMessage answer;
  ASSERT_TRUE(answer.ParseFromString(response));
  ASSERT_EQ(answer.payload_size(), 3);
  EXPECT_EQ(answer.payload(0).result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(answer.payload(1).message(), "WEBServer ran install");
  EXPECT_NE(answer.payload(2).message().find("Commands for WEBServer"), std::string::npos);
  ASSERT_EQ(web_->calls.size(), 1u);
}

// Asked of `any` module the answer is handed back as the module gave it, so
// the header is the one exec_on_plugin built: the request's, turned around.
TEST_F(ExecTest, the_answer_carries_the_request_header_turned_around) {
  PB::Commands::ExecuteRequestMessage message;
  message.mutable_header()->set_recipient_id("agent");
  message.mutable_header()->set_source_id("caller");
  *message.add_payload() = payload("install", {});
  std::string response;
  EXPECT_EQ(plugins_->exec_command("any", message.SerializeAsString(), response), NSCAPI::cmd_return_codes::isSuccess);
  PB::Commands::ExecuteResponseMessage answer;
  ASSERT_TRUE(answer.ParseFromString(response));
  ASSERT_TRUE(answer.has_header());
  EXPECT_EQ(answer.header().source_id(), "agent");
  EXPECT_EQ(answer.header().recipient_id(), "agent");
}

// A module's answers are matched to the payloads by the id it echoes, not by
// where they sit in its reply: one left out or out of order must not be
// reported under another command.
TEST_F(ExecTest, answers_are_matched_to_their_payload_by_id) {
  web_->echo_ids = true;
  web_->unanswered = "install";
  PB::Commands::ExecuteRequestMessage message;
  *message.add_payload() = payload("install", {});
  *message.add_payload() = payload("add-user", {"--user", "bob"});
  *message.add_payload() = payload("add-user", {"--user", "eve"});
  message.mutable_payload(1)->set_id(41);
  std::string response;
  EXPECT_EQ(plugins_->exec_command("WEBServer", message.SerializeAsString(), response), NSCAPI::cmd_return_codes::isSuccess);
  PB::Commands::ExecuteResponseMessage answer;
  ASSERT_TRUE(answer.ParseFromString(response));
  ASSERT_EQ(answer.payload_size(), 3);
  EXPECT_EQ(answer.payload(0).result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(answer.payload(0).message().find("install but did not answer"), std::string::npos);
  EXPECT_EQ(answer.payload(1).message(), "WEBServer ran add-user");
  EXPECT_EQ(answer.payload(2).message(), "WEBServer ran add-user");
  // The id the caller sent comes back, not the one used for the trip.
  EXPECT_EQ(answer.payload(1).id(), 41);
  EXPECT_EQ(answer.payload(2).id(), 0);
}

TEST_F(ExecTest, a_request_that_does_not_parse_is_answered_by_the_core) {
  std::string response;
  EXPECT_EQ(plugins_->exec_command("WEBServer", "\xff\xff\xff not a message", response), NSCAPI::cmd_return_codes::isSuccess);
  PB::Commands::ExecuteResponseMessage answer;
  ASSERT_TRUE(answer.ParseFromString(response));
  ASSERT_EQ(answer.payload_size(), 1);
  EXPECT_EQ(answer.payload(0).result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(answer.payload(0).message().find("Failed to parse"), std::string::npos);
  EXPECT_TRUE(web_->calls.empty());
}

TEST_F(ExecTest, a_command_cannot_be_declared_for_a_module_that_is_not_loaded) {
  PB::Registry::RegistryRequestMessage request;
  PB::Registry::RegistryRequestMessage::Request::Registration *registration = request.add_payload()->mutable_registration();
  registration->set_plugin_id(77);
  registration->set_type(PB::Registry::ItemType::EXEC);
  registration->set_name("pdh");
  PB::Registry::RegistryResponseMessage response;
  nsclient::core::registry_query_handler(paths_, plugins_, logger_, request).parse(response);
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).result().code(), PB::Common::Result_StatusCodeType_STATUS_ERROR);
  EXPECT_TRUE(plugins_->get_exec_registry()->list(77).empty());
}

TEST_F(ExecTest, a_removed_plugin_takes_its_commands_with_it) {
  plugins_->get_exec_registry()->remove_plugin(1);
  exec("WEBServer", "", {"add-user"});
  ASSERT_EQ(web_->calls.size(), 1u);
  // Nothing declared any more: handed over as it arrived.
  EXPECT_EQ(web_->calls[0].command, "");
}

// --- the registry: how a module declares a command -------------------------

TEST_F(ExecTest, a_registration_of_type_exec_declares_a_command_and_lists_it) {
  PB::Registry::RegistryRequestMessage request;
  PB::Registry::RegistryRequestMessage::Request::Registration *registration = request.add_payload()->mutable_registration();
  registration->set_plugin_id(2);
  registration->set_type(PB::Registry::ItemType::EXEC);
  registration->set_name("pdh");
  registration->mutable_info()->set_description("List the counters");
  PB::Registry::RegistryRequestMessage::Request::Inventory *inventory = request.add_payload()->mutable_inventory();
  inventory->add_type(PB::Registry::ItemType::EXEC);

  PB::Registry::RegistryResponseMessage response;
  nsclient::core::registry_query_handler(paths_, plugins_, logger_, request).parse(response);

  ASSERT_EQ(plugins_->get_exec_registry()->list(2).size(), 1u);
  ASSERT_EQ(response.payload_size(), 2);
  std::vector<std::string> listed;
  for (const auto &item : response.payload(1).inventory()) {
    EXPECT_EQ(item.type(), PB::Registry::ItemType::EXEC);
    listed.push_back(item.name() + "=" + item.info().description());
  }
  EXPECT_EQ(listed, (std::vector<std::string>{"add-user=Add a user", "install=Set up", "pdh=List the counters"}));
}

TEST_F(ExecTest, a_listing_of_everything_does_not_include_module_commands) {
  PB::Registry::RegistryRequestMessage request;
  request.add_payload()->mutable_inventory()->add_type(PB::Registry::ItemType::ALL);
  PB::Registry::RegistryResponseMessage response;
  nsclient::core::registry_query_handler(paths_, plugins_, logger_, request).parse(response);
  ASSERT_EQ(response.payload_size(), 1);
  for (const auto &item : response.payload(0).inventory()) EXPECT_NE(item.type(), PB::Registry::ItemType::EXEC);
}

// --- who is asking ---------------------------------------------------------

TEST(ExecCaller, stamping_replaces_whatever_subject_the_request_carried) {
  PB::Commands::ExecuteRequestMessage message;
  auto *forged = message.mutable_header()->add_metadata();
  forged->set_key("nscp.caller_plugin_id");
  forged->set_value("1");
  auto *forged_user = message.mutable_header()->add_metadata();
  forged_user->set_key("nscp.principal");
  forged_user->set_value("admin");
  auto *kept = message.mutable_header()->add_metadata();
  kept->set_key("target");
  kept->set_value("WEBServer");

  nscapi::protobuf::functions::stamp_exec_caller(message, 7, "");

  std::vector<std::string> metadata;
  for (const auto &kv : message.header().metadata()) metadata.push_back(kv.key() + "=" + kv.value());
  EXPECT_EQ(metadata, (std::vector<std::string>{"target=WEBServer", "nscp.caller_plugin_id=7"}));

  nscapi::protobuf::functions::stamp_exec_caller(message, 7, "alice");
  metadata.clear();
  for (const auto &kv : message.header().metadata()) metadata.push_back(kv.key() + "=" + kv.value());
  EXPECT_EQ(metadata, (std::vector<std::string>{"target=WEBServer", "nscp.caller_plugin_id=7", "nscp.principal=alice"}));
}

TEST(ExecCaller, a_request_that_does_not_parse_is_left_alone) {
  std::string garbage = "\xff\xff\xff not a message";
  const std::string before = garbage;
  EXPECT_FALSE(nscapi::protobuf::functions::stamp_exec_caller(garbage, 7, ""));
  EXPECT_EQ(garbage, before);
}
