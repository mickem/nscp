// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// check_ntp_offset and check_radius driven end to end against a scripted UDP
// server on 127.0.0.1, so the socket code, the reply parsing and the result
// each failure is reported as are covered without a real time or RADIUS server.

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio.hpp>
#include <boost/filesystem.hpp>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "check_ntp_offset.h"
#include "check_radius.hpp"
#include "check_radius_protocol.hpp"

namespace {

using boost::asio::ip::udp;
typedef std::vector<unsigned char> datagram;

// Answers every datagram with whatever `reply` returns for it (the count is how
// many came before); each returned datagram is sent in order, none is silence.
class udp_server {
 public:
  typedef std::function<std::vector<datagram>(const datagram &, int)> reply_type;

  explicit udp_server(reply_type reply) : socket_(io_, udp::endpoint(boost::asio::ip::address_v4::loopback(), 0)), reply_(std::move(reply)) {
    port_ = socket_.local_endpoint().port();
    thread_ = std::thread([this] {
      for (;;) {
        datagram buffer(65536);
        udp::endpoint peer;
        boost::system::error_code ec;
        const std::size_t size = socket_.receive_from(boost::asio::buffer(buffer), peer, 0, ec);
        if (stopping_) return;
        if (ec) continue;
        buffer.resize(size);
        for (const datagram &d : reply_(buffer, received_++)) socket_.send_to(boost::asio::buffer(d), peer, 0, ec);
      }
    });
  }
  ~udp_server() {
    stopping_ = true;
    // Unblock the pending receive.
    boost::asio::io_context io;
    udp::socket poke(io, udp::v4());
    boost::system::error_code ec;
    poke.send_to(boost::asio::buffer("x", 1), udp::endpoint(boost::asio::ip::address_v4::loopback(), port_), 0, ec);
    thread_.join();
  }

  std::string port() const { return "port=" + std::to_string(port_); }
  int received() const { return received_; }

 private:
  boost::asio::io_context io_;
  udp::socket socket_;
  reply_type reply_;
  unsigned short port_ = 0;
  std::atomic<bool> stopping_{false};
  std::atomic<int> received_{0};
  std::thread thread_;
};

struct outcome {
  PB::Common::ResultCode code;
  std::string message;
};

typedef void (*check_type)(const PB::Commands::QueryRequestMessage::Request &, PB::Commands::QueryResponseMessage::Response *);

outcome run(const check_type check, const std::vector<std::string> &args) {
  PB::Commands::QueryRequestMessage::Request request;
  for (const std::string &a : args) request.add_arguments(a);
  PB::Commands::QueryResponseMessage::Response response;
  check(request, &response);
  outcome r;
  r.code = response.result();
  for (const auto &line : response.lines()) r.message += line.message();
  return r;
}

bool contains(const std::string &text, const std::string &what) { return text.find(what) != std::string::npos; }

// --- check_ntp_offset -------------------------------------------------------

void put_be32(datagram &d, const std::size_t offset, const std::uint32_t value) {
  for (int i = 0; i < 4; ++i) d[offset + i] = static_cast<unsigned char>(value >> (24 - 8 * i));
}

// A server reply whose clock is `ahead_s` seconds ahead of ours.
datagram ntp_reply(const int stratum, const int ahead_s) {
  datagram d(48, 0);
  d[0] = 0x1c;  // version 3, mode 4 (server)
  d[1] = static_cast<unsigned char>(stratum);
  put_be32(d, 4, 0x00008000);  // root delay 0.5 s
  put_be32(d, 8, 0x00010000);  // root dispersion 1 s
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  const auto seconds = static_cast<std::uint32_t>(now / 1000 + 2208988800LL + ahead_s);
  const auto fraction = static_cast<std::uint32_t>(((now % 1000) << 32) / 1000);
  for (const std::size_t offset : {32, 40}) {
    put_be32(d, offset, seconds);
    put_be32(d, offset + 4, fraction);
  }
  return d;
}

outcome run_ntp(const udp_server &server, std::vector<std::string> extra = {}) {
  std::vector<std::string> args = {"server=127.0.0.1", server.port(), "detail-syntax=%(result)|%(stratum)|%(samples)|%(root_delay)|%(root_dispersion)",
                                   "top-syntax=%(list)"};
  args.insert(args.end(), extra.begin(), extra.end());
  return run(&check_net::check_ntp_offset, args);
}

TEST(CheckNtpLoopback, AServerInSyncIsOk) {
  const udp_server server([](const datagram &request, int) {
    EXPECT_EQ(request.size(), 48u);
    EXPECT_EQ(request[0], 0x1b);
    return std::vector<datagram>{ntp_reply(2, 0)};
  });
  // Wide enough that a stalled test host does not read as an offset.
  const outcome r = run_ntp(server, {"warning=offset > 5000", "critical=offset > 5000 or result != 'ok'"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::OK) << r.message;
  EXPECT_EQ(r.message, "ok|2|1|500|1000");
}

TEST(CheckNtpLoopback, TheOffsetIsLocalMinusServer) {
  const udp_server server([](const datagram &, int) { return std::vector<datagram>{ntp_reply(2, 600)}; });
  // The server is ten minutes ahead, so the local clock is behind: negative.
  const outcome r = run_ntp(server, {"warning=none", "critical=offset_signed < -590000 and offset_signed > -610000"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::CRITICAL) << r.message;
  // And the default thresholds see it whichever way it drifted.
  EXPECT_EQ(run_ntp(server).code, PB::Common::ResultCode::CRITICAL);
}

TEST(CheckNtpLoopback, SamplesAreAllTakenAndMeasured) {
  const udp_server server([](const datagram &, int) { return std::vector<datagram>{ntp_reply(3, 0)}; });
  const outcome r = run_ntp(server, {"samples=3", "warning=none", "critical=jitter = 'unknown'"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::OK) << r.message;
  EXPECT_EQ(r.message, "ok|3|3|500|1000");
  EXPECT_EQ(server.received(), 3);
}

TEST(CheckNtpLoopback, SamplingStopsAtTheFirstFailureAndKeepsTheGoodOnes) {
  const udp_server server([](const datagram &, const int n) { return std::vector<datagram>{n < 2 ? ntp_reply(3, 0) : datagram(12, 0)}; });
  const outcome r = run_ntp(server, {"samples=5"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::CRITICAL);
  EXPECT_EQ(r.message, "short_response|3|2|500|1000");
  EXPECT_EQ(server.received(), 3);
}

TEST(CheckNtpLoopback, UnusableRepliesAreNamed) {
  const struct {
    datagram reply;
    const char *result;
  } cases[] = {
      {datagram(47, 0), "short_response|"},
      {datagram(48, 0), "no_timestamp|"},
      {ntp_reply(0, 0), "kiss_of_death|"},
      {ntp_reply(16, 0), "kiss_of_death|"},
  };
  for (const auto &c : cases) {
    const udp_server server([&c](const datagram &, int) { return std::vector<datagram>{c.reply}; });
    const outcome r = run_ntp(server);
    EXPECT_EQ(r.code, PB::Common::ResultCode::CRITICAL) << c.result;
    EXPECT_EQ(r.message.find(c.result), 0u) << r.message;
  }
}

TEST(CheckNtpLoopback, ASilentServerTimesOut) {
  const udp_server server([](const datagram &, int) { return std::vector<datagram>(); });
  const outcome r = run_ntp(server, {"timeout=100", "samples=5"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::CRITICAL);
  EXPECT_EQ(r.message.find("timeout|0|0|"), 0u) << r.message;
  // One timeout, not one per sample.
  EXPECT_LE(server.received(), 1);
}

TEST(CheckNtpLoopback, TheServersListIsSplitAndTrimmed) {
  const udp_server server([](const datagram &, int) { return std::vector<datagram>{ntp_reply(2, 0)}; });
  const outcome r =
      run(&check_net::check_ntp_offset, {"servers=127.0.0.1, 127.0.0.1 ,,", server.port(), "warning=none", "critical=none", "ok-syntax=%(count)"});
  EXPECT_EQ(r.message, "2");
  EXPECT_EQ(server.received(), 2);
}

TEST(CheckNtpLoopback, BadArgumentsAreRefused) {
  EXPECT_TRUE(contains(run(&check_net::check_ntp_offset, {}).message, "No NTP server specified"));
  const outcome r = run(&check_net::check_ntp_offset, {"server=127.0.0.1", "address-family=ipx"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::UNKNOWN);
  EXPECT_TRUE(contains(r.message, "Invalid address-family: ipx")) << r.message;
}

// --- check_radius -----------------------------------------------------------

#ifdef USE_SSL

namespace radius = check_net::radius;

const std::string kSecret = "shared-secret";

// A correctly signed reply to `request`.
datagram radius_reply(const datagram &request, const unsigned char code, const std::string &secret = kSecret) {
  datagram p(20, 0);
  p[0] = code;
  p[1] = request[1];
  std::copy_n(request.begin() + 4, 16, p.begin() + 4);
  radius::attribute(p, 80, radius::packet(16, 0));
  p[3] = static_cast<unsigned char>(p.size());
  const radius::digest message_authenticator = radius::hmac(p, secret);
  std::copy(message_authenticator.begin(), message_authenticator.end(), p.end() - 16);
  datagram to_sign = p;
  to_sign.insert(to_sign.end(), secret.begin(), secret.end());
  const radius::digest authenticator = radius::md5(to_sign);
  std::copy(authenticator.begin(), authenticator.end(), p.begin() + 4);
  return p;
}

class CheckRadiusLoopback : public ::testing::Test {
 protected:
  boost::filesystem::path root_ = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-radius-%%%%%%%%");

  void SetUp() override { boost::filesystem::create_directories(root_); }
  void TearDown() override {
    boost::system::error_code ec;
    boost::filesystem::remove_all(root_, ec);
  }

  std::string file(const std::string &name, const std::string &content) const {
    const std::string path = (root_ / name).string();
    std::ofstream(path.c_str(), std::ios::binary) << content;
    return path;
  }
  outcome run_radius(const std::string &port, std::vector<std::string> extra) const {
    std::vector<std::string> args = {"host=127.0.0.1", port, "detail-syntax=%(result)|%(reply)", "top-syntax=%(list)"};
    args.insert(args.end(), extra.begin(), extra.end());
    return run(&check_net::check_radius, args);
  }
};

TEST_F(CheckRadiusLoopback, EachModeKnowsTheReplyItWants) {
  const std::string secret = "secret-file=" + file("secret", kSecret + "\r\n");
  const std::string password = "password-file=" + file("password", "pw\n");
  const std::vector<std::string> auth = {secret, "username=probe", password};
  const std::vector<std::string> reject = {secret, "mode=reject"};
  const std::vector<std::string> status = {secret, "mode=status"};
  const struct {
    std::vector<std::string> args;
    unsigned char request_code, reply_code;
    PB::Common::ResultCode code;
    std::string message;
  } cases[] = {
      {auth, 1, 2, PB::Common::ResultCode::OK, "ok|access_accept"},
      {auth, 1, 3, PB::Common::ResultCode::CRITICAL, "unexpected_response|access_reject"},
      {auth, 1, 11, PB::Common::ResultCode::CRITICAL, "unexpected_response|access_challenge"},
      {reject, 1, 3, PB::Common::ResultCode::OK, "ok|access_reject"},
      {reject, 1, 2, PB::Common::ResultCode::CRITICAL, "unexpected_response|access_accept"},
      {status, 12, 2, PB::Common::ResultCode::OK, "ok|access_accept"},
      {status, 12, 5, PB::Common::ResultCode::OK, "ok|accounting_response"},
  };
  for (const auto &c : cases) {
    const udp_server server([&c](const datagram &request, int) {
      EXPECT_EQ(request[0], c.request_code);
      return std::vector<datagram>{radius_reply(request, c.reply_code)};
    });
    const outcome r = run_radius(server.port(), c.args);
    EXPECT_EQ(r.code, c.code) << c.message;
    EXPECT_EQ(r.message, c.message);
  }
}

TEST_F(CheckRadiusLoopback, AForgedReplyIsDiscardedAndTheRealOneStillCounts) {
  const udp_server server(
      [](const datagram &request, int) { return std::vector<datagram>{datagram(4, 0), radius_reply(request, 2, "wrong-secret"), radius_reply(request, 3)}; });
  const outcome r = run_radius(server.port(), {"secret-file=" + file("secret", kSecret), "mode=reject"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::OK);
  EXPECT_EQ(r.message, "ok|access_reject");
}

TEST_F(CheckRadiusLoopback, OnlyAForgedReplyReportsWhyItWasDiscarded) {
  const udp_server server([](const datagram &request, int) { return std::vector<datagram>{radius_reply(request, 3, "wrong-secret")}; });
  // The reply never authenticates, so the check waits out its deadline.
  const outcome r = run_radius(server.port(), {"secret-file=" + file("secret", kSecret), "mode=reject", "timeout=500"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::CRITICAL);
  EXPECT_EQ(r.message, "invalid_authenticator|none");
}

TEST_F(CheckRadiusLoopback, ASilentServerTimesOut) {
  const udp_server server([](const datagram &, int) { return std::vector<datagram>(); });
  const outcome r = run_radius(server.port(), {"secret-file=" + file("secret", kSecret), "mode=status", "timeout=100", "address-family=ipv4"});
  EXPECT_EQ(r.code, PB::Common::ResultCode::CRITICAL);
  EXPECT_EQ(r.message, "timeout|none");
}

TEST_F(CheckRadiusLoopback, AnUnusableSecretFileIsRefusedWithoutNamingIt) {
  for (const std::string &path : {file("empty", ""), file("newline", "\n"), file("two-lines", "a\nb\n"), file("huge", std::string(4097, 'x')),
                                  file("enormous", std::string(5000, 'x')), (root_ / "missing").string()}) {
    const outcome r = run_radius("port=1", {"secret-file=" + path, "mode=status"});
    EXPECT_EQ(r.code, PB::Common::ResultCode::UNKNOWN) << path;
    EXPECT_TRUE(contains(r.message, "check credential files")) << r.message;
    EXPECT_FALSE(contains(r.message, path)) << r.message;
  }
}

TEST_F(CheckRadiusLoopback, ArgumentsThatDoNotFitTheModeAreRefused) {
  const std::string secret = "secret-file=" + file("secret", kSecret);
  const struct {
    std::vector<std::string> args;
    const char *message;
  } cases[] = {
      {{"mode=status"}, "secret-file are required"},
      {{secret, "port=0"}, "port must be"},
      {{secret, "timeout=0"}, "port must be"},
      {{secret, "mode=other"}, "mode must be"},
      {{secret, "mode=status", "nas-identifier=" + std::string(254, 'n')}, "NAS-Identifier must be"},
      {{secret, "mode=auth"}, "auth mode requires"},
      {{secret, "mode=reject", "password-file=x"}, "password-file is only used"},
      {{secret, "mode=status", "username=x"}, "does not send a username"},
      {{secret, "mode=status", "address-family=ipx"}, "Invalid address-family"},
  };
  for (const auto &c : cases) {
    std::vector<std::string> args = {"host=127.0.0.1"};
    args.insert(args.end(), c.args.begin(), c.args.end());
    const outcome r = run(&check_net::check_radius, args);
    EXPECT_EQ(r.code, PB::Common::ResultCode::UNKNOWN) << c.message;
    EXPECT_TRUE(contains(r.message, c.message)) << r.message;
  }
}

#endif  // USE_SSL

}  // namespace
