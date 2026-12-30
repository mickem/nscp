// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// op5_client against a scripted OP5 Monitor on 127.0.0.1: the API calls the
// worker makes to register the host, submit its checks and deregister again,
// and what a submission makes of each answer. The module class around it has
// its own suite (op5_module_test.cpp), which also defines the plugin
// singleton this binary needs.
//
// The client's worker starts with the client and does one full round before
// it looks at the stop flag, so stop() is what makes a test deterministic: it
// joins a worker that has finished its round.

#include "op5_client.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <boost/asio.hpp>
#include <boost/json.hpp>
#include <functional>
#include <mutex>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/test_helpers.hpp>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace json = boost::json;

namespace {

using boost::asio::ip::tcp;
typedef std::vector<std::string> strings;

struct api_call {
  std::string line;  // "POST /api/config/host"
  std::string head;
  std::string body;
};

// Serves one request per connection until it is destroyed, answering each
// through `reply`, which returns the status and the body.
class fake_monitor {
 public:
  typedef std::function<std::pair<int, std::string>(const api_call &)> reply_type;

  explicit fake_monitor(reply_type reply) : acceptor_(io_, tcp::endpoint(boost::asio::ip::address_v4::loopback(), 0)), reply_(std::move(reply)) {
    port_ = acceptor_.local_endpoint().port();
    thread_ = std::thread([this] { serve(); });
  }
  ~fake_monitor() {
    stopping_ = true;
    // Unblock the pending accept.
    boost::asio::io_context io;
    tcp::socket poke(io);
    boost::system::error_code ec;
    poke.connect(tcp::endpoint(boost::asio::ip::address_v4::loopback(), port_), ec);
    thread_.join();
  }

  std::string url() const { return "http://127.0.0.1:" + std::to_string(port_); }
  std::vector<api_call> calls() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return calls_;
  }
  strings lines() const {
    strings out;
    for (const api_call &c : calls()) out.push_back(c.line);
    return out;
  }

 private:
  void serve() {
    while (!stopping_) {
      tcp::socket socket(io_);
      boost::system::error_code ec;
      acceptor_.accept(socket, ec);
      if (ec || stopping_) return;

      std::string data;
      const std::size_t head_size = boost::asio::read_until(socket, boost::asio::dynamic_buffer(data), "\r\n\r\n", ec);
      if (ec) continue;
      api_call call;
      call.head = data.substr(0, head_size);
      call.body = data.substr(head_size);
      const std::string::size_type length = call.head.find("Content-Length: ");
      const std::size_t wanted = length == std::string::npos ? 0 : std::stoul(call.head.substr(length + 16));
      if (call.body.size() < wanted) {
        std::string rest(wanted - call.body.size(), '\0');
        boost::asio::read(socket, boost::asio::buffer(&rest[0], rest.size()), ec);
        call.body += rest;
      }
      call.line = call.head.substr(0, call.head.find(" HTTP/"));
      {
        const std::lock_guard<std::mutex> lock(mutex_);
        calls_.push_back(call);
      }
      const std::pair<int, std::string> answer = reply_(call);
      boost::asio::write(socket,
                         boost::asio::buffer("HTTP/1.1 " + std::to_string(answer.first) + " Status\r\nConnection: close\r\nContent-Length: " +
                                             std::to_string(answer.second.size()) + "\r\n\r\n" + answer.second),
                         ec);
    }
  }

  boost::asio::io_context io_;
  tcp::acceptor acceptor_;
  reply_type reply_;
  unsigned short port_ = 0;
  std::atomic<bool> stopping_{false};
  mutable std::mutex mutex_;
  std::vector<api_call> calls_;
  std::thread thread_;
};

const char *const kHostQuery = "GET /api/filter/query";
const char *const kHostCheck = "POST /api/command/PROCESS_HOST_CHECK_RESULT";
const char *const kServiceCheck = "POST /api/command/PROCESS_SERVICE_CHECK_RESULT";
const char *const kSave = "POST /api/config/change";

bool is_host_query(const api_call &call) { return call.line.compare(0, std::string(kHostQuery).size(), kHostQuery) == 0; }

// A monitor that already knows the host and accepts everything.
std::pair<int, std::string> accept_all(const api_call &call) { return {200, is_host_query(call) ? R"([{"name":"web01"}])" : "{}"}; }

class Op5ClientTest : public ::testing::Test {
 protected:
  nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }
  void SetUp() override { core().reset(); }
  void TearDown() override { core().reset(); }

  static op5_config config_for(const fake_monitor &monitor) {
    op5_config config;
    config.hostname = "web01";
    config.url = monitor.url();
    config.username = "user";
    config.password = "secret";
    config.tls_version = "1.2+";
    config.verify_mode = "peer";
    // Long enough that only stop() ends the wait between two rounds.
    config.interval = 3600;
    return config;
  }
  // Start a client, let it do one round and stop it.
  static void run_one_round(const op5_config &config) {
    op5_client client(nscapi::plugin_singleton->get_core(), 42, config);
    client.stop();
  }
  // The JSON bodies of every call to this endpoint.
  static std::vector<json::value> bodies_of(const fake_monitor &monitor, const std::string &line) {
    std::vector<json::value> out;
    for (const api_call &c : monitor.calls()) {
      if (c.line == line) out.push_back(json::parse(c.body));
    }
    return out;
  }
  static bool has_line(const fake_monitor &monitor, const std::string &line) {
    const strings lines = monitor.lines();
    return std::find(lines.begin(), lines.end(), line) != lines.end();
  }
};

TEST_F(Op5ClientTest, AKnownHostIsOnlyReportedAsUp) {
  const fake_monitor monitor(accept_all);
  run_one_round(config_for(monitor));

  const std::vector<api_call> calls = monitor.calls();
  ASSERT_EQ(calls.size(), 2u);
  EXPECT_TRUE(is_host_query(calls[0])) << calls[0].line;
  EXPECT_NE(calls[0].line.find("web01"), std::string::npos) << calls[0].line;
  EXPECT_EQ(calls[1].line, kHostCheck);
  EXPECT_EQ(json::parse(calls[1].body), json::parse(R"({"host_name":"web01","status_code":0,"plugin_output":"OK"})"));
  // base64("user:secret")
  for (const api_call &c : calls) EXPECT_NE(c.head.find("Authorization: Basic dXNlcjpzZWNyZXQ=\r\n"), std::string::npos) << c.head;
}

TEST_F(Op5ClientTest, AnUnknownHostIsRegisteredWithItsGroupsAndSaved) {
  const fake_monitor monitor([](const api_call &call) { return std::make_pair(200, std::string(is_host_query(call) ? "[]" : "{}")); });
  op5_config config = config_for(monitor);
  config.hostgroups = "linux";
  config.contactgroups = "admins";
  run_one_round(config);

  const strings lines = monitor.lines();
  ASSERT_EQ(lines.size(), 4u);
  EXPECT_EQ(strings(lines.begin() + 1, lines.end()), (strings{"POST /api/config/host", kSave, kHostCheck}));
  const json::value host = bodies_of(monitor, "POST /api/config/host").at(0);
  EXPECT_EQ(host.at("host_name"), "web01");
  EXPECT_EQ(host.at("hostgroups"), "linux");
  EXPECT_EQ(host.at("contact_groups"), "admins");
  EXPECT_FALSE(host.at("address").as_string().empty());
}

TEST_F(Op5ClientTest, GroupsThatAreNotConfiguredAreLeftOut) {
  const fake_monitor monitor([](const api_call &call) { return std::make_pair(200, std::string(is_host_query(call) ? "[]" : "{}")); });
  run_one_round(config_for(monitor));
  const json::value host = bodies_of(monitor, "POST /api/config/host").at(0);
  EXPECT_EQ(host.as_object().if_contains("hostgroups"), nullptr);
  EXPECT_EQ(host.as_object().if_contains("contact_groups"), nullptr);
}

TEST_F(Op5ClientTest, TheHostIsRemovedOnExitOnlyWhenAskedTo) {
  const std::string remove = "DELETE /api/config/host/web01";
  {
    const fake_monitor monitor(accept_all);
    run_one_round(config_for(monitor));
    EXPECT_FALSE(has_line(monitor, remove));
  }
  const fake_monitor monitor(accept_all);
  op5_config config = config_for(monitor);
  config.deregister = true;
  run_one_round(config);
  const strings lines = monitor.lines();
  ASSERT_GE(lines.size(), 2u);
  EXPECT_EQ(strings(lines.end() - 2, lines.end()), (strings{remove, kSave}));
}

TEST_F(Op5ClientTest, EachCheckIsRunAndSubmittedUnderItsName) {
  core().set_query_result("check_cpu", PB::Common::ResultCode::WARNING, "load is high");
  const fake_monitor monitor(accept_all);
  op5_config config = config_for(monitor);
  config.checks["CPU"] = "check_cpu warn=80";
  config.checks["Gone"] = "check_gone";
  run_one_round(config);

  const std::vector<json::value> results = bodies_of(monitor, kServiceCheck);
  ASSERT_EQ(results.size(), 2u);
  EXPECT_EQ(results[0], json::parse(R"({"host_name":"web01","service_description":"CPU","status_code":1,"plugin_output":"load is high"})"));
  // A check that cannot run is reported, not left to go stale.
  EXPECT_EQ(results[1],
            json::parse(R"({"host_name":"web01","service_description":"Gone","status_code":3,"plugin_output":"Failed to execute command: check_gone"})"));

  ASSERT_EQ(core().queries().size(), 2u);
  const PB::Commands::QueryRequestMessage::Request &query = core().queries()[0].payload(0);
  EXPECT_EQ(query.command(), "check_cpu");
  ASSERT_EQ(query.arguments_size(), 1);
  EXPECT_EQ(query.arguments(0), "warn=80");
}

TEST_F(Op5ClientTest, AMissingServiceIsCreatedAndTheResultSentAgain) {
  std::atomic<bool> created{false};
  const fake_monitor monitor([&created](const api_call &call) -> std::pair<int, std::string> {
    if (call.line == "POST /api/config/service") created = true;
    if (call.line == kServiceCheck && !created) return {404, "no such service"};
    return accept_all(call);
  });
  op5_client client(nscapi::plugin_singleton->get_core(), 42, config_for(monitor));
  client.stop();
  const std::size_t before = monitor.lines().size();

  std::string status;
  EXPECT_TRUE(client.send_a_check("CPU", 2, "too high", status));
  EXPECT_EQ(status, "Submitted CPU to web01");
  const strings lines = monitor.lines();
  EXPECT_EQ(strings(lines.begin() + before, lines.end()), (strings{kServiceCheck, "POST /api/config/service", kSave, kServiceCheck}));
  const json::value service = bodies_of(monitor, "POST /api/config/service").at(0);
  EXPECT_EQ(service.at("service_description"), "CPU");
  EXPECT_EQ(service.at("host_name"), "web01");
}

// One attempt at creating it: a monitor that keeps answering 404 must not be
// asked forever.
TEST_F(Op5ClientTest, AServiceThatCannotBeCreatedIsGivenUpOn) {
  const fake_monitor monitor([](const api_call &call) -> std::pair<int, std::string> {
    if (call.line == kServiceCheck) return {404, ""};
    if (call.line == "POST /api/config/service" || call.line == kSave) return {500, "no"};
    return accept_all(call);
  });
  op5_client client(nscapi::plugin_singleton->get_core(), 42, config_for(monitor));
  client.stop();
  std::string status;
  EXPECT_FALSE(client.send_a_check("CPU", 2, "too high", status));
  EXPECT_EQ(status, "Service CPU does not exist on web01");
  EXPECT_EQ(bodies_of(monitor, kServiceCheck).size(), 2u);
}

TEST_F(Op5ClientTest, ARefusedSubmissionSaysWhy) {
  const fake_monitor monitor([](const api_call &) { return std::make_pair(403, std::string("bad login")); });
  op5_client client(nscapi::plugin_singleton->get_core(), 42, config_for(monitor));
  client.stop();
  std::string status;
  EXPECT_FALSE(client.send_a_check("CPU", 0, "ok", status));
  EXPECT_EQ(status, "Failed to submit CPU result: web01: 403: bad login");
  // No name, or the reserved one, is the host itself.
  for (const std::string alias : {"", "host_check"}) {
    EXPECT_FALSE(client.send_a_check(alias, 0, "ok", status));
    EXPECT_EQ(status, "Failed to submit host check to web01: 403: bad login");
  }
}

// Registering is best effort: the results are still worth sending to a
// monitor whose answer about the host made no sense.
TEST_F(Op5ClientTest, AnUnreadableHostAnswerDoesNotStopTheResults) {
  const fake_monitor monitor([](const api_call &call) { return std::make_pair(200, std::string(is_host_query(call) ? "<html>" : "{}")); });
  run_one_round(config_for(monitor));
  EXPECT_TRUE(has_line(monitor, kHostCheck));
}

TEST_F(Op5ClientTest, AMonitorThatIsNotThereIsAnErrorNotACrash) {
  op5_config config;
  {
    const fake_monitor monitor(accept_all);
    config = config_for(monitor);
  }
  op5_client client(nscapi::plugin_singleton->get_core(), 42, config);
  client.stop();
  std::string status;
  EXPECT_FALSE(client.send_a_check("", 0, "ok", status));
  EXPECT_EQ(status, "Failed to submit host check to web01: Failed to connect to host");
}

}  // namespace
