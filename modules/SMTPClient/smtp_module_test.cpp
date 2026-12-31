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
#include <boost/asio.hpp>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <map>
#include <mutex>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/protobuf/failures.hpp>
#include <nscapi/test_helpers.hpp>
#include <string>
#include <thread>
#include <vector>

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

// ============================================================================
// include context: the machine's diagnostics in the mail
// ============================================================================

namespace {

// A mail server that takes every mail it is given and keeps what was sent as
// DATA, so a test can read the mail the module built. Plain SMTP, one
// connection at a time, on a loopback port of its own.
class mail_sink {
 public:
  mail_sink() : acceptor_(io_, boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0)) {
    port_ = acceptor_.local_endpoint().port();
    thread_ = std::thread([this] { serve(); });
  }
  ~mail_sink() {
    stopping_ = true;
    // accept() is woken by a connection of our own.
    try {
      boost::asio::io_context io;
      boost::asio::ip::tcp::socket wake(io);
      wake.connect(boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port_));
    } catch (...) {
    }
    if (thread_.joinable()) thread_.join();
  }

  std::string address() const { return "127.0.0.1:" + std::to_string(port_); }

  // The mails taken so far, once there are `count` of them or `wait` is up:
  // headers and body as they were sent, the quoted-printable undone.
  std::vector<std::string> mails(const std::size_t count, const std::chrono::milliseconds wait = std::chrono::seconds(10)) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait_for(lock, wait, [this, count] { return mails_.size() >= count; });
    return mails_;
  }
  // The mails there are after `wait`, for a test that expects no more.
  std::vector<std::string> mails_after(const std::chrono::milliseconds wait) {
    std::this_thread::sleep_for(wait);
    std::lock_guard<std::mutex> lock(mutex_);
    return mails_;
  }

 private:
  static std::string decode(const std::string &data) {
    std::string out;
    for (std::size_t i = 0; i < data.size(); ++i) {
      if (data[i] == '=' && i + 2 < data.size() && data[i + 1] == '\r' && data[i + 2] == '\n') {
        i += 2;
      } else if (data[i] == '=' && i + 2 < data.size() && std::isxdigit(static_cast<unsigned char>(data[i + 1])) &&
                 std::isxdigit(static_cast<unsigned char>(data[i + 2]))) {
        out += static_cast<char>(std::stoi(data.substr(i + 1, 2), nullptr, 16));
        i += 2;
      } else if (data[i] != '\r') {
        out += data[i];
      }
    }
    return out;
  }

  void serve() {
    namespace asio = boost::asio;
    while (!stopping_) {
      boost::system::error_code ec;
      asio::ip::tcp::socket sock(io_);
      acceptor_.accept(sock, ec);
      if (ec || stopping_) return;
      asio::streambuf buf;
      const auto say = [&](const std::string &line) { asio::write(sock, asio::buffer(line + "\r\n"), ec); };
      const auto read_until = [&](const std::string &end) {
        const std::size_t n = asio::read_until(sock, buf, end, ec);
        if (ec) return std::string();
        const std::string text(asio::buffers_begin(buf.data()), asio::buffers_begin(buf.data()) + static_cast<std::ptrdiff_t>(n));
        buf.consume(n);
        return text;
      };
      say("220 sink ESMTP");
      while (!ec) {
        const std::string command = read_until("\r\n");
        if (ec) break;
        if (command.compare(0, 4, "DATA") == 0) {
          say("354 go ahead");
          const std::string data = read_until("\r\n.\r\n");
          if (ec) break;
          {
            std::lock_guard<std::mutex> lock(mutex_);
            mails_.push_back(decode(data));
          }
          cv_.notify_all();
          say("250 taken");
        } else if (command.compare(0, 4, "QUIT") == 0) {
          say("221 bye");
          break;
        } else {
          say("250 ok");
        }
      }
    }
  }

  boost::asio::io_context io_;
  boost::asio::ip::tcp::acceptor acceptor_;
  unsigned short port_ = 0;
  std::atomic<bool> stopping_{false};
  std::mutex mutex_;
  std::condition_variable cv_;
  std::vector<std::string> mails_;
  std::thread thread_;
};

// The core's failed-check log, as far as SMTPClient reads it: one entry, the
// newest, recorded with a diagnostics snapshot of one table.
class failed_checks {
 public:
  // When the newest check failed, relative to now.
  long long seconds_ago = 1;
  PB::Failures::DiagnosticsContext::State state = PB::Failures::DiagnosticsContext::CAPTURED;

  void install() {
    nscapi::test_helpers::stub_core::instance().set_failures_handler([this](const std::string &request, std::string &response) {
      PB::Failures::FailuresRequestMessage asked;
      if (!asked.ParseFromString(request) || asked.payload_size() != 1) return false;
      const PB::Failures::FailuresRequestMessage::Request &r = asked.payload(0);
      {
        std::lock_guard<std::mutex> lock(mutex_);
        calls_.push_back(r.index() != 0 ? "entry " + std::to_string(r.index()) + (r.include_context() ? " with context" : "")
                                        : "list since " + std::to_string(r.since()) + " limit " + std::to_string(r.limit()));
      }
      PB::Failures::FailuresResponseMessage message;
      PB::Failures::FailuresResponseMessage::Response *payload = message.add_payload();
      payload->set_enabled(true);
      payload->set_capture_diagnostics(state != PB::Failures::DiagnosticsContext::DISABLED);
      PB::Failures::FailedCheck *entry = payload->add_entries();
      entry->set_index(41);
      entry->set_timestamp(static_cast<std::int64_t>(std::time(nullptr)) - seconds_ago);
      entry->mutable_response()->set_command("check_cpu");
      PB::Failures::DiagnosticsContext *diagnostics = entry->mutable_diagnostics();
      diagnostics->set_state(state);
      if (state == PB::Failures::DiagnosticsContext::CAPTURED) {
        diagnostics->set_snapshot_id(3);
        diagnostics->set_captured_at(entry->timestamp());
        if (r.include_context()) {
          PB::Diagnostics::Section *top = diagnostics->mutable_snapshot()->add_sections();
          top->set_name("processes.top_cpu");
          top->set_description("Processes using the most CPU");
          top->add_columns()->set_name("name");
          PB::Diagnostics::Column *cpu = top->add_columns();
          cpu->set_name("cpu");
          cpu->set_type(PB::Diagnostics::Column::FLOAT);
          cpu->set_unit("percent");
          PB::Diagnostics::Row *row = top->add_rows();
          row->add_cells()->set_s("acme-indexer <b>");
          row->add_cells()->set_f(87.5);
        }
      }
      response = message.SerializeAsString();
      return true;
    });
  }
  std::vector<std::string> calls() {
    std::lock_guard<std::mutex> lock(mutex_);
    return calls_;
  }

 private:
  std::mutex mutex_;
  std::vector<std::string> calls_;
};

bool has(const std::string &mail, const std::string &needle) { return mail.find(needle) != std::string::npos; }

class SmtpModuleContext : public SmtpModule {
 protected:
  void SetUp() override {
    SmtpModule::SetUp();
    core().set_setting("address", sink_.address());
    core().set_setting("security", "none");
    core().set_setting("timeout", "5");
    // OpenSSL's own paths: the stub core has no ${ca-path} to expand.
    core().set_setting("ca", "none");
    core().set_setting("include context", "diagnostics");
    failures_.install();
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
  // What a mail with the context in it holds, in both of its parts.
  static void expect_context(const std::string &mail) {
    EXPECT_TRUE(has(mail, "Diagnostics of the agent's machine, taken ")) << mail;
    EXPECT_TRUE(has(mail, "Processes using the most CPU\n  name              cpu (percent)\n  acme-indexer <b>  87.5\n")) << mail;
    EXPECT_TRUE(has(mail, "<td style=\"padding:2px 12px 2px 0\">acme-indexer &lt;b&gt;</td><td style=\"padding:2px 12px 2px 0\">87.5</td>")) << mail;
  }
  static void expect_no_context(const std::string &mail) {
    EXPECT_FALSE(has(mail, "Diagnostics")) << mail;
    EXPECT_FALSE(has(mail, "acme-indexer")) << mail;
  }

  mail_sink sink_;
  failed_checks failures_;
};

}  // namespace

TEST_F(SmtpModuleContext, AProblemOnTheChannelIsMailedWithTheDiagnosticsOfTheNewestFailure) {
  ASSERT_TRUE(load());
  const auto response = submit("cpu");
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).result().code(), PB::Common::Result::STATUS_OK) << response.payload(0).result().message();

  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  EXPECT_TRUE(has(mails[0], "Subject: [NSClient++] cpu on ")) << mails[0];
  expect_context(mails[0]);
  // The newest entry is asked for, and then that entry with its snapshot.
  EXPECT_EQ(failures_.calls(), (std::vector<std::string>{"list since 0 limit 1", "entry 41 with context"}));
}

TEST_F(SmtpModuleContext, AnOkResultIsMailedWithoutAndTheCoreIsNotAsked) {
  ASSERT_TRUE(load());
  submit("cpu", PB::Common::ResultCode::OK);

  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  EXPECT_TRUE(has(mails[0], "cpu on ")) << mails[0];
  expect_no_context(mails[0]);
  EXPECT_TRUE(failures_.calls().empty());
}

TEST_F(SmtpModuleContext, WithoutTheSettingNothingIsReadAndNothingAdded) {
  core().set_setting("include context", "none");
  ASSERT_TRUE(load());
  submit("cpu");

  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  expect_no_context(mails[0]);
  EXPECT_TRUE(failures_.calls().empty());
}

TEST_F(SmtpModuleContext, AFailureFromAnotherMomentIsNotTheContextOfThisResult) {
  // The newest failed check is ten minutes old: whatever the machine looked
  // like then is not what it looks like with this result.
  failures_.seconds_ago = 600;
  ASSERT_TRUE(load());
  EXPECT_EQ(submit("cpu").payload(0).result().code(), PB::Common::Result::STATUS_OK);

  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u) << "the mail is sent all the same";
  expect_no_context(mails[0]);
  EXPECT_EQ(failures_.calls(), (std::vector<std::string>{"list since 0 limit 1"})) << "and its snapshot is not fetched";
}

TEST_F(SmtpModuleContext, WithCaptureDiagnosticsOffTheMailGoesWithout) {
  failures_.state = PB::Failures::DiagnosticsContext::DISABLED;
  ASSERT_TRUE(load());
  EXPECT_EQ(submit("cpu").payload(0).result().code(), PB::Common::Result::STATUS_OK);

  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  expect_no_context(mails[0]);
  EXPECT_TRUE(core().has_logged("the mail is sent without context: the newest failed check has no diagnostics (disabled)"));
}

TEST_F(SmtpModuleContext, ACoreWithoutTheFailedCheckLogDoesNotStopTheMail) {
  core().set_failures_handler(nullptr);
  ASSERT_TRUE(load());
  EXPECT_EQ(submit("cpu").payload(0).result().code(), PB::Common::Result::STATUS_OK);

  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  expect_no_context(mails[0]);
}

TEST_F(SmtpModuleContext, AValueThatIsNotKnownIsSaidAtLoadAndIsNone) {
  // `metrics` and `all` are not built; a typo is the same.
  for (const char *value : {"metrics", "all", "diagnostic"}) {
    core().set_setting("include context", value);
    nscapi::test_helpers::stdout_capture out;
    ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::dontStart));
    EXPECT_TRUE(
        out.contains(std::string("SMTP target default: include context = ") + value + " is not known (none or diagnostics): mails are sent without context"))
        << out.str();
  }
  submit("cpu");
  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  expect_no_context(mails[0]);
  EXPECT_TRUE(failures_.calls().empty());
}

TEST_F(SmtpModuleContext, AKnownValueIsNotComplainedAbout) {
  nscapi::test_helpers::stdout_capture out;
  ASSERT_TRUE(load());
  EXPECT_FALSE(out.contains("include context")) << out.str();
}

TEST_F(SmtpModuleContext, TheTestVerbAndTheCommandLineNeverCarryIt) {
  // They send through the same handler as a result on the channel does.
  ASSERT_TRUE(load());
  const auto tested = run_cli(module_, "test", {});
  ASSERT_EQ(tested.payload_size(), 1);
  EXPECT_EQ(tested.payload(0).result(), PB::Common::ResultCode::OK) << tested.payload(0).message();
  run_cli(module_, "", {"--command", "check_cpu", "--result", "2", "--message", "CPU is critical"});

  const std::vector<std::string> mails = sink_.mails(2);
  ASSERT_EQ(mails.size(), 2u);
  EXPECT_TRUE(has(mails[0], "This is a test alert")) << mails[0];
  EXPECT_TRUE(has(mails[1], "CPU is critical")) << mails[1];
  for (const std::string &mail : mails) expect_no_context(mail);
  EXPECT_TRUE(failures_.calls().empty());
}

TEST_F(SmtpModuleContext, ARequestCannotSwitchItOn) {
  // What leaves the host with a mail is the configured target's to say: not
  // a key the request carries for it.
  core().set_setting("include context", "none");
  ASSERT_TRUE(load());
  PB::Commands::SubmitRequestMessage request = channel_result("cpu", PB::Common::ResultCode::CRITICAL);
  request.mutable_header()->set_recipient_id("default");
  PB::Common::Host *host = request.mutable_header()->add_hosts();
  host->set_id("default");
  PB::Common::KeyValue *kvp = host->add_metadata();
  kvp->set_key("include context");
  kvp->set_value("diagnostics");
  PB::Commands::SubmitResponseMessage response;
  module_.handleNotification("SMTP", request, &response);

  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  expect_no_context(mails[0]);
  EXPECT_TRUE(failures_.calls().empty());
}

TEST_F(SmtpModuleContext, ARequestThatChoosesWhereTheMailGoesGetsNoContext) {
  // The target asks for the diagnostics, for its own recipients: a request
  // that names another one gets the mail it asked for, and nothing more.
  core().set_setting("recipient", "ops@example.com");
  ASSERT_TRUE(load());
  PB::Commands::SubmitRequestMessage request = channel_result("cpu", PB::Common::ResultCode::CRITICAL);
  request.mutable_header()->set_recipient_id("default");
  PB::Common::Host *host = request.mutable_header()->add_hosts();
  host->set_id("default");
  PB::Common::KeyValue *kvp = host->add_metadata();
  kvp->set_key("recipient");
  kvp->set_value("someone@elsewhere.example");
  PB::Commands::SubmitResponseMessage response;
  module_.handleNotification("SMTP", request, &response);

  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  EXPECT_TRUE(has(mails[0], "To: someone@elsewhere.example")) << mails[0];
  expect_no_context(mails[0]);
  EXPECT_TRUE(failures_.calls().empty()) << "and the core is not asked for what would not be sent";
}

TEST_F(SmtpModuleContext, ARequestThatChoosesTheServerGetsNoContext) {
  // The same for the server: the entry's address is the one the mail is
  // handed to (the sink again, spelled another way, so that it arrives).
  ASSERT_TRUE(load());
  PB::Commands::SubmitRequestMessage request = channel_result("cpu", PB::Common::ResultCode::CRITICAL);
  request.mutable_header()->set_recipient_id("default");
  PB::Common::Host *host = request.mutable_header()->add_hosts();
  host->set_id("default");
  host->set_address("smtp://" + sink_.address());
  PB::Commands::SubmitResponseMessage response;
  module_.handleNotification("SMTP", request, &response);

  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  expect_no_context(mails[0]);
  EXPECT_TRUE(failures_.calls().empty());
}

TEST_F(SmtpModuleContext, AHostEntryThatChangesNothingKeepsTheContext) {
  // An entry that repeats what the target is configured with is still the
  // configured target's mail.
  core().set_setting("recipient", "ops@example.com");
  ASSERT_TRUE(load());
  PB::Commands::SubmitRequestMessage request = channel_result("cpu", PB::Common::ResultCode::CRITICAL);
  request.mutable_header()->set_recipient_id("default");
  PB::Common::Host *host = request.mutable_header()->add_hosts();
  host->set_id("default");
  PB::Common::KeyValue *kvp = host->add_metadata();
  kvp->set_key("recipient");
  kvp->set_value("ops@example.com");
  PB::Commands::SubmitResponseMessage response;
  module_.handleNotification("SMTP", request, &response);

  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  expect_context(mails[0]);
}

TEST_F(SmtpModuleContext, OnlyTheTargetsThatAskForItGetIt) {
  // Two targets for one result: the one with the setting, and one without.
  core().set_setting("include context", "none");
  core().set_keys("targets", {{"ops", ""}, {"audit", ""}});
  core().set_setting("targets/ops", "include context", "diagnostics");
  core().set_setting("targets/ops", "recipient", "ops@example.com");
  core().set_setting("targets/audit", "recipient", "audit@example.com");
  ASSERT_TRUE(load());
  PB::Commands::SubmitRequestMessage request = channel_result("cpu", PB::Common::ResultCode::CRITICAL);
  request.mutable_header()->set_recipient_id("audit,ops,audit");
  PB::Commands::SubmitResponseMessage response;
  module_.handleNotification("SMTP", request, &response);
  ASSERT_EQ(response.payload_size(), 3);

  const std::vector<std::string> mails = sink_.mails(3);
  ASSERT_EQ(mails.size(), 3u);
  for (const std::string &mail : mails) {
    if (has(mail, "To: ops@example.com")) {
      expect_context(mail);
    } else {
      EXPECT_TRUE(has(mail, "To: audit@example.com")) << mail;
      expect_no_context(mail);
    }
  }
  EXPECT_EQ(failures_.calls().size(), 2u) << "read once for the result, not once a target";
}

TEST_F(SmtpModuleContext, ATargetThatMailsChangesAddsItToTheProblemAndNotToTheRecovery) {
  core().set_setting("notify", "changes");
  ASSERT_TRUE(load());
  EXPECT_EQ(submit("cpu").payload(0).result().message(), "Tracked by SMTP target default");
  std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  EXPECT_TRUE(has(mails[0], "Subject: [PROBLEM] cpu on ")) << mails[0];
  expect_context(mails[0]);
  // Read when the mail was built, on the target's own thread.
  EXPECT_EQ(failures_.calls(), (std::vector<std::string>{"list since 0 limit 1", "entry 41 with context"}));

  // WARNING is a change of the same incident, and says something is wrong.
  submit("cpu", PB::Common::ResultCode::WARNING);
  mails = sink_.mails(2);
  ASSERT_EQ(mails.size(), 2u);
  EXPECT_TRUE(has(mails[1], "Subject: [CHANGE] cpu on ")) << mails[1];
  expect_context(mails[1]);
  EXPECT_EQ(failures_.calls().size(), 4u);

  submit("cpu", PB::Common::ResultCode::OK);
  mails = sink_.mails(3);
  ASSERT_EQ(mails.size(), 3u);
  EXPECT_TRUE(has(mails[2], "Subject: [RECOVERY] cpu on ")) << mails[2];
  expect_no_context(mails[2]);
  EXPECT_EQ(failures_.calls().size(), 4u) << "the core is not asked for a recovery";
}

TEST_F(SmtpModuleContext, ATrackedResultARequestRedirectedGetsNoContext) {
  // The same rule on the target's own thread, where the mail is built.
  core().set_setting("notify", "changes");
  core().set_setting("recipient", "ops@example.com");
  ASSERT_TRUE(load());
  PB::Commands::SubmitRequestMessage request = channel_result("cpu", PB::Common::ResultCode::CRITICAL);
  request.mutable_header()->set_recipient_id("default");
  PB::Common::Host *host = request.mutable_header()->add_hosts();
  host->set_id("default");
  PB::Common::KeyValue *kvp = host->add_metadata();
  kvp->set_key("recipient");
  kvp->set_value("someone@elsewhere.example");
  PB::Commands::SubmitResponseMessage response;
  module_.handleNotification("SMTP", request, &response);

  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  EXPECT_TRUE(has(mails[0], "Subject: [PROBLEM] cpu on ")) << mails[0];
  EXPECT_TRUE(has(mails[0], "To: someone@elsewhere.example")) << mails[0];
  expect_no_context(mails[0]);
  EXPECT_TRUE(failures_.calls().empty());
}

TEST_F(SmtpModuleContext, ATrackedResultIsMatchedAgainstWhenItArrived) {
  core().set_setting("notify", "changes");
  failures_.seconds_ago = 600;
  ASSERT_TRUE(load());
  submit("cpu");
  const std::vector<std::string> mails = sink_.mails(1);
  ASSERT_EQ(mails.size(), 1u);
  EXPECT_TRUE(has(mails[0], "Subject: [PROBLEM] cpu on ")) << mails[0];
  expect_no_context(mails[0]);
  EXPECT_EQ(failures_.calls(), (std::vector<std::string>{"list since 0 limit 1"}));
}

TEST_F(SmtpModuleContext, AHeartbeatNeverCarriesIt) {
  core().set_setting("notify", "changes");
  core().set_setting("heartbeat", "1s");
  ASSERT_TRUE(module_.loadModuleEx("", NSCAPI::normalStart));
  submit("cpu");
  // The problem, and within a second or two the first heartbeat.
  std::vector<std::string> mails = sink_.mails(2);
  ASSERT_GE(mails.size(), 2u);
  bool beat = false;
  for (const std::string &mail : mails) {
    if (!has(mail, "Subject: [Heartbeat] ")) continue;
    beat = true;
    expect_no_context(mail);
  }
  EXPECT_TRUE(beat) << "no heartbeat among the " << mails.size() << " mails";
  EXPECT_EQ(failures_.calls().size(), 2u) << "asked for the problem alone";
}

TEST_F(SmtpModuleContext, TheReceiveTimeIsNotPartOfWhatIsSaved) {
  // What a target saves of a result is as large as it was.
  core().set_setting("notify", "changes");
  core().set_setting("notify removed", "true");
  ASSERT_TRUE(load());
  submit("cpu");
  sink_.mails(1);
  module_.unloadModule();
  const nscapi::core_helper::storage_map entries =
      nscapi::core_helper(nscapi::plugin_singleton->get_core(), module_.get_id()).get_storage_strings("smtp.notifications", true);
  const auto found = entries.find("default");
  ASSERT_NE(found, entries.end());
  EXPECT_NE(found->second.find("\"cpu\":"), std::string::npos) << found->second;
  EXPECT_EQ(found->second.find("received"), std::string::npos) << found->second;
  EXPECT_EQ(found->second.find("acme-indexer"), std::string::npos) << found->second;
}
