// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// How the core routes discovery (plugin_manager::query_discovery): LIST asks
// every module that answers probes and stamps each probe with its module, RUN
// reaches only the module that declares the probe, and a probe already
// running answers `busy` instead of running twice.

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <functional>
#include <memory>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <nsclient/logger/logger.hpp>
#include <stdexcept>
#include <string>
#include <vector>

#include "../path_manager.hpp"
#include "plugin_manager.hpp"

namespace {

class quiet_logger : public nsclient::logging::logger {
 public:
  void trace(const std::string &, const char *, int, const std::string &) override {}
  void debug(const std::string &, const char *, int, const std::string &) override {}
  void info(const std::string &, const char *, int, const std::string &) override {}
  std::vector<std::string> warnings;
  void warning(const std::string &, const char *, int, const std::string &message) override { warnings.push_back(message); }
  void error(const std::string &, const char *, int, const std::string &) override {}
  void critical(const std::string &, const char *, int, const std::string &) override {}
  bool should_trace() const override { return false; }
  bool should_debug() const override { return false; }
  bool should_info() const override { return false; }
  bool should_warning() const override { return true; }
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

// A module answering the probes it is given, the way the generated glue
// does: LIST from its declaration, RUN only for a declared name.
class probe_plugin : public nsclient::core::plugin_interface {
 public:
  probe_plugin(unsigned int id, const std::string &module, std::vector<std::string> probes, const std::string &alias = "")
      : plugin_interface(id, alias), module_(module), probes_(std::move(probes)) {}

  std::vector<std::string> runs;
  // Called inside a RUN, before it answers.
  std::function<void()> during_run;
  bool throw_on_run = false;
  bool throw_on_list = false;

  bool hasDiscoveryFetcher() override { return true; }
  NSCAPI::nagiosReturn fetchDiscovery(const std::string &request_buffer, std::string &response_buffer) override {
    const nscapi::discovery::request request(request_buffer);
    nscapi::discovery::response response;
    if (request.is_list()) {
      if (throw_on_list) throw std::runtime_error("list failed");
      for (const std::string &p : probes_) response.probe(p, "detail", module_ + " answers " + p);
      response_buffer = response.serialize("");
      return NSCAPI::api_return_codes::isSuccess;
    }
    runs.push_back(request.probe());
    if (during_run) during_run();
    if (throw_on_run) throw std::runtime_error("boom");
    response.record(get_alias_or_name() + ":" + request.probe()).value("module", module_);
    response_buffer = response.serialize(request.probe());
    return NSCAPI::api_return_codes::isSuccess;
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
  bool has_command_line_exec() override { return false; }
  int commandLineExec(bool, std::string &, std::string &) override { return 0; }
  bool has_routing_handler() override { return false; }
  bool route_message(const char *, const char *, unsigned int, char **, char **, unsigned int *) override { return false; }
  bool is_duplicate(boost::filesystem::path, std::string) override { return false; }
  std::string getModule() override { return module_; }
  void on_log_message(const std::string &) override {}

 private:
  std::string module_;
  std::vector<std::string> probes_;
};

class DiscoveryTest : public ::testing::Test {
 protected:
  std::shared_ptr<quiet_logger> logger_ = std::make_shared<quiet_logger>();
  nsclient::core::path_instance paths_;
  nsclient::core::plugin_mgr_instance plugins_;
  std::shared_ptr<probe_plugin> system_;
  std::shared_ptr<probe_plugin> sql_;

  void SetUp() override {
    paths_ = std::make_shared<nsclient::core::path_manager>(logger_);
    plugins_ = std::make_shared<nsclient::core::plugin_manager>(paths_, logger_);
    system_ = std::make_shared<probe_plugin>(1, "CheckSystem", std::vector<std::string>{"pdh.counters"});
    sql_ = std::make_shared<probe_plugin>(2, "CheckMSSQL", std::vector<std::string>{"mssql.instances", "mssql.databases"});
    plugins_->get_discovery_fetchers()->add_plugin(system_);
    plugins_->get_discovery_fetchers()->add_plugin(sql_);
  }

  static std::string request(const PB::Discovery::DiscoveryRequestMessage::Request::Command command, const std::string &probe = "") {
    PB::Discovery::DiscoveryRequestMessage message;
    PB::Discovery::DiscoveryRequestMessage::Request *payload = message.add_payload();
    payload->set_command(command);
    payload->set_probe(probe);
    return message.SerializeAsString();
  }

  PB::Discovery::DiscoveryResponseMessage::Response ask(const std::string &request_buffer) {
    PB::Discovery::DiscoveryResponseMessage message;
    EXPECT_TRUE(message.ParseFromString(plugins_->query_discovery(request_buffer)));
    EXPECT_EQ(message.payload_size(), 1);
    return message.payload(0);
  }
  PB::Discovery::DiscoveryResponseMessage::Response run(const std::string &probe, const std::string &module = "") {
    PB::Discovery::DiscoveryRequestMessage message;
    PB::Discovery::DiscoveryRequestMessage::Request *payload = message.add_payload();
    payload->set_command(PB::Discovery::DiscoveryRequestMessage::Request::RUN);
    payload->set_probe(probe);
    payload->set_module(module);
    return ask(message.SerializeAsString());
  }

  // A second CheckMSSQL, loaded under an alias with its own saved connection.
  std::shared_ptr<probe_plugin> add_reporting_sql() {
    auto reporting = std::make_shared<probe_plugin>(3, "CheckMSSQL", std::vector<std::string>{"mssql.instances", "mssql.databases"}, "reporting");
    plugins_->get_discovery_fetchers()->add_plugin(reporting);
    return reporting;
  }
};

}  // namespace

TEST_F(DiscoveryTest, list_names_every_probe_with_its_module_and_runs_nothing) {
  const PB::Discovery::DiscoveryResponseMessage::Response answer = ask(request(PB::Discovery::DiscoveryRequestMessage::Request::LIST));
  ASSERT_EQ(answer.probes_size(), 3);
  EXPECT_EQ(answer.probes(0).name(), "pdh.counters");
  EXPECT_EQ(answer.probes(0).module(), "CheckSystem");
  EXPECT_EQ(answer.probes(2).name(), "mssql.databases");
  EXPECT_EQ(answer.probes(2).module(), "CheckMSSQL");
  // Without an alias the instance is the module's name.
  EXPECT_EQ(answer.probes(2).instance(), "CheckMSSQL");
  EXPECT_TRUE(system_->runs.empty());
  EXPECT_TRUE(sql_->runs.empty());
}

TEST_F(DiscoveryTest, an_empty_request_is_a_list) {
  EXPECT_EQ(ask("").probes_size(), 3);
}

TEST_F(DiscoveryTest, run_reaches_only_the_module_that_declares_the_probe) {
  const PB::Discovery::DiscoveryResponseMessage::Response answer = run("mssql.databases");
  EXPECT_TRUE(answer.found());
  EXPECT_FALSE(answer.busy());
  EXPECT_EQ(answer.module(), "CheckMSSQL");
  EXPECT_EQ(answer.result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
  ASSERT_EQ(answer.records().values_size(), 1);
  EXPECT_TRUE(system_->runs.empty());
  EXPECT_EQ(sql_->runs, std::vector<std::string>{"mssql.databases"});
}

TEST_F(DiscoveryTest, a_probe_nobody_declares_is_not_found_and_reaches_no_module) {
  const PB::Discovery::DiscoveryResponseMessage::Response answer = run("no.such");
  EXPECT_FALSE(answer.found());
  EXPECT_EQ(answer.result().code(), PB::Common::Result_StatusCodeType_STATUS_ERROR);
  EXPECT_TRUE(system_->runs.empty());
  EXPECT_TRUE(sql_->runs.empty());
}

TEST_F(DiscoveryTest, a_probe_already_running_answers_busy_rather_than_running_twice) {
  PB::Discovery::DiscoveryResponseMessage::Response nested;
  system_->during_run = [this, &nested]() { nested = run("pdh.counters"); };
  const PB::Discovery::DiscoveryResponseMessage::Response outer = run("pdh.counters");
  EXPECT_TRUE(nested.busy());
  EXPECT_TRUE(nested.found());
  EXPECT_EQ(outer.result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
  EXPECT_EQ(system_->runs.size(), 1u);
}

TEST_F(DiscoveryTest, a_different_probe_may_run_meanwhile) {
  PB::Discovery::DiscoveryResponseMessage::Response nested;
  system_->during_run = [this, &nested]() { nested = run("mssql.instances"); };
  run("pdh.counters");
  EXPECT_FALSE(nested.busy());
  EXPECT_EQ(nested.module(), "CheckMSSQL");
}

TEST_F(DiscoveryTest, a_probe_that_throws_is_a_failure_and_does_not_stay_busy) {
  system_->throw_on_run = true;
  const PB::Discovery::DiscoveryResponseMessage::Response failed = run("pdh.counters");
  EXPECT_TRUE(failed.found());
  EXPECT_EQ(failed.result().code(), PB::Common::Result_StatusCodeType_STATUS_ERROR);
  EXPECT_NE(failed.result().message().find("boom"), std::string::npos);

  system_->throw_on_run = false;
  const PB::Discovery::DiscoveryResponseMessage::Response again = run("pdh.counters");
  EXPECT_FALSE(again.busy());
  EXPECT_EQ(again.result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
}

TEST_F(DiscoveryTest, a_module_loaded_twice_lists_each_probe_once_per_instance) {
  add_reporting_sql();
  const PB::Discovery::DiscoveryResponseMessage::Response answer = ask(request(PB::Discovery::DiscoveryRequestMessage::Request::LIST));
  ASSERT_EQ(answer.probes_size(), 5);
  EXPECT_EQ(answer.probes(4).name(), "mssql.databases");
  EXPECT_EQ(answer.probes(4).module(), "CheckMSSQL");
  EXPECT_EQ(answer.probes(4).instance(), "reporting");
}

TEST_F(DiscoveryTest, several_answering_and_none_named_is_ambiguous_and_runs_nothing) {
  auto reporting = add_reporting_sql();
  const PB::Discovery::DiscoveryResponseMessage::Response answer = run("mssql.databases");
  EXPECT_TRUE(answer.found());
  EXPECT_TRUE(answer.ambiguous());
  EXPECT_EQ(answer.result().code(), PB::Common::Result_StatusCodeType_STATUS_ERROR);
  ASSERT_EQ(answer.probes_size(), 2);
  EXPECT_EQ(answer.probes(0).instance(), "CheckMSSQL");
  EXPECT_EQ(answer.probes(1).instance(), "reporting");
  EXPECT_TRUE(sql_->runs.empty());
  EXPECT_TRUE(reporting->runs.empty());
}

TEST_F(DiscoveryTest, naming_the_alias_runs_that_instance_only) {
  auto reporting = add_reporting_sql();
  const PB::Discovery::DiscoveryResponseMessage::Response answer = run("mssql.databases", "reporting");
  EXPECT_FALSE(answer.ambiguous());
  EXPECT_EQ(answer.instance(), "reporting");
  EXPECT_EQ(answer.module(), "CheckMSSQL");
  ASSERT_EQ(answer.records().values_size(), 1);
  EXPECT_TRUE(sql_->runs.empty());
  EXPECT_EQ(reporting->runs, std::vector<std::string>{"mssql.databases"});
}

TEST_F(DiscoveryTest, an_instance_name_wins_over_a_module_name) {
  // "CheckMSSQL" is the instance name of the un-aliased module as well as the
  // module name of both: the instance match picks exactly one.
  add_reporting_sql();
  const PB::Discovery::DiscoveryResponseMessage::Response answer = run("mssql.databases", "CheckMSSQL");
  EXPECT_FALSE(answer.ambiguous());
  EXPECT_EQ(answer.instance(), "CheckMSSQL");
  EXPECT_EQ(sql_->runs, std::vector<std::string>{"mssql.databases"});
}

TEST_F(DiscoveryTest, a_module_name_works_when_it_is_loaded_once) {
  const PB::Discovery::DiscoveryResponseMessage::Response answer = run("pdh.counters", "CheckSystem");
  EXPECT_EQ(answer.result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
  EXPECT_EQ(answer.instance(), "CheckSystem");
}

TEST_F(DiscoveryTest, naming_a_module_that_does_not_answer_is_not_found) {
  const PB::Discovery::DiscoveryResponseMessage::Response answer = run("pdh.counters", "CheckMSSQL");
  EXPECT_FALSE(answer.found());
  EXPECT_NE(answer.result().message().find("CheckMSSQL"), std::string::npos);
  EXPECT_TRUE(system_->runs.empty());
}

TEST_F(DiscoveryTest, two_instances_may_run_the_same_probe_at_once) {
  auto reporting = add_reporting_sql();
  PB::Discovery::DiscoveryResponseMessage::Response nested;
  sql_->during_run = [this, &nested]() { nested = run("mssql.databases", "reporting"); };
  run("mssql.databases", "CheckMSSQL");
  EXPECT_FALSE(nested.busy());
  EXPECT_EQ(reporting->runs.size(), 1u);
}

TEST_F(DiscoveryTest, two_different_modules_declaring_a_name_is_warned_about_once) {
  auto other = std::make_shared<probe_plugin>(4, "CheckOther", std::vector<std::string>{"pdh.counters"});
  plugins_->get_discovery_fetchers()->add_plugin(other);
  ask(request(PB::Discovery::DiscoveryRequestMessage::Request::LIST));
  ask(request(PB::Discovery::DiscoveryRequestMessage::Request::LIST));
  ASSERT_EQ(logger_->warnings.size(), 1u);
  EXPECT_NE(logger_->warnings[0].find("pdh.counters"), std::string::npos);
  EXPECT_NE(logger_->warnings[0].find("CheckOther"), std::string::npos);
  EXPECT_NE(logger_->warnings[0].find("CheckSystem"), std::string::npos);
}

TEST_F(DiscoveryTest, the_same_module_loaded_twice_is_not_a_clash) {
  add_reporting_sql();
  ask(request(PB::Discovery::DiscoveryRequestMessage::Request::LIST));
  EXPECT_TRUE(logger_->warnings.empty());
}

TEST_F(DiscoveryTest, an_instance_that_cannot_list_blocks_an_unnamed_run_of_its_module) {
  // Two CheckMSSQL; the reporting one cannot say what it answers. Running
  // the probe with no module named must not quietly go to the other one.
  auto reporting = add_reporting_sql();
  reporting->throw_on_list = true;
  const PB::Discovery::DiscoveryResponseMessage::Response answer = run("mssql.databases");
  EXPECT_TRUE(answer.found());
  EXPECT_TRUE(answer.ambiguous());
  ASSERT_EQ(answer.probes_size(), 2);
  EXPECT_EQ(answer.probes(0).instance(), "CheckMSSQL");
  EXPECT_EQ(answer.probes(1).instance(), "reporting");
  EXPECT_NE(answer.result().message().find("list failed"), std::string::npos);
  EXPECT_TRUE(sql_->runs.empty());
}

TEST_F(DiscoveryTest, naming_the_instance_that_answers_still_runs_it) {
  auto reporting = add_reporting_sql();
  reporting->throw_on_list = true;
  const PB::Discovery::DiscoveryResponseMessage::Response answer = run("mssql.databases", "CheckMSSQL");
  EXPECT_EQ(answer.result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
  EXPECT_EQ(sql_->runs, std::vector<std::string>{"mssql.databases"});
}

TEST_F(DiscoveryTest, naming_the_instance_that_cannot_list_says_why) {
  auto reporting = add_reporting_sql();
  reporting->throw_on_list = true;
  const PB::Discovery::DiscoveryResponseMessage::Response answer = run("mssql.databases", "reporting");
  EXPECT_TRUE(answer.found());
  EXPECT_FALSE(answer.ambiguous());
  EXPECT_EQ(answer.result().code(), PB::Common::Result_StatusCodeType_STATUS_ERROR);
  EXPECT_NE(answer.result().message().find("Could not ask reporting"), std::string::npos);
  EXPECT_NE(answer.result().message().find("list failed"), std::string::npos);
}

TEST_F(DiscoveryTest, an_unrelated_module_that_cannot_list_does_not_block) {
  system_->throw_on_list = true;
  const PB::Discovery::DiscoveryResponseMessage::Response answer = run("mssql.databases");
  EXPECT_FALSE(answer.ambiguous());
  EXPECT_EQ(answer.result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
}

TEST_F(DiscoveryTest, a_clash_is_reported_when_modules_are_loaded) {
  auto other = std::make_shared<probe_plugin>(4, "CheckOther", std::vector<std::string>{"pdh.counters"});
  plugins_->get_discovery_fetchers()->add_plugin(other);
  plugins_->check_probe_clashes();
  ASSERT_EQ(logger_->warnings.size(), 1u);
  EXPECT_NE(logger_->warnings[0].find("CheckOther"), std::string::npos);
  // And not again when someone then asks.
  ask(request(PB::Discovery::DiscoveryRequestMessage::Request::LIST));
  EXPECT_EQ(logger_->warnings.size(), 1u);
}
