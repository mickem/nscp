// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Tests for check_connections.
//
// The pure half - the BSD state table and the walk over a pcblist buffer that
// the macOS reader uses - runs on every platform, against buffers built here.
//
// The end-to-end half runs where the check has a live reader that a test can
// rely on: /proc/net on Linux and the pcblist sysctls on macOS. It opens its
// own listener and connection first, so there is always at least one LISTEN
// and one ESTABLISHED socket to count no matter what else the host is doing;
// assertions are lower bounds only.

#include "check_connections.h"

#include <gtest/gtest.h>

#include <boost/asio.hpp>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "check_connections_internal.hpp"

namespace {

using check_net::check_connections_internal::bsd_tcp_state;
using check_net::check_connections_internal::count_pcblist;
using check_net::check_connections_internal::linux_tcp_state;
using check_net::check_connections_internal::pcblist_counts;
using check_net::check_connections_internal::pcblist_layout;

// A pcblist buffer with a made-up layout: a 24 byte header and trailer, and
// 64 byte records with the address-family flags at byte 40 and the state at
// byte 48. The real offsets come from the macOS SDK; the walk only needs them
// to be consistent.
const std::size_t kHeader = 24;
const std::size_t kRecord = 64;
const std::size_t kVflag = 40;
const std::size_t kState = 48;

pcblist_layout tcp_layout() {
  pcblist_layout l;
  l.record_size = kRecord;
  l.vflag_offset = kVflag;
  l.has_state = true;
  l.state_offset = kState;
  return l;
}

pcblist_layout udp_layout() {
  pcblist_layout l;
  l.record_size = kRecord;
  l.vflag_offset = kVflag;
  return l;
}

void put_length(std::vector<char> &buffer, const std::size_t at, const std::uint32_t length) { std::memcpy(buffer.data() + at, &length, sizeof(length)); }

void append_header(std::vector<char> &buffer) {
  const std::size_t at = buffer.size();
  buffer.resize(at + kHeader, 0);
  put_length(buffer, at, static_cast<std::uint32_t>(kHeader));
}

void append_record(std::vector<char> &buffer, const unsigned char vflag, const int state, const std::size_t size = kRecord) {
  const std::size_t at = buffer.size();
  buffer.resize(at + size, 0);
  put_length(buffer, at, static_cast<std::uint32_t>(size));
  buffer[at + kVflag] = static_cast<char>(vflag);
  std::memcpy(buffer.data() + at + kState, &state, sizeof(state));
}

}  // namespace

TEST(BsdTcpState, UsesTheSameNamesAsLinux) {
  // BSD numbers the states differently, but every name it maps to is one the
  // Linux table produces too - that is what keeps a threshold portable.
  EXPECT_STREQ("CLOSE", bsd_tcp_state(0));
  EXPECT_STREQ("LISTEN", bsd_tcp_state(1));
  EXPECT_STREQ("SYN_SENT", bsd_tcp_state(2));
  EXPECT_STREQ("SYN_RECV", bsd_tcp_state(3));
  EXPECT_STREQ("ESTABLISHED", bsd_tcp_state(4));
  EXPECT_STREQ("CLOSE_WAIT", bsd_tcp_state(5));
  EXPECT_STREQ("FIN_WAIT1", bsd_tcp_state(6));
  EXPECT_STREQ("CLOSING", bsd_tcp_state(7));
  EXPECT_STREQ("LAST_ACK", bsd_tcp_state(8));
  EXPECT_STREQ("FIN_WAIT2", bsd_tcp_state(9));
  EXPECT_STREQ("TIME_WAIT", bsd_tcp_state(10));
  EXPECT_STREQ("UNKNOWN", bsd_tcp_state(11));
  EXPECT_STREQ("UNKNOWN", bsd_tcp_state(-1));

  for (int bsd = 0; bsd <= 10; ++bsd) {
    bool found = false;
    for (unsigned int lin = 1; lin <= 0x0B; ++lin) found = found || std::string(bsd_tcp_state(bsd)) == linux_tcp_state(lin);
    EXPECT_TRUE(found) << bsd_tcp_state(bsd);
  }
}

TEST(CountPcblist, CountsFamiliesAndStates) {
  std::vector<char> buffer;
  append_header(buffer);
  append_record(buffer, 0x1, 1);  // IPv4 listener
  append_record(buffer, 0x1, 4);  // IPv4 established
  append_record(buffer, 0x1, 4);
  append_record(buffer, 0x2, 4);  // IPv6 established
  append_record(buffer, 0x3, 1);  // dual-stack listener: counted as IPv6
  append_record(buffer, 0x1, 10);
  append_header(buffer);  // the trailer

  pcblist_counts counts;
  ASSERT_TRUE(count_pcblist(buffer.data(), buffer.size(), tcp_layout(), counts));
  EXPECT_EQ(4, counts.v4);
  EXPECT_EQ(2, counts.v6);
  EXPECT_EQ(2, counts.states["LISTEN"]);
  EXPECT_EQ(3, counts.states["ESTABLISHED"]);
  EXPECT_EQ(1, counts.states["TIME_WAIT"]);
  EXPECT_EQ(3u, counts.states.size());
}

TEST(CountPcblist, UdpRecordsCarryNoState) {
  std::vector<char> buffer;
  append_header(buffer);
  append_record(buffer, 0x1, 4);
  append_record(buffer, 0x2, 4);
  append_header(buffer);

  pcblist_counts counts;
  ASSERT_TRUE(count_pcblist(buffer.data(), buffer.size(), udp_layout(), counts));
  EXPECT_EQ(1, counts.v4);
  EXPECT_EQ(1, counts.v6);
  EXPECT_TRUE(counts.states.empty());
}

TEST(CountPcblist, AnEmptyTableIsJustTheHeader) {
  // With no sockets the kernel writes the header and returns.
  std::vector<char> buffer;
  append_header(buffer);
  pcblist_counts counts;
  ASSERT_TRUE(count_pcblist(buffer.data(), buffer.size(), tcp_layout(), counts));
  EXPECT_EQ(0, counts.v4);
  EXPECT_EQ(0, counts.v6);
}

TEST(CountPcblist, LargerRecordsAreWalkedByTheirOwnLength) {
  // A newer kernel may append fields: the record's own length is what moves
  // the walk on, not the size we were compiled with.
  std::vector<char> buffer;
  append_header(buffer);
  append_record(buffer, 0x1, 4, kRecord + 16);
  append_record(buffer, 0x2, 1, kRecord + 16);
  append_header(buffer);

  pcblist_counts counts;
  ASSERT_TRUE(count_pcblist(buffer.data(), buffer.size(), tcp_layout(), counts));
  EXPECT_EQ(1, counts.v4);
  EXPECT_EQ(1, counts.v6);
  EXPECT_EQ(1, counts.states["LISTEN"]);
}

TEST(CountPcblist, StopsAtATruncatedOrUndersizedRecord) {
  std::vector<char> buffer;
  append_header(buffer);
  append_record(buffer, 0x1, 4);
  append_record(buffer, 0x1, 4);
  buffer.resize(buffer.size() - 8);  // the second record is cut short

  pcblist_counts counts;
  ASSERT_TRUE(count_pcblist(buffer.data(), buffer.size(), tcp_layout(), counts));
  EXPECT_EQ(1, counts.v4);

  // A record shorter than the fields we read is not read.
  std::vector<char> small;
  append_header(small);
  append_record(small, 0x1, 4);
  put_length(small, kHeader, static_cast<std::uint32_t>(kRecord - 8));
  pcblist_counts none;
  ASSERT_TRUE(count_pcblist(small.data(), small.size(), tcp_layout(), none));
  EXPECT_EQ(0, none.v4);
}

TEST(CountPcblist, RejectsABufferWithoutAHeader) {
  pcblist_counts counts;
  EXPECT_FALSE(count_pcblist(nullptr, 0, tcp_layout(), counts));

  const std::vector<char> tiny(2, 0);
  EXPECT_FALSE(count_pcblist(tiny.data(), tiny.size(), tcp_layout(), counts));

  // A header that claims to be longer than the buffer, and one of length zero
  // (which would never advance).
  std::vector<char> overlong(kHeader, 0);
  put_length(overlong, 0, 4096);
  EXPECT_FALSE(count_pcblist(overlong.data(), overlong.size(), tcp_layout(), counts));
  const std::vector<char> zero(kHeader, 0);
  EXPECT_FALSE(count_pcblist(zero.data(), zero.size(), tcp_layout(), counts));
}

#if defined(__linux__) || defined(__APPLE__)

namespace {

using boost::asio::ip::tcp;

struct outcome {
  PB::Common::ResultCode code;
  std::string message;
  std::string perf;
};

outcome run(const std::vector<std::string> &args) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_connections");
  for (const std::string &a : args) request.add_arguments(a);
  PB::Commands::QueryResponseMessage::Response response;
  check_net::check_connections(request, &response);
  outcome r;
  r.code = response.result();
  for (int i = 0; i < response.lines_size(); ++i) {
    if (!r.message.empty()) r.message += "\n";
    r.message += response.lines(i).message();
    for (int j = 0; j < response.lines(i).perf_size(); ++j) r.perf += response.lines(i).perf(j).alias() + ";";
  }
  return r;
}

// A listener plus one connection to it: one LISTEN socket and two ESTABLISHED
// ends on 127.0.0.1.
class CheckConnectionsLive : public ::testing::Test {
 protected:
  boost::asio::io_context io_;
  tcp::acceptor acceptor_{io_, tcp::endpoint(boost::asio::ip::address_v4::loopback(), 0)};
  tcp::socket client_{io_};
  tcp::socket server_{io_};

  void SetUp() override {
    client_.connect(acceptor_.local_endpoint());
    acceptor_.accept(server_);
  }
};

}  // namespace

TEST_F(CheckConnectionsLive, TotalBucketCountsOurSockets) {
  const outcome r = run({"detail-syntax=${listen} ${established} ${total_connections}", "show-all"});
  EXPECT_EQ(PB::Common::ResultCode::OK, r.code) << r.message;
  long long listen = 0, established = 0, total = 0;
  const std::string::size_type at = r.message.find(": ");
  ASSERT_NE(std::string::npos, at) << r.message;
  ASSERT_EQ(3, std::sscanf(r.message.c_str() + at + 2, "%lld %lld %lld", &listen, &established, &total)) << r.message;
  EXPECT_GE(listen, 1);
  EXPECT_GE(established, 2);
  EXPECT_GE(total, listen + established);
}

TEST_F(CheckConnectionsLive, PerStateBucketsAreReported) {
  const outcome r = run({"filter=protocol = 'tcp' and family = 'any'", "detail-syntax=${state}=${connections}", "show-all"});
  EXPECT_EQ(PB::Common::ResultCode::OK, r.code) << r.message;
  EXPECT_NE(std::string::npos, r.message.find("LISTEN=")) << r.message;
  EXPECT_NE(std::string::npos, r.message.find("ESTABLISHED=")) << r.message;
}

TEST_F(CheckConnectionsLive, PerProtocolBucketsAreReported) {
  const outcome r = run({"filter=state = 'all' and protocol != 'total'", "detail-syntax=${protocol}/${family}", "show-all"});
  EXPECT_NE(std::string::npos, r.message.find("tcp/ipv4")) << r.message;
  EXPECT_NE(std::string::npos, r.message.find("udp6/ipv6")) << r.message;
}

TEST_F(CheckConnectionsLive, ThresholdsApplyToTheTotal) {
  const outcome r = run({"critical=listen > 0", "detail-syntax=${listen}"});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, r.code) << r.message;
}

TEST_F(CheckConnectionsLive, DefaultPerfdataCoversTheStates) {
  const outcome r = run({});
  EXPECT_NE(std::string::npos, r.perf.find("listen")) << r.perf;
  EXPECT_NE(std::string::npos, r.perf.find("established")) << r.perf;
}

#endif  // __linux__ || __APPLE__
