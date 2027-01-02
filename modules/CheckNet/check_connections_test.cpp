// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Tests for check_connections.
//
// The pure half - the BSD state table and the walk over a pcblist_n buffer
// that the macOS reader uses - runs on every platform, against buffers built here.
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
using check_net::check_connections_internal::count_pcblist_n;
using check_net::check_connections_internal::linux_tcp_state;
using check_net::check_connections_internal::pcblist_counts;

// Builders for a pcblist_n buffer shaped like the one macOS returns: a 24
// byte header and trailer, and per socket an xinpcb_n, an xsocket_n, two
// xsockbuf_n, an xsockstat_n and - for TCP - an xtcpcb_n, each padded to 8.
// Only the offsets the walk reads are real; the item sizes are stand-ins,
// since the walk goes by each item's own length.
const std::size_t kHeader = 24;

void put_u32(std::vector<char> &buffer, const std::size_t at, const std::uint32_t value) { std::memcpy(buffer.data() + at, &value, sizeof(value)); }

void append_header(std::vector<char> &buffer) {
  const std::size_t at = buffer.size();
  buffer.resize(at + kHeader, 0);
  put_u32(buffer, at, static_cast<std::uint32_t>(kHeader));
}

// Appends one item of `len` bytes (padded to 8) and returns where it starts.
std::size_t append_item(std::vector<char> &buffer, const std::uint32_t kind, const std::size_t len) {
  const std::size_t at = buffer.size();
  buffer.resize(at + ((len + 7) & ~static_cast<std::size_t>(7)), 0);
  put_u32(buffer, at, static_cast<std::uint32_t>(len));
  put_u32(buffer, at + 4, kind);
  return at;
}

// One socket. `state` < 0 leaves the TCP control block out, as for UDP.
void append_socket(std::vector<char> &buffer, const unsigned char vflag, const int state) {
  const std::size_t inp = append_item(buffer, 0x010, 104);
  buffer[inp + 44] = static_cast<char>(vflag);
  append_item(buffer, 0x001, 92);   // xsocket_n
  append_item(buffer, 0x002, 32);   // receive buffer
  append_item(buffer, 0x004, 32);   // send buffer
  append_item(buffer, 0x008, 168);  // statistics
  if (state >= 0) {
    const std::size_t tcp = append_item(buffer, 0x020, 208);
    std::memcpy(buffer.data() + tcp + 36, &state, sizeof(state));
  }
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

TEST(CountPcblistN, CountsFamiliesAndStates) {
  std::vector<char> buffer;
  append_header(buffer);
  append_socket(buffer, 0x1, 1);  // IPv4 listener
  append_socket(buffer, 0x1, 4);  // IPv4 established
  append_socket(buffer, 0x1, 4);
  append_socket(buffer, 0x2, 4);  // IPv6 established
  append_socket(buffer, 0x3, 1);  // dual-stack listener: counted as IPv6
  append_socket(buffer, 0x1, 10);
  append_header(buffer);  // the trailer

  pcblist_counts counts;
  ASSERT_TRUE(count_pcblist_n(buffer.data(), buffer.size(), counts));
  EXPECT_EQ(4, counts.v4);
  EXPECT_EQ(2, counts.v6);
  EXPECT_EQ(2, counts.states["LISTEN"]);
  EXPECT_EQ(3, counts.states["ESTABLISHED"]);
  EXPECT_EQ(1, counts.states["TIME_WAIT"]);
  EXPECT_EQ(3u, counts.states.size());
}

TEST(CountPcblistN, UdpSocketsCarryNoState) {
  std::vector<char> buffer;
  append_header(buffer);
  append_socket(buffer, 0x1, -1);
  append_socket(buffer, 0x2, -1);
  append_header(buffer);

  pcblist_counts counts;
  ASSERT_TRUE(count_pcblist_n(buffer.data(), buffer.size(), counts));
  EXPECT_EQ(1, counts.v4);
  EXPECT_EQ(1, counts.v6);
  EXPECT_TRUE(counts.states.empty());
}

TEST(CountPcblistN, AnEmptyTableIsJustTheHeader) {
  // With no sockets the kernel writes the header and returns.
  std::vector<char> buffer;
  append_header(buffer);
  pcblist_counts counts;
  ASSERT_TRUE(count_pcblist_n(buffer.data(), buffer.size(), counts));
  EXPECT_EQ(0, counts.v4);
  EXPECT_EQ(0, counts.v6);
}

TEST(CountPcblistN, StepsOverItemsItDoesNotKnow) {
  // A later macOS may add a kind of item, or lengthen one: each is stepped
  // over by its own length.
  std::vector<char> buffer;
  append_header(buffer);
  append_socket(buffer, 0x1, 4);
  append_item(buffer, 0x800, 52);  // unknown kind, odd length
  const std::size_t inp = append_item(buffer, 0x010, 136);  // a longer xinpcb_n
  buffer[inp + 44] = 0x2;
  const std::size_t tcp = append_item(buffer, 0x020, 240);
  const int listen = 1;
  std::memcpy(buffer.data() + tcp + 36, &listen, sizeof(listen));
  append_header(buffer);

  pcblist_counts counts;
  ASSERT_TRUE(count_pcblist_n(buffer.data(), buffer.size(), counts));
  EXPECT_EQ(1, counts.v4);
  EXPECT_EQ(1, counts.v6);
  EXPECT_EQ(1, counts.states["ESTABLISHED"]);
  EXPECT_EQ(1, counts.states["LISTEN"]);
}

TEST(CountPcblistN, StopsAtATruncatedItem) {
  std::vector<char> buffer;
  append_header(buffer);
  append_socket(buffer, 0x1, 4);
  append_socket(buffer, 0x1, 4);
  buffer.resize(buffer.size() - 8);  // the last item is cut short

  pcblist_counts counts;
  ASSERT_TRUE(count_pcblist_n(buffer.data(), buffer.size(), counts));
  EXPECT_EQ(2, counts.v4);
  EXPECT_EQ(1, counts.states["ESTABLISHED"]);
}

TEST(CountPcblistN, AnItemTooShortForItsFieldIsNotRead) {
  std::vector<char> buffer;
  append_header(buffer);
  append_item(buffer, 0x010, 40);  // ends before inp_vflag
  append_item(buffer, 0x020, 36);  // ends before t_state
  append_header(buffer);

  pcblist_counts counts;
  ASSERT_TRUE(count_pcblist_n(buffer.data(), buffer.size(), counts));
  EXPECT_EQ(0, counts.v4);
  EXPECT_EQ(0, counts.v6);
  EXPECT_TRUE(counts.states.empty());
}

TEST(CountPcblistN, RejectsABufferWithoutAHeader) {
  pcblist_counts counts;
  EXPECT_FALSE(count_pcblist_n(nullptr, 0, counts));

  const std::vector<char> tiny(2, 0);
  EXPECT_FALSE(count_pcblist_n(tiny.data(), tiny.size(), counts));

  // A header that claims to be longer than the buffer, and one of length zero
  // (which would never advance).
  std::vector<char> overlong(kHeader, 0);
  put_u32(overlong, 0, 4096);
  EXPECT_FALSE(count_pcblist_n(overlong.data(), overlong.size(), counts));
  const std::vector<char> zero(kHeader, 0);
  EXPECT_FALSE(count_pcblist_n(zero.data(), zero.size(), counts));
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
