// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Tests for the CheckTaskSched module over a task source of its own: the
// check, the tasks.scheduled facts and the host.tasks probe. The real sources
// (Task Scheduler, systemd) are read from whatever the host has, which is
// nothing at all in most build containers, so what the module does with a
// task was only seen on a machine that had one.

#include <gtest/gtest.h>

#include <nscapi/nscapi_discovery_helper.hpp>
#include <nscapi/nscapi_facts_test_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <nscapi/protobuf/facts.hpp>
#include <nscapi/test_helpers.hpp>
#include <nsclient/nsclient_exception.hpp>
#include <stdexcept>
#include <string>
#include <vector>

#include "CheckTaskSched.h"
#include "filter.hpp"
#include "task_facts.hpp"
#include "task_source.hpp"

nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

namespace {

struct fake_task {
  std::string title;
  long long exit_code = 0;
  std::string status = "ready";
  bool enabled = true;
  long long last_run_age = 60;
};

// What the source holds, whether it can be read, and what it was asked.
std::vector<fake_task> source_tasks;
std::string source_failure;
task_source::options source_options;
std::vector<task_facts::task> inventory;

struct fake_record : public tasksched_filter::filter_obj {
  fake_task t;
  explicit fake_record(fake_task task) : t(std::move(task)) {}

  bool is_new() override { return true; }
  std::string show() override { return t.title; }
  std::string get_folder() override { return "test"; }
  std::string get_title() override { return t.title; }
  std::string get_account_name() override { return ""; }
  std::string get_application_name() override { return ""; }
  std::string get_comment() override { return ""; }
  std::string get_creator() override { return ""; }
  std::string get_parameters() override { return ""; }
  std::string get_working_directory() override { return ""; }
  long long get_exit_code() override { return t.exit_code; }
  long long get_flags() override { return 0; }
  long long get_max_run_time() override { return 0; }
  long long get_priority() override { return 0; }
  long long is_enabled() override { return t.enabled ? 1 : 0; }
  long long get_status() override { return t.status == "failed" ? 5 : 3; }
  std::string get_status_s() override { return t.status; }
  long long get_most_recent_run_time() override { return 1700000000; }
  std::string get_most_recent_run_time_s() override { return "2023-11-14"; }
  bool get_has_run() override { return true; }
  long long get_next_run_time() override { return 0; }
  std::string get_next_run_time_s() override { return "none"; }
  long long get_number_of_missed_runs() override { return 0; }
  long long get_last_run_age() override { return t.last_run_age; }
  bool get_hidden() override { return false; }
  std::string get_uri() override { return "test/" + t.title; }
  std::string get_result() override { return ""; }
  long long get_duration() override { return 0; }
};

}  // namespace

// ----- the task source, in place of task_source_<platform>.cpp ---------------

bool tasksched_filter::status_from_name(filter_obj *, const std::string &name, long long &value) {
  if (name == "ready") {
    value = 3;
  } else if (name == "failed") {
    value = 5;
  } else {
    return false;
  }
  return true;
}
void task_source::add_options(boost::program_options::options_description &desc, options &opts) {
  namespace po = boost::program_options;
  desc.add_options()("folder", po::value<std::string>(&opts.folder), "Folder")("hidden", po::value<bool>(&opts.hidden)->implicit_value(true), "Hidden");
}
void task_source::visit(const options &opts, const visitor &consume) {
  source_options = opts;
  if (!source_failure.empty()) throw nsclient::nsclient_exception(source_failure);
  for (const fake_task &t : source_tasks) consume(std::make_shared<fake_record>(t));
}
std::string task_source::default_perf_config() { return "extra(task_status)"; }
std::string task_source::default_warning() { return "exit_code != 0 or task_status = 'failed'"; }
std::string task_source::default_detail_syntax() { return "${title}: ${task_status} (${exit_code})"; }
std::vector<task_facts::task> task_facts::gather() {
  if (!source_failure.empty()) throw std::runtime_error(source_failure);
  return inventory;
}

namespace {

fake_task make_task(const std::string &title, const long long exit_code = 0, const std::string &status = "ready") {
  fake_task t;
  t.title = title;
  t.exit_code = exit_code;
  t.status = status;
  return t;
}

task_facts::task make_row(const std::string &id, const int hidden) {
  task_facts::task row;
  row.id = id;
  row.name = "name of " + id;
  row.folder = "test";
  row.enabled = true;
  row.hidden = hidden;
  return row;
}

class CheckTaskSchedModule : public ::testing::Test {
 protected:
  typedef PB::Commands::QueryResponseMessage::Response response_type;

  nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }

  void SetUp() override {
    core().reset();
    module_.set_id(42);
    source_tasks = {make_task("backup"), make_task("report", 2)};
    source_failure.clear();
    source_options = task_source::options();
    inventory = {make_row("b.timer", 1), make_row("a.timer", 0)};
  }
  void TearDown() override { core().reset(); }

  static PB::Commands::QueryRequestMessage::Request request(const std::vector<std::string> &arguments) {
    PB::Commands::QueryRequestMessage::Request req;
    for (const std::string &argument : arguments) req.add_arguments(argument);
    return req;
  }
  response_type check(const std::vector<std::string> &arguments) {
    response_type response;
    module_.check_tasksched(request(arguments), &response);
    return response;
  }

  static nscapi::facts::request facts_request(const std::string &reason) {
    PB::Facts::FactsQueryMessage message;
    message.add_payload()->set_reason(reason);
    return nscapi::facts::request(message.SerializeAsString());
  }

  CheckTaskSched module_;
};

std::string message_of(const PB::Commands::QueryResponseMessage::Response &response) {
  return response.lines_size() == 0 ? std::string() : response.lines(0).message();
}

}  // namespace

// ============================================================================
// check_tasksched
// ============================================================================

TEST_F(CheckTaskSchedModule, ATaskThatFailedIsAWarningNamingItAlone) {
  const response_type response = check({});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::WARNING) << message_of(response);
  EXPECT_EQ(message_of(response), "WARNING: report: ready (2)");
}

TEST_F(CheckTaskSchedModule, ATaskKilledIsCritical) {
  source_tasks = {make_task("backup", -9)};
  EXPECT_EQ(check({}).result(), PB::Common::ResultCode::CRITICAL);
}

TEST_F(CheckTaskSchedModule, DisabledTasksAreNotLookedAtByDefault) {
  source_tasks[1].enabled = false;
  const response_type response = check({});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::OK) << message_of(response);
  EXPECT_EQ(message_of(response), "OK: All tasks are ok");
}

TEST_F(CheckTaskSchedModule, NoTasksIsAWarning) {
  source_tasks.clear();
  const response_type response = check({});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::WARNING) << message_of(response);
  EXPECT_EQ(message_of(response), "WARNING: No tasks found");
}

TEST_F(CheckTaskSchedModule, ASourceThatCannotBeReadIsNotAnEmptyOne) {
  source_failure = "access denied";
  const response_type response = check({});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(message_of(response), "Failed to fetch tasks: access denied");
}

TEST_F(CheckTaskSchedModule, TaskStatusIsComparedByName) {
  source_tasks = {make_task("backup", 0, "failed"), make_task("report")};
  const response_type response = check({"warning=none", "critical=task_status = 'failed'"});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::CRITICAL) << message_of(response);
  EXPECT_EQ(message_of(response), "CRITICAL: backup: failed (0)");
}

TEST_F(CheckTaskSchedModule, AgesTakeDurations) {
  source_tasks = {make_task("stale"), make_task("fresh")};
  source_tasks[0].last_run_age = 2 * 86400;
  const response_type response = check({"warning=last_run_age > 1d", "critical=none"});
  EXPECT_EQ(response.result(), PB::Common::ResultCode::WARNING) << message_of(response);
  EXPECT_EQ(message_of(response), "WARNING: stale: ready (0)");
}

TEST_F(CheckTaskSchedModule, TheSourceOptionsReachTheSource) {
  check({"folder=\\Backup", "hidden=true"});
  EXPECT_EQ(source_options.folder, "\\Backup");
  EXPECT_TRUE(source_options.hidden);
}

// ============================================================================
// tasks.scheduled and host.tasks
// ============================================================================

TEST_F(CheckTaskSchedModule, FactsAreOptIn) {
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::dontStart));
  nscapi::facts::response out;
  module_.fetchFacts(facts_request("scheduled"), out);
  EXPECT_EQ(out.to_message().payload(0).sets_size(), 0);
}

TEST_F(CheckTaskSchedModule, FactsListTheTasksExceptDuringStartup) {
  core().set_setting("tasks.scheduled", "true");
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::dontStart));

  nscapi::facts::response startup;
  module_.fetchFacts(facts_request("startup"), startup);
  EXPECT_NE(nscapi::facts::testing::error_of(startup, "tasks").find("Not collected during startup"), std::string::npos);

  nscapi::facts::response scheduled;
  module_.fetchFacts(facts_request("scheduled"), scheduled);
  EXPECT_EQ(nscapi::facts::testing::error_of(scheduled, "tasks"), "");
  const std::string json = nscapi::facts::testing::json_of(scheduled, "tasks");
  EXPECT_LT(json.find("a.timer"), json.find("b.timer")) << json;

  source_failure = "access denied";
  nscapi::facts::response failed;
  module_.fetchFacts(facts_request("scheduled"), failed);
  EXPECT_EQ(nscapi::facts::testing::error_of(failed, "tasks"), "Failed to enumerate scheduled tasks: access denied");
}

TEST_F(CheckTaskSchedModule, TheTaskProbeAnswersWithoutTheFactSetAndIsBounded) {
  PB::Discovery::DiscoveryRequestMessage message;
  message.add_payload()->set_command(PB::Discovery::DiscoveryRequestMessage::Request::RUN);
  message.mutable_payload(0)->set_probe("host.tasks");
  const nscapi::discovery::request probe(message.SerializeAsString());

  // Unknown on the legacy Task Scheduler API: said by leaving it out.
  inventory = {make_row("b", 1), make_row("a", -1), make_row("", 0)};
  nscapi::discovery::response out;
  module_.fetchDiscovery(probe, out);
  const PB::Discovery::DiscoveryResponseMessage answer = out.to_message("host.tasks");
  ASSERT_EQ(answer.payload(0).records().values_size(), 2) << "a task without a path cannot be named";
  const auto has_field = [&answer](const int record, const std::string &key) {
    for (const PB::Facts::Field &f : answer.payload(0).records().values(record).object_value().fields()) {
      if (f.key() == key) return true;
    }
    return false;
  };
  EXPECT_EQ(answer.payload(0).records().values(0).object_value().fields(0).value().string_value(), "a");
  EXPECT_FALSE(has_field(0, "hidden"));
  EXPECT_TRUE(has_field(1, "hidden"));

  inventory.clear();
  for (std::size_t i = 0; i < task_facts::max_tasks + 5; ++i) inventory.push_back(make_row("task" + std::to_string(i), 0));
  nscapi::discovery::response many;
  module_.fetchDiscovery(probe, many);
  EXPECT_EQ(static_cast<std::size_t>(many.to_message("host.tasks").payload(0).records().values_size()), task_facts::max_tasks);
}
