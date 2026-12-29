// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Tests for the passive submit channel: which submissions are refused before
// anything is sent, what a submitted result says to the core, and that a
// result gearmand never acknowledged is not reported as delivered. The same
// against a real gearmand is tests/gearman-submit.test.ts, which needs docker.

#include "gearman_client.hpp"

#include <gtest/gtest.h>

#include <array>
#include <boost/asio.hpp>
#include <chrono>
#include <map>
#include <nscapi/test_helpers.hpp>
#include <string>
#include <thread>
#include <vector>

using namespace gearman;

namespace {

const char *const kKey = "a shared key";

/**
 * Enough gearmand for one submission: accepts one connection on the loopback
 * interface and answers SUBMIT_JOB_BG with JOB_CREATED, unless told to go
 * quiet. Everything runs on one thread, bounded in time so that a test whose
 * client never shows up fails instead of hanging. stop() joins the thread,
 * after which the recorded packets can be read.
 */
class one_shot_gearmand {
 public:
  explicit one_shot_gearmand(const bool acknowledge = true)
      : acceptor_(io_, boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0)), socket_(io_), acknowledge_(acknowledge) {
    port_ = acceptor_.local_endpoint().port();
    acceptor_.async_accept(socket_, [this](const boost::system::error_code &e) {
      if (e) return;
      connected_ = true;
      read();
    });
    thread_ = std::thread([this] { io_.run_for(std::chrono::seconds(20)); });
  }
  ~one_shot_gearmand() { stop(); }

  std::string port() const { return std::to_string(port_); }

  /** Let a connected client finish (it closes when done), then join. */
  void stop() {
    if (!thread_.joinable()) return;
    boost::asio::post(io_, [this] {
      boost::system::error_code ignored;
      acceptor_.close(ignored);
    });
    thread_.join();
  }

  bool connected() const { return connected_; }
  const std::vector<packet> &submissions() const { return submissions_; }

 private:
  void read() {
    socket_.async_read_some(boost::asio::buffer(chunk_), [this](const boost::system::error_code &e, const std::size_t bytes) {
      if (e) return;
      buffer_.append(chunk_.data(), bytes);
      packet request;
      std::size_t consumed = 0;
      std::string error;
      while (decode_packet(buffer_, request, consumed, error) == decode_result::ok) {
        buffer_.erase(0, consumed);
        if (request.type != packet_type::submit_job_bg) continue;
        submissions_.push_back(request);
        if (!acknowledge_) continue;
        boost::system::error_code ignored;
        boost::asio::write(socket_, boost::asio::buffer(encode_packet(packet_type::job_created, {"H:fake:1"}, packet_magic::response)), ignored);
      }
      read();
    });
  }

  boost::asio::io_context io_;
  boost::asio::ip::tcp::acceptor acceptor_;
  boost::asio::ip::tcp::socket socket_;
  unsigned short port_ = 0;
  bool acknowledge_;
  bool connected_ = false;
  std::array<char, 4096> chunk_{};
  std::string buffer_;
  std::vector<packet> submissions_;
  std::thread thread_;
};

client::destination_container container(const std::map<std::string, std::string> &values) {
  client::destination_container ret;
  for (const auto &value : values) ret.set_string_data(value.first, value.second);
  return ret;
}

class GearmanSubmit : public ::testing::Test {
 protected:
  nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }
  void SetUp() override {
    core().reset();
    core().set_application_version("1.2.3");
  }
  void TearDown() override { core().reset(); }

  void add_result(const std::string &alias, const std::string &command, const PB::Common::ResultCode code, const std::string &message) {
    PB::Commands::QueryResponseMessage::Response *payload = request_.add_payload();
    payload->set_alias(alias);
    payload->set_command(command);
    payload->set_result(code);
    payload->add_lines()->set_message(message);
  }

  PB::Commands::SubmitResponseMessage::Response submit(const std::map<std::string, std::string> &target, const std::string &hostname = "win-srv01") {
    PB::Commands::SubmitResponseMessage response;
    gearman_client::gearman_client_handler handler;
    EXPECT_TRUE(handler.submit(hostname.empty() ? client::destination_container() : container({{"host", hostname}}), container(target), request_, response));
    EXPECT_EQ(response.payload_size(), 1);
    return response.payload(0);
  }

  PB::Commands::SubmitRequestMessage request_;
};

bool succeeded(const PB::Commands::SubmitResponseMessage::Response &response) {
  return response.result().code() == PB::Common::Result_StatusCodeType_STATUS_OK;
}

bool says(const PB::Commands::SubmitResponseMessage::Response &response, const std::string &needle) {
  return response.result().message().find(needle) != std::string::npos;
}

}  // namespace

// ============================================================================
// Reading the target
// ============================================================================

TEST(GearmanConnectionData, ATargetThatSaysNothingIsEncryptedAndUsesTheDefaults) {
  const gearman_client::connection_data con(container({{"address", "monitor.example.com"}}), container({{"host", "win-srv01"}}));
  EXPECT_EQ(con.get_endpoint_string(), "monitor.example.com:4730");
  EXPECT_EQ(con.queue, "check_results");
  EXPECT_TRUE(con.crypto.encryption);
  EXPECT_FALSE(con.insecure);
  EXPECT_EQ(con.sender_hostname, "win-srv01");
}

TEST(GearmanConnectionData, TheTracedLineNeverHoldsTheKey) {
  const gearman_client::connection_data con(container({{"address", "monitor.example.com"}, {"password", kKey}}), container({{"host", "win-srv01"}}));
  EXPECT_EQ(con.crypto.key, kKey);
  EXPECT_EQ(con.to_string().find(kKey), std::string::npos) << con.to_string();
  EXPECT_NE(con.to_string().find("key: <set>"), std::string::npos) << con.to_string();
}

// ============================================================================
// Refused before a connection is opened
// ============================================================================

TEST_F(GearmanSubmit, ATargetWithoutAnAddressIsRefused) {
  add_result("disk", "check_drivesize", PB::Common::ResultCode::OK, "fine");
  const auto response = submit({{"password", kKey}});
  EXPECT_FALSE(succeeded(response));
  EXPECT_TRUE(says(response, "No gearmand to submit to")) << response.result().message();
}

TEST_F(GearmanSubmit, AnEncryptedTargetWithoutAKeySendsNothing) {
  one_shot_gearmand server;
  add_result("disk", "check_drivesize", PB::Common::ResultCode::OK, "fine");
  const auto response = submit({{"host", "127.0.0.1"}, {"port", server.port()}});
  server.stop();
  EXPECT_FALSE(succeeded(response));
  EXPECT_TRUE(says(response, "No key for 127.0.0.1:" + server.port())) << response.result().message();
  EXPECT_FALSE(server.connected());
}

TEST_F(GearmanSubmit, TurningEncryptionOffWithoutInsecureSendsNothing) {
  one_shot_gearmand server;
  add_result("disk", "check_drivesize", PB::Common::ResultCode::OK, "fine");
  // A key does not help: it is not used when encryption is off.
  const auto response = submit({{"host", "127.0.0.1"}, {"port", server.port()}, {"password", kKey}, {"encryption", "false"}});
  server.stop();
  EXPECT_FALSE(succeeded(response));
  EXPECT_TRUE(says(response, "'insecure' is not set")) << response.result().message();
  EXPECT_FALSE(server.connected());
}

TEST_F(GearmanSubmit, AResultForNoHostIsRefusedRatherThanSilentlyDiscardedByTheCore) {
  one_shot_gearmand server;
  add_result("disk", "check_drivesize", PB::Common::ResultCode::OK, "fine");
  const auto response = submit({{"host", "127.0.0.1"}, {"port", server.port()}, {"password", kKey}}, "");
  server.stop();
  EXPECT_FALSE(succeeded(response));
  EXPECT_TRUE(says(response, "No host name to file the result under")) << response.result().message();
  EXPECT_FALSE(server.connected());
}

TEST_F(GearmanSubmit, NoResultsIsNothingToSubmit) {
  const auto response = submit({{"host", "127.0.0.1"}, {"port", "1"}, {"password", kKey}});
  EXPECT_TRUE(succeeded(response)) << response.result().message();
  EXPECT_TRUE(says(response, "Nothing to submit")) << response.result().message();
}

// ============================================================================
// What is sent
// ============================================================================

TEST_F(GearmanSubmit, EachResultIsAnEncryptedPassiveCheckOnTheQueue) {
  one_shot_gearmand server;
  add_result("disk", "check_drivesize", PB::Common::ResultCode::CRITICAL, "C: is full");
  add_result("", "check_cpu", PB::Common::ResultCode::WARNING, "busy");
  add_result("host_check", "check_ok", PB::Common::ResultCode::OK, "alive");
  const auto response = submit({{"host", "127.0.0.1"}, {"port", server.port()}, {"password", kKey}, {"queue", "my_results"}});
  server.stop();
  EXPECT_TRUE(succeeded(response)) << response.result().message();
  ASSERT_EQ(server.submissions().size(), 3u);

  envelope settings;
  settings.key = kKey;
  std::vector<check_result> results;
  for (const packet &submission : server.submissions()) {
    EXPECT_EQ(submission.arg(0), "my_results");
    EXPECT_EQ(submission.arg(1), "") << "a unique id makes gearmand coalesce results";
    results.push_back(parse_result(decode_payload(submission.arg(2), settings)));
  }
  for (const check_result &result : results) {
    EXPECT_EQ(result.type, "passive");
    EXPECT_EQ(result.host_name, "win-srv01");
    EXPECT_EQ(result.source, "NSClient++ 1.2.3 on win-srv01");
    EXPECT_EQ(result.exited_ok, 1);
  }
  EXPECT_EQ(results[0].service_description, "disk");
  EXPECT_EQ(results[0].return_code, 2);
  EXPECT_EQ(results[0].output, "C: is full");
  EXPECT_EQ(results[1].service_description, "check_cpu") << "without an alias the command names the service";
  EXPECT_EQ(results[1].return_code, 1);
  EXPECT_FALSE(results[2].is_service()) << "host_check is the host's own result";
}

TEST_F(GearmanSubmit, WithInsecureTheResultTravelsUnencrypted) {
  one_shot_gearmand server;
  add_result("disk", "check_drivesize", PB::Common::ResultCode::OK, "fine");
  const auto response = submit({{"host", "127.0.0.1"}, {"port", server.port()}, {"encryption", "false"}, {"insecure", "true"}});
  server.stop();
  EXPECT_TRUE(succeeded(response)) << response.result().message();
  ASSERT_EQ(server.submissions().size(), 1u);
  envelope plain;
  plain.encryption = false;
  EXPECT_EQ(parse_result(decode_payload(server.submissions()[0].arg(2), plain)).output, "fine");
}

TEST_F(GearmanSubmit, AResultThatWasNeverAcknowledgedIsNotASuccess) {
  one_shot_gearmand server(false);
  add_result("disk", "check_drivesize", PB::Common::ResultCode::OK, "fine");
  const auto response = submit({{"host", "127.0.0.1"}, {"port", server.port()}, {"password", kKey}, {"timeout", "1"}});
  server.stop();
  EXPECT_EQ(server.submissions().size(), 1u);
  EXPECT_FALSE(succeeded(response));
  EXPECT_TRUE(says(response, "Gearman error: ")) << response.result().message();
}

TEST_F(GearmanSubmit, AnUnreachableServerIsAnErrorNamingIt) {
  std::string port;
  {
    // A port that was free a moment ago: nothing listens on it now.
    one_shot_gearmand gone;
    port = gone.port();
  }
  add_result("disk", "check_drivesize", PB::Common::ResultCode::OK, "fine");
  const auto response = submit({{"host", "127.0.0.1"}, {"port", port}, {"password", kKey}, {"timeout", "5"}});
  EXPECT_FALSE(succeeded(response));
  EXPECT_TRUE(says(response, "127.0.0.1:" + port)) << response.result().message();
}
