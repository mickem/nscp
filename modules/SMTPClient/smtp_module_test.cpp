// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Unit tests for the SMTPClient module class - the settings it registers and
// reads in loadModuleEx(), and the targets and handlers sections it turns into
// client targets and relay commands. The wire format and the option parsing live in the
// module's other translation units and have their own tests; what is covered
// here is only the plugin shell around them.
//
// The settings keys and their defaults are part of the module's contract with
// every existing nsclient.ini, so a rename or a changed default is a breaking
// change: asserting on them here is what makes that visible in review.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/test_helpers.hpp>
#include <string>
#include <thread>

#include "SMTPClient.h"

// Test binaries have no generated module glue, so the plugin singleton
// (normally provided by NSC_WRAP_DLL()) must be defined here.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

namespace {

class SmtpModule : public ::testing::Test {
 protected:
  nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }

  void SetUp() override {
    core().reset();
    module_.set_id(42);
  }
  void TearDown() override { core().reset(); }

  bool load(const std::string &alias = "") { return module_.loadModuleEx(alias, NSCAPI::dontStart); }

  // The settings root differs per module, so a section is matched by its
  // tail rather than its full path.
  bool has_section(const std::string &name) const {
    for (const std::string &path : nscapi::test_helpers::stub_core::instance().registered_paths()) {
      if (path.size() > name.size() && path.compare(path.size() - name.size(), name.size(), name) == 0) return true;
    }
    return false;
  }

  SMTPClient module_;
};

}  // namespace

// ============================================================================
// The settings contract
// ============================================================================

TEST_F(SmtpModule, LoadRegistersItsKeysWithTheDocumentedDefaults) {
  ASSERT_TRUE(load());

  EXPECT_EQ(core().default_for("channel"), "SMTP");
  // The ${host} of a result that names no host of its own, and the EHLO
  // fallback; without it both came out empty.
  EXPECT_EQ(core().default_for("hostname"), "auto");
}

TEST_F(SmtpModule, ASettingsReloadLoadsAgain) {
  // loadModuleEx is re-entered on a settings reload; the hostname is expanded
  // from the stored setting each time.
  ASSERT_TRUE(load());
  EXPECT_TRUE(module_.loadModuleEx("", NSCAPI::reloadStart));
  EXPECT_EQ(core().default_for("hostname"), "auto");
}

TEST_F(SmtpModule, LoadRegistersItsSettingsSections) {
  ASSERT_TRUE(load());

  EXPECT_TRUE(has_section("targets")) << "no targets section registered";
  EXPECT_TRUE(has_section("handlers")) << "no handlers section registered";
}

// ============================================================================
// The channel: what the core routes submissions on
// ============================================================================

TEST_F(SmtpModule, LoadRegistersTheDefaultChannel) {
  ASSERT_TRUE(load());
  EXPECT_TRUE(core().has_channel("SMTP")) << "SMTP channel not registered";
}

TEST_F(SmtpModule, ConfiguredChannelIsRegisteredInsteadOfTheDefault) {
  core().set_setting("channel", "MY_CHANNEL");

  ASSERT_TRUE(load());
  EXPECT_TRUE(core().has_channel("MY_CHANNEL"));
  EXPECT_FALSE(core().has_channel("SMTP"));
}

// ============================================================================
// The handlers section becomes relay commands
// ============================================================================

TEST_F(SmtpModule, HandlerKeysAreRegisteredAsCommands) {
  core().set_keys("handlers", {{"submit_smtp", "address=smtp://localhost"}});

  ASSERT_TRUE(load());
  EXPECT_TRUE(core().has_command("submit_smtp")) << "handler key was not registered as a command";
}

// A handler the client cannot make a command out of must not be registered -
// and must not take the module load down with it.
TEST_F(SmtpModule, EmptyHandlerKeyRegistersNoCommand) {
  core().set_keys("handlers", {{"", ""}});

  ASSERT_TRUE(load());
  EXPECT_FALSE(core().has_command(""));
}

// ============================================================================
// The targets section
// ============================================================================

TEST_F(SmtpModule, TargetKeysAreAccepted) {
  core().set_keys("targets", {{"default", "address=smtp://localhost"}});

  EXPECT_TRUE(load());
}

// One unparseable target in nsclient.ini must be reported and skipped, not
// take the whole module offline.
TEST_F(SmtpModule, UnparseableTargetDoesNotFailTheLoad) {
  core().set_keys("targets", {{"broken", "this is not a target definition"}});

  EXPECT_TRUE(load());
}

// ============================================================================
// Lifecycle and dispatch
// ============================================================================

TEST_F(SmtpModule, UnloadWithoutLoadIsSafe) { EXPECT_TRUE(module_.unloadModule()); }

TEST_F(SmtpModule, UnloadAfterLoadIsIdempotent) {
  ASSERT_TRUE(load());
  EXPECT_TRUE(module_.unloadModule());
  EXPECT_TRUE(module_.unloadModule());
}

TEST_F(SmtpModule, CommandLineExecOnlyHandlesItsOwnTargetMode) {
  ASSERT_TRUE(load());
  PB::Commands::ExecuteRequestMessage request;
  PB::Commands::ExecuteResponseMessage response;

  EXPECT_FALSE(module_.commandLineExec(NSCAPI::target_any, request, response));
}

// ============================================================================
// nscp smtp test
// ============================================================================

namespace {
PB::Commands::ExecuteResponseMessage run_cli(SMTPClient &module, const std::string &command, const std::vector<std::string> &arguments) {
  PB::Commands::ExecuteRequestMessage request;
  auto *payload = request.add_payload();
  payload->set_command(command);
  for (const std::string &a : arguments) payload->add_arguments(a);
  PB::Commands::ExecuteResponseMessage response;
  EXPECT_TRUE(module.commandLineExec(NSCAPI::target_module, request, response));
  return response;
}
}  // namespace

TEST_F(SmtpModule, TheTestVerbRefusesATargetThatIsNotConfigured) {
  // A submission to an unknown target falls back to the default one. For a
  // test that would report success for a target that was never tried.
  ASSERT_TRUE(load());

  const auto response = run_cli(module_, "test", {"--target", "nosuch"});
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).result(), PB::Common::ResultCode::OK);
  EXPECT_EQ(response.payload(0).message(), "There is no target called 'nosuch'");
}

TEST_F(SmtpModule, TheTestVerbIsAlsoRecognisedAsTheFirstArgument) {
  // How `nscp smtp test` arrives when the core passes the words through
  // without naming a command.
  ASSERT_TRUE(load());

  const auto response = run_cli(module_, "", {"test", "--target", "nosuch"});
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).message(), "There is no target called 'nosuch'");
}

TEST_F(SmtpModule, TheTestVerbExplainsItself) {
  ASSERT_TRUE(load());

  const auto response = run_cli(module_, "test", {"--help"});
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).result(), PB::Common::ResultCode::OK);
  EXPECT_NE(response.payload(0).message().find("target"), std::string::npos) << response.payload(0).message();
}

TEST_F(SmtpModule, TheTestVerbRefusesOptionsItDoesNotHave) {
  // It sends through the target as configured; a --recipient or a --host
  // here would test something other than the target.
  ASSERT_TRUE(load());

  const auto response = run_cli(module_, "test", {"--recipient", "someone@example.com"});
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).result(), PB::Common::ResultCode::OK);
  EXPECT_NE(response.payload(0).message().find("recipient"), std::string::npos) << response.payload(0).message();
}

TEST_F(SmtpModule, ASubmissionOfACheckCalledTestIsNotTheVerb) {
  // `--command test` names the check the result is for. It reaches the
  // module as an option of an unnamed command, never as the command.
  ASSERT_TRUE(load());

  const auto response =
      run_cli(module_, "", {"--host", "127.0.0.1", "--port", "1", "--security", "none", "--command", "test", "--result", "0", "--message", "x"});
  ASSERT_GE(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).message().find("Test mail"), std::string::npos) << response.payload(0).message();
  EXPECT_EQ(response.payload(0).message().find("no target called"), std::string::npos) << response.payload(0).message();
}

// ============================================================================
// Results on the channel: notify = all sends them, notify = changes tracks them
// ============================================================================

namespace {
PB::Commands::SubmitRequestMessage channel_result(const std::string &alias, const PB::Common::ResultCode code) {
  PB::Commands::SubmitRequestMessage request;
  auto *p = request.add_payload();
  p->set_command("check_drivesize");
  p->set_alias(alias);
  p->set_result(code);
  p->add_lines()->set_message("C: is full");
  return request;
}

class SmtpModuleChannel : public SmtpModule {
 protected:
  void SetUp() override {
    SmtpModule::SetUp();
    // Nothing listens on port 1: a mail that is sent fails at once.
    core().set_setting("address", "127.0.0.1:1");
    core().set_setting("security", "none");
    core().set_setting("timeout", "2");
  }
  void TearDown() override {
    module_.unloadModule();
    SmtpModule::TearDown();
  }
  PB::Commands::SubmitResponseMessage submit(const std::string &alias, const PB::Common::ResultCode code = PB::Common::ResultCode::CRITICAL) {
    PB::Commands::SubmitResponseMessage response;
    module_.handleNotification("SMTP", channel_result(alias, code), &response);
    return response;
  }
  // What the default target put in the core's storage, or nothing.
  std::string saved() {
    const nscapi::core_helper::storage_map entries =
        nscapi::core_helper(nscapi::plugin_singleton->get_core(), module_.get_id()).get_storage_strings("smtp.notifications", true);
    const auto found = entries.find("default");
    return found == entries.end() ? std::string() : found->second;
  }
};
}  // namespace

TEST_F(SmtpModuleChannel, ByDefaultEveryResultIsSentAtOnce) {
  ASSERT_TRUE(load());
  const auto response = submit("disk");
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).result().code(), PB::Common::Result::STATUS_OK);
  EXPECT_NE(response.payload(0).result().message().find("SMTP send failed"), std::string::npos) << response.payload(0).result().message();
  PB::Metrics::MetricsMessage::Response metrics;
  module_.fetchMetrics(&metrics);
  EXPECT_EQ(metrics.bundles_size(), 0) << "no queue, nothing to report";
}

TEST_F(SmtpModuleChannel, WithNotifyChangesTheResultIsTrackedAndTheStateKept) {
  core().set_setting("notify", "changes");
  ASSERT_TRUE(load());
  const auto response = submit("disk");
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).result().code(), PB::Common::Result::STATUS_OK);
  EXPECT_EQ(response.payload(0).result().message(), "Tracked by SMTP target default");

  PB::Metrics::MetricsMessage::Response metrics;
  module_.fetchMetrics(&metrics);
  ASSERT_EQ(metrics.bundles_size(), 1);
  EXPECT_EQ(metrics.bundles(0).key(), "smtp");
  std::map<std::string, const PB::Metrics::Metric *> by_key;
  for (const auto &m : metrics.bundles(0).value()) by_key[m.key()] = &m;
  ASSERT_EQ(by_key.count("default.queued"), 1u);
  EXPECT_TRUE(by_key["default.queued"]->has_gauge_value());
  for (const char *k : {"default.sent", "default.failed", "default.dropped"}) {
    ASSERT_EQ(by_key.count(k), 1u) << k;
    EXPECT_TRUE(by_key[k]->has_counter_value()) << k;
    ASSERT_EQ(by_key[k]->dims_size(), 1) << k;
    EXPECT_EQ(by_key[k]->dims(0).key(), "target");
    EXPECT_EQ(by_key[k]->dims(0).value(), "default");
    EXPECT_FALSE(by_key[k]->desc().empty()) << k;
  }

  // Unloading stops the queue and saves what it knows.
  module_.unloadModule();
  EXPECT_NE(saved().find("\"disk\":"), std::string::npos) << "in the core's storage: " << saved();
}

TEST_F(SmtpModuleChannel, TheSameAliasFromTwoHostsIsTwoChecks) {
  core().set_setting("notify", "changes");
  ASSERT_TRUE(load());
  // A local result names no host; a relayed one names it in the payload or
  // as the request's sender.
  submit("disk");
  PB::Commands::SubmitRequestMessage from_payload = channel_result("disk", PB::Common::ResultCode::CRITICAL);
  from_payload.mutable_payload(0)->set_source("web01");
  PB::Commands::SubmitRequestMessage from_sender = channel_result("disk", PB::Common::ResultCode::CRITICAL);
  from_sender.mutable_header()->set_sender_id("web02");
  for (const auto *request : {&from_payload, &from_sender}) {
    PB::Commands::SubmitResponseMessage response;
    module_.handleNotification("SMTP", *request, &response);
    ASSERT_EQ(response.payload_size(), 1);
    EXPECT_EQ(response.payload(0).command(), "disk") << "the response names the alias as it was submitted";
    EXPECT_EQ(response.payload(0).result().code(), PB::Common::Result::STATUS_OK);
  }

  module_.unloadModule();
  const std::string saved = this->saved();
  EXPECT_NE(saved.find("\"disk\":"), std::string::npos) << "a local result is kept under its alias, as before: " << saved;
  EXPECT_NE(saved.find("\"disk@web01\":"), std::string::npos) << saved;
  EXPECT_NE(saved.find("\"disk@web02\":"), std::string::npos) << saved;
}

TEST_F(SmtpModuleChannel, TwoNamesForOneTargetCountAResultOnce) {
  // `nosuch` is not a target, so it is the default one; so is `default`
  // named twice. One result is one result towards `confirm`.
  core().set_setting("notify", "changes");
  core().set_setting("confirm", "2");
  ASSERT_TRUE(load());
  PB::Commands::SubmitRequestMessage request = channel_result("disk", PB::Common::ResultCode::CRITICAL);
  request.mutable_header()->set_recipient_id("default,nosuch,default");
  PB::Commands::SubmitResponseMessage response;
  module_.handleNotification("SMTP", request, &response);
  ASSERT_EQ(response.payload_size(), 1) << "one target, one answer";
  EXPECT_EQ(response.payload(0).result().message(), "Tracked by SMTP target default");

  module_.unloadModule();
  const std::string saved = this->saved();
  EXPECT_EQ(saved.find("\"current\""), std::string::npos) << "one CRITICAL is not yet confirmed with confirm = 2: " << saved;
  EXPECT_NE(saved.find("\"candidate_count\":1"), std::string::npos) << saved;
}

TEST_F(SmtpModuleChannel, AReloadStopsTheQueueAndTheNextResultStartsItAgain) {
  core().set_setting("notify", "changes");
  ASSERT_TRUE(load());
  EXPECT_EQ(submit("disk").payload(0).result().code(), PB::Common::Result::STATUS_OK);
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::reloadStart));
  EXPECT_NE(saved().find("\"disk\":"), std::string::npos) << "saved when the reload stopped it";
  EXPECT_EQ(submit("disk").payload(0).result().message(), "Tracked by SMTP target default");

  // A reload that turns it off sends at once again. (The module glue
  // unloads before it loads again, which drops the targets read before.)
  core().set_setting("notify", "all");
  ASSERT_TRUE(module_.unloadModule());
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::normalStart));
  EXPECT_NE(submit("disk").payload(0).result().message().find("SMTP send failed"), std::string::npos);
}

namespace {
// Reloads the module as the module glue does - unloadModule(), then
// loadModuleEx() - on a thread of its own, and holds it where it reads the
// targets section: the old targets are gone and the new ones not read yet.
// The calling thread can then deliver a result half-way through the reload.
class held_reload {
 public:
  explicit held_reload(SMTPClient &module) {
    nscapi::test_helpers::stub_core::instance().set_settings_query_hook([this](const std::string &path) {
      const std::string tail = "/targets";
      if (path.size() < tail.size() || path.compare(path.size() - tail.size(), tail.size(), tail) != 0) return;
      std::unique_lock<std::mutex> lock(mutex_);
      if (held_) return;
      held_ = true;
      cv_.notify_all();
      cv_.wait(lock, [this] { return released_; });
    });
    thread_ = std::thread([this, &module] {
      module.unloadModule();
      loaded_ = module.loadModuleEx("", NSCAPI::normalStart);
    });
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [this] { return held_; });
  }
  // Lets the reload finish; whether the load succeeded.
  bool finish() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      released_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    nscapi::test_helpers::stub_core::instance().set_settings_query_hook(nullptr);
    return loaded_;
  }
  ~held_reload() { finish(); }

 private:
  std::mutex mutex_;
  std::condition_variable cv_;
  bool held_ = false;
  bool released_ = false;
  std::atomic<bool> loaded_{false};
  std::thread thread_;
};
}  // namespace

TEST_F(SmtpModuleChannel, AResultThatArrivesDuringASettingsReloadIsHandledWithCompleteSettings) {
  // Half-way through a reload the target had no settings at all: its policy
  // read as notify = all and the result was mailed at once, through an empty
  // target, instead of being tracked.
  core().set_setting("notify", "changes");
  ASSERT_TRUE(load());
  held_reload reload(module_);
  std::atomic<bool> answered{false};
  PB::Commands::SubmitResponseMessage response;
  std::thread result([&] {
    response = submit("disk");
    answered = true;
  });
  // Time to answer with whatever is there, should it not wait for the reload.
  for (int i = 0; i < 50 && !answered; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_FALSE(answered) << "answered before the reload had read the targets";
  ASSERT_TRUE(reload.finish());
  result.join();
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).result().message(), "Tracked by SMTP target default");
}

TEST_F(SmtpModuleChannel, BetweenTheUnloadAndTheLoadOfAReloadAResultIsSentWithTheSettingsBefore) {
  // The module glue reloads by unloading and loading again. A call still
  // running in between used to find no target at all.
  ASSERT_TRUE(load());
  ASSERT_TRUE(module_.unloadModule());
  const auto response = submit("disk");
  ASSERT_EQ(response.payload_size(), 1);
  const std::string said = response.payload(0).result().message();
  EXPECT_NE(said.find("SMTP send failed"), std::string::npos) << said;
  EXPECT_EQ(said.find("not configured"), std::string::npos) << "sent through the configured 127.0.0.1:1: " << said;
}

TEST_F(SmtpModuleChannel, ANotifyValueThatIsNotKnownSendsEverything) {
  // A typo must not leave the target silent. (The load logs it; a unit test
  // build logs to stdout, where this cannot see it.)
  core().set_setting("notify", "chagnes");
  ASSERT_TRUE(load());
  EXPECT_NE(submit("disk").payload(0).result().message().find("SMTP send failed"), std::string::npos);
}

// ============================================================================
// The heartbeat
// ============================================================================

TEST_F(SmtpModuleChannel, ATargetWithAHeartbeatStartsItsQueueAtLoadAndSavesWhenItWasCounted) {
  // Not on its first result: the heartbeat is what says the agent is alive,
  // and must not wait for a schedule to report.
  core().set_setting("notify", "changes");
  core().set_setting("heartbeat", "1h");
  {
    nscapi::test_helpers::stdout_capture out;
    ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::normalStart));
    EXPECT_FALSE(out.contains("heartbeat")) << "nothing to complain about: " << out.str();
  }
  PB::Metrics::MetricsMessage::Response metrics;
  module_.fetchMetrics(&metrics);
  ASSERT_EQ(metrics.bundles_size(), 1) << "the target's queue runs without a result";

  // Re-entered by a settings reload: the queue is stopped, saved and started
  // again, still without a result.
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::reloadStart));
  EXPECT_NE(saved().find("\"last_heartbeat\":"), std::string::npos) << "saved when the reload stopped it: " << saved();
  module_.unloadModule();
  EXPECT_NE(saved().find("\"last_heartbeat\":"), std::string::npos) << saved();
}

TEST_F(SmtpModuleChannel, AModuleLoadedToRunACommandStartsNoHeartbeat) {
  core().set_setting("notify", "changes");
  core().set_setting("heartbeat", "1h");
  ASSERT_TRUE(load());
  PB::Metrics::MetricsMessage::Response metrics;
  module_.fetchMetrics(&metrics);
  EXPECT_EQ(metrics.bundles_size(), 0);
}

TEST_F(SmtpModuleChannel, AHeartbeatOnATargetThatMailsEveryResultIsAnErrorAndIgnored) {
  core().set_setting("heartbeat", "1h");
  {
    // An error at load, once: not on every result the policy is read for.
    nscapi::test_helpers::stdout_capture out;
    ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::normalStart));
    EXPECT_TRUE(out.contains("SMTP target default: heartbeat = 1h is ignored: heartbeat needs notify = changes")) << out.str();
    submit("disk");
    const std::string said = out.str();
    EXPECT_EQ(said.find("heartbeat", said.find("heartbeat needs") + 20), std::string::npos) << said;
  }
  PB::Metrics::MetricsMessage::Response metrics;
  module_.fetchMetrics(&metrics);
  EXPECT_EQ(metrics.bundles_size(), 0) << "no queue, no heartbeat";
  // And every result is still sent as it arrives.
  EXPECT_NE(submit("disk").payload(0).result().message().find("SMTP send failed"), std::string::npos);
}

TEST_F(SmtpModuleChannel, AHeartbeatThatIsNotATimeIsAnError) {
  core().set_setting("notify", "changes");
  core().set_setting("heartbeat", "daily");
  {
    nscapi::test_helpers::stdout_capture out;
    ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::normalStart));
    EXPECT_TRUE(out.contains("heartbeat = daily is not a time")) << out.str();
  }
  PB::Metrics::MetricsMessage::Response metrics;
  module_.fetchMetrics(&metrics);
  EXPECT_EQ(metrics.bundles_size(), 0) << "no heartbeat, and no result yet";
}
