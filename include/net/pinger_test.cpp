// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <net/icmp_header.hpp>
#include <net/ipv4_header.hpp>
#include <net/pinger.hpp>
#include <chrono>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

// ============================================================================
// result_container tests
// ============================================================================

TEST(ResultContainer, DefaultConstruction) {
  const result_container r;
  EXPECT_EQ(0u, r.num_send_);
  EXPECT_EQ(0u, r.num_replies_);
  EXPECT_EQ(0u, r.num_timeouts_);
  EXPECT_EQ(0u, r.length_);
  EXPECT_EQ(0, r.sequence_number_);
  EXPECT_EQ(-1, r.ttl_);  // unknown until a reply carries one
  EXPECT_EQ(0u, r.time_);
  EXPECT_TRUE(r.destination_.empty());
  EXPECT_TRUE(r.ip_.empty());
}

TEST(ResultContainer, MembersAreAssignable) {
  result_container r;
  r.destination_ = "example.com";
  r.ip_ = "93.184.216.34";
  r.num_send_ = 5;
  r.num_replies_ = 4;
  r.num_timeouts_ = 1;
  r.length_ = 64;
  r.sequence_number_ = 3;
  r.ttl_ = 128;
  r.time_ = 42;

  EXPECT_EQ("example.com", r.destination_);
  EXPECT_EQ("93.184.216.34", r.ip_);
  EXPECT_EQ(5u, r.num_send_);
  EXPECT_EQ(4u, r.num_replies_);
  EXPECT_EQ(1u, r.num_timeouts_);
  EXPECT_EQ(64u, r.length_);
  EXPECT_EQ(3, r.sequence_number_);
  EXPECT_EQ(128, r.ttl_);
  EXPECT_EQ(42u, r.time_);
}

// ============================================================================
// icmp_header tests
// ============================================================================

TEST(IcmpHeader, DefaultConstruction) {
  const icmp_header hdr;
  EXPECT_EQ(0, hdr.type());
  EXPECT_EQ(0, hdr.code());
  EXPECT_EQ(0, hdr.checksum());
  EXPECT_EQ(0, hdr.identifier());
  EXPECT_EQ(0, hdr.sequence_number());
}

TEST(IcmpHeader, SetType) {
  icmp_header hdr;
  hdr.type(icmp_header::echo_request);
  EXPECT_EQ(icmp_header::echo_request, hdr.type());
  EXPECT_EQ(8, hdr.type());
}

TEST(IcmpHeader, SetCode) {
  icmp_header hdr;
  hdr.code(3);
  EXPECT_EQ(3, hdr.code());
}

TEST(IcmpHeader, SetChecksum) {
  icmp_header hdr;
  hdr.checksum(0xABCD);
  EXPECT_EQ(0xABCD, hdr.checksum());
}

TEST(IcmpHeader, SetIdentifier) {
  icmp_header hdr;
  hdr.identifier(12345);
  EXPECT_EQ(12345, hdr.identifier());
}

TEST(IcmpHeader, SetSequenceNumber) {
  icmp_header hdr;
  hdr.sequence_number(42);
  EXPECT_EQ(42, hdr.sequence_number());
}

TEST(IcmpHeader, SetIdentifierMaxValue) {
  icmp_header hdr;
  hdr.identifier(0xFFFF);
  EXPECT_EQ(0xFFFF, hdr.identifier());
}

TEST(IcmpHeader, SetSequenceNumberMaxValue) {
  icmp_header hdr;
  hdr.sequence_number(0xFFFF);
  EXPECT_EQ(0xFFFF, hdr.sequence_number());
}

TEST(IcmpHeader, MultipleFieldsAreIndependent) {
  icmp_header hdr;
  hdr.type(icmp_header::echo_reply);
  hdr.code(5);
  hdr.checksum(0x1234);
  hdr.identifier(0x5678);
  hdr.sequence_number(0x9ABC);

  EXPECT_EQ(icmp_header::echo_reply, hdr.type());
  EXPECT_EQ(5, hdr.code());
  EXPECT_EQ(0x1234, hdr.checksum());
  EXPECT_EQ(0x5678, hdr.identifier());
  EXPECT_EQ(0x9ABC, hdr.sequence_number());
}

TEST(IcmpHeader, TypeConstants) {
  EXPECT_EQ(0, icmp_header::echo_reply);
  EXPECT_EQ(3, icmp_header::destination_unreachable);
  EXPECT_EQ(4, icmp_header::source_quench);
  EXPECT_EQ(5, icmp_header::redirect);
  EXPECT_EQ(8, icmp_header::echo_request);
  EXPECT_EQ(11, icmp_header::time_exceeded);
  EXPECT_EQ(12, icmp_header::parameter_problem);
  EXPECT_EQ(13, icmp_header::timestamp_request);
  EXPECT_EQ(14, icmp_header::timestamp_reply);
  EXPECT_EQ(15, icmp_header::info_request);
  EXPECT_EQ(16, icmp_header::info_reply);
  EXPECT_EQ(17, icmp_header::address_request);
  EXPECT_EQ(18, icmp_header::address_reply);
}

TEST(IcmpHeader, IcmpV6TypeConstants) {
  // ICMPv6 (RFC 4443) reuses the header layout but renumbers echo: 128/129
  // rather than 8/0. Sending an ICMPv4 type 8 over an ICMPv6 socket gets no
  // reply, so these must not be confused.
  EXPECT_EQ(128, icmp_header::echo_request_v6);
  EXPECT_EQ(129, icmp_header::echo_reply_v6);
  EXPECT_NE(static_cast<int>(icmp_header::echo_request), static_cast<int>(icmp_header::echo_request_v6));
  EXPECT_NE(static_cast<int>(icmp_header::echo_reply), static_cast<int>(icmp_header::echo_reply_v6));
}

// ============================================================================
// icmp_header serialization round-trip
// ============================================================================

TEST(IcmpHeader, SerializeDeserializeRoundTrip) {
  icmp_header original;
  original.type(icmp_header::echo_request);
  original.code(0);
  original.identifier(0x1234);
  original.sequence_number(0x0001);
  original.checksum(0xABCD);

  // Serialize to stream
  std::stringstream ss;
  ss << original;
  EXPECT_EQ(8u, ss.str().size());

  // Deserialize from stream
  icmp_header parsed;
  ss >> parsed;
  EXPECT_TRUE(ss.good());

  EXPECT_EQ(original.type(), parsed.type());
  EXPECT_EQ(original.code(), parsed.code());
  EXPECT_EQ(original.checksum(), parsed.checksum());
  EXPECT_EQ(original.identifier(), parsed.identifier());
  EXPECT_EQ(original.sequence_number(), parsed.sequence_number());
}

TEST(IcmpHeader, DeserializeFromTooShortStream) {
  std::stringstream ss;
  ss.write("\x08\x00\x00", 3);  // only 3 bytes, need 8

  icmp_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.fail());
}

// ============================================================================
// compute_checksum tests
// ============================================================================

TEST(IcmpHeader, ComputeChecksumEmptyBody) {
  icmp_header hdr;
  hdr.type(icmp_header::echo_request);
  hdr.code(0);
  hdr.identifier(0x0001);
  hdr.sequence_number(0x0001);

  std::string body;
  compute_checksum(hdr, body.begin(), body.end());

  // Checksum should be non-zero for a valid header
  EXPECT_NE(0, hdr.checksum());
}

TEST(IcmpHeader, ComputeChecksumIsConsistent) {
  icmp_header hdr1;
  hdr1.type(icmp_header::echo_request);
  hdr1.code(0);
  hdr1.identifier(0x1234);
  hdr1.sequence_number(0x0005);

  std::string body = "Hello, World!";
  compute_checksum(hdr1, body.begin(), body.end());

  icmp_header hdr2;
  hdr2.type(icmp_header::echo_request);
  hdr2.code(0);
  hdr2.identifier(0x1234);
  hdr2.sequence_number(0x0005);
  compute_checksum(hdr2, body.begin(), body.end());

  EXPECT_EQ(hdr1.checksum(), hdr2.checksum());
}

TEST(IcmpHeader, ComputeChecksumDifferentBodiesProduceDifferentChecksums) {
  auto make_header = []() {
    icmp_header hdr;
    hdr.type(icmp_header::echo_request);
    hdr.code(0);
    hdr.identifier(0x0001);
    hdr.sequence_number(0x0001);
    return hdr;
  };

  icmp_header hdr1 = make_header();
  std::string body1 = "AAAA";
  compute_checksum(hdr1, body1.begin(), body1.end());

  icmp_header hdr2 = make_header();
  std::string body2 = "BBBB";
  compute_checksum(hdr2, body2.begin(), body2.end());

  EXPECT_NE(hdr1.checksum(), hdr2.checksum());
}

TEST(IcmpHeader, ComputeChecksumDifferentSequenceNumbersProduceDifferentChecksums) {
  std::string body = "test";

  icmp_header hdr1;
  hdr1.type(icmp_header::echo_request);
  hdr1.code(0);
  hdr1.identifier(0x0001);
  hdr1.sequence_number(1);
  compute_checksum(hdr1, body.begin(), body.end());

  icmp_header hdr2;
  hdr2.type(icmp_header::echo_request);
  hdr2.code(0);
  hdr2.identifier(0x0001);
  hdr2.sequence_number(2);
  compute_checksum(hdr2, body.begin(), body.end());

  EXPECT_NE(hdr1.checksum(), hdr2.checksum());
}

TEST(IcmpHeader, ComputeChecksumOddLengthBody) {
  icmp_header hdr;
  hdr.type(icmp_header::echo_request);
  hdr.code(0);
  hdr.identifier(0x0001);
  hdr.sequence_number(0x0001);

  std::string body = "ABC";  // odd length
  compute_checksum(hdr, body.begin(), body.end());
  EXPECT_NE(0, hdr.checksum());
}

TEST(IcmpHeader, ComputeChecksumVerifyOnesComplement) {
  // After computing checksum, summing the entire header+body should yield 0xFFFF
  // (one's complement arithmetic)
  icmp_header hdr;
  hdr.type(icmp_header::echo_request);
  hdr.code(0);
  hdr.identifier(0x0001);
  hdr.sequence_number(0x0001);

  std::string body = "test data";
  compute_checksum(hdr, body.begin(), body.end());

  // Verify: sum type+code, checksum, identifier, sequence_number, and body
  unsigned int sum = (hdr.type() << 8) + hdr.code() + hdr.checksum() + hdr.identifier() + hdr.sequence_number();

  auto it = body.begin();
  while (it != body.end()) {
    sum += (static_cast<unsigned char>(*it++) << 8);
    if (it != body.end()) sum += static_cast<unsigned char>(*it++);
  }
  sum = (sum >> 16) + (sum & 0xFFFF);
  sum += (sum >> 16);

  EXPECT_EQ(0xFFFF, static_cast<unsigned short>(sum));
}

// ============================================================================
// ipv4_header tests
// ============================================================================

TEST(Ipv4Header, DefaultConstruction) {
  const ipv4_header hdr;
  EXPECT_EQ(0, hdr.version());
  EXPECT_EQ(0, hdr.header_length());
  EXPECT_EQ(0, hdr.type_of_service());
  EXPECT_EQ(0, hdr.total_length());
  EXPECT_EQ(0, hdr.identification());
  EXPECT_FALSE(hdr.dont_fragment());
  EXPECT_FALSE(hdr.more_fragments());
  EXPECT_EQ(0, hdr.fragment_offset());
  EXPECT_EQ(0, hdr.time_to_live());
  EXPECT_EQ(0, hdr.protocol());
  EXPECT_EQ(0, hdr.header_checksum());
}

// Build a minimal valid IPv4 header byte array (20 bytes, no options)
static std::string make_ipv4_header_bytes(unsigned char ttl, unsigned char protocol, const std::string &src_ip_str, const std::string &dst_ip_str,
                                          unsigned short total_len = 20, unsigned short identification = 0, bool dont_fragment = false,
                                          bool more_fragments = false, unsigned short fragment_offset = 0) {
  unsigned char bytes[20] = {};
  // Version (4) + IHL (5 = 20 bytes)
  bytes[0] = 0x45;
  // TOS
  bytes[1] = 0;
  // Total length
  bytes[2] = static_cast<unsigned char>(total_len >> 8);
  bytes[3] = static_cast<unsigned char>(total_len & 0xFF);
  // Identification
  bytes[4] = static_cast<unsigned char>(identification >> 8);
  bytes[5] = static_cast<unsigned char>(identification & 0xFF);
  // Flags + fragment offset
  unsigned short flags_frag = fragment_offset & 0x1FFF;
  if (dont_fragment) flags_frag |= 0x4000;
  if (more_fragments) flags_frag |= 0x2000;
  bytes[6] = static_cast<unsigned char>(flags_frag >> 8);
  bytes[7] = static_cast<unsigned char>(flags_frag & 0xFF);
  // TTL
  bytes[8] = ttl;
  // Protocol
  bytes[9] = protocol;
  // Header checksum (leave as 0 for test purposes)
  bytes[10] = 0;
  bytes[11] = 0;

  // Parse IP addresses
  const auto src = boost::asio::ip::make_address_v4(src_ip_str).to_bytes();
  const auto dst = boost::asio::ip::make_address_v4(dst_ip_str).to_bytes();
  for (int i = 0; i < 4; ++i) {
    bytes[12 + i] = src[i];
    bytes[16 + i] = dst[i];
  }

  return {reinterpret_cast<const char *>(bytes), 20};
}

TEST(Ipv4Header, ParseMinimalHeader) {
  const std::string raw = make_ipv4_header_bytes(64, 1, "192.168.1.1", "10.0.0.1");

  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;

  EXPECT_TRUE(ss.good());
  EXPECT_EQ(4, hdr.version());
  EXPECT_EQ(20, hdr.header_length());
  EXPECT_EQ(64, hdr.time_to_live());
  EXPECT_EQ(1, hdr.protocol());  // ICMP
  EXPECT_EQ(boost::asio::ip::make_address_v4("192.168.1.1"), hdr.source_address());
  EXPECT_EQ(boost::asio::ip::make_address_v4("10.0.0.1"), hdr.destination_address());
}

TEST(Ipv4Header, ParseTTLValues) {
  const unsigned char ttl_values[] = {0, 1, 64, 128, 255};
  for (unsigned char ttl : ttl_values) {
    std::string raw = make_ipv4_header_bytes(ttl, 6, "127.0.0.1", "127.0.0.1");
    std::stringstream ss(raw);
    ipv4_header hdr;
    ss >> hdr;
    EXPECT_TRUE(ss.good());
    EXPECT_EQ(ttl, hdr.time_to_live());
  }
}

TEST(Ipv4Header, ParseProtocol) {
  // ICMP = 1, TCP = 6, UDP = 17
  constexpr unsigned char protos[] = {1, 6, 17};
  for (unsigned char proto : protos) {
    std::string raw = make_ipv4_header_bytes(128, proto, "10.0.0.1", "10.0.0.2");
    std::stringstream ss(raw);
    ipv4_header hdr;
    ss >> hdr;
    EXPECT_TRUE(ss.good());
    EXPECT_EQ(proto, hdr.protocol());
  }
}

TEST(Ipv4Header, ParseTotalLength) {
  const std::string raw = make_ipv4_header_bytes(64, 1, "1.2.3.4", "5.6.7.8", 1500);
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.good());
  EXPECT_EQ(1500, hdr.total_length());
}

TEST(Ipv4Header, ParseIdentification) {
  const std::string raw = make_ipv4_header_bytes(64, 1, "1.2.3.4", "5.6.7.8", 20, 0xABCD);
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.good());
  EXPECT_EQ(0xABCD, hdr.identification());
}

TEST(Ipv4Header, ParseDontFragmentFlag) {
  const std::string raw = make_ipv4_header_bytes(64, 1, "1.2.3.4", "5.6.7.8", 20, 0, true, false);
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.good());
  EXPECT_TRUE(hdr.dont_fragment());
  EXPECT_FALSE(hdr.more_fragments());
}

TEST(Ipv4Header, ParseMoreFragmentsFlag) {
  const std::string raw = make_ipv4_header_bytes(64, 1, "1.2.3.4", "5.6.7.8", 20, 0, false, true);
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.good());
  EXPECT_FALSE(hdr.dont_fragment());
  EXPECT_TRUE(hdr.more_fragments());
}

TEST(Ipv4Header, ParseBothFlags) {
  const std::string raw = make_ipv4_header_bytes(64, 1, "1.2.3.4", "5.6.7.8", 20, 0, true, true);
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.good());
  EXPECT_TRUE(hdr.dont_fragment());
  EXPECT_TRUE(hdr.more_fragments());
}

TEST(Ipv4Header, ParseFragmentOffset) {
  const std::string raw = make_ipv4_header_bytes(64, 1, "1.2.3.4", "5.6.7.8", 20, 0, false, false, 185);
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.good());
  EXPECT_EQ(185, hdr.fragment_offset());
}

TEST(Ipv4Header, ParseSourceAddress) {
  const std::string raw = make_ipv4_header_bytes(64, 1, "172.16.254.1", "8.8.8.8");
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.good());
  EXPECT_EQ(boost::asio::ip::make_address_v4("172.16.254.1"), hdr.source_address());
}

TEST(Ipv4Header, ParseDestinationAddress) {
  const std::string raw = make_ipv4_header_bytes(64, 1, "10.0.0.1", "192.168.100.200");
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.good());
  EXPECT_EQ(boost::asio::ip::make_address_v4("192.168.100.200"), hdr.destination_address());
}

TEST(Ipv4Header, ParseWrongVersionFailsStream) {
  // Build a header with version 6 instead of 4
  std::string raw = make_ipv4_header_bytes(64, 1, "1.2.3.4", "5.6.7.8");
  raw[0] = 0x65;  // version 6, IHL 5
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.fail());
}

TEST(Ipv4Header, ParseTooShortStreamFails) {
  std::stringstream ss;
  ss.write("\x45\x00\x00\x14\x00\x00", 6);  // only 6 bytes, need 20
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.fail());
}

TEST(Ipv4Header, ParseWithOptions) {
  // Build a header with IHL = 6 (24 bytes = 20 + 4 bytes options)
  std::string raw = make_ipv4_header_bytes(64, 1, "1.2.3.4", "5.6.7.8");
  raw[0] = 0x46;  // version 4, IHL 6 (24 bytes)
  // Append 4 bytes of options
  raw.append(4, '\0');
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.good());
  EXPECT_EQ(4, hdr.version());
  EXPECT_EQ(24, hdr.header_length());
}

TEST(Ipv4Header, ParseInvalidIhlTooLargeFails) {
  // IHL = 0xF = 15, meaning 60 bytes header, but options_length = 40
  std::string raw = make_ipv4_header_bytes(64, 1, "1.2.3.4", "5.6.7.8");
  raw[0] = 0x4F;  // version 4, IHL 15 (60 bytes)
  // Only 20 bytes provided, need 60 → stream should fail due to insufficient data
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.fail());
}

// ============================================================================
// Combined ipv4 + icmp header parsing (simulating a received ICMP echo reply)
// ============================================================================

TEST(IcmpEchoReply, ParseCombinedIpv4AndIcmpHeaders) {
  // Build IPv4 header
  std::string ip_raw = make_ipv4_header_bytes(64, 1, "8.8.8.8", "192.168.1.100", 28);

  // Build ICMP echo reply header
  icmp_header icmp_reply;
  icmp_reply.type(icmp_header::echo_reply);
  icmp_reply.code(0);
  icmp_reply.identifier(0x1234);
  icmp_reply.sequence_number(0x0001);
  icmp_reply.checksum(0);  // not verifying checksum in this test

  std::stringstream icmp_ss;
  icmp_ss << icmp_reply;
  std::string icmp_raw = icmp_ss.str();

  // Combine
  std::string combined = ip_raw + icmp_raw;
  std::stringstream ss(combined);

  ipv4_header ipv4_hdr;
  icmp_header icmp_hdr;
  ss >> ipv4_hdr >> icmp_hdr;

  EXPECT_TRUE(ss.good());
  EXPECT_EQ(4, ipv4_hdr.version());
  EXPECT_EQ(64, ipv4_hdr.time_to_live());
  EXPECT_EQ(boost::asio::ip::make_address_v4("8.8.8.8"), ipv4_hdr.source_address());

  EXPECT_EQ(icmp_header::echo_reply, icmp_hdr.type());
  EXPECT_EQ(0, icmp_hdr.code());
  EXPECT_EQ(0x1234, icmp_hdr.identifier());
  EXPECT_EQ(0x0001, icmp_hdr.sequence_number());
}

TEST(IcmpEchoReply, PayloadLengthCalculation) {
  // Total length 84 (20 IP header + 8 ICMP header + 56 payload)
  const std::string ip_raw = make_ipv4_header_bytes(64, 1, "8.8.8.8", "192.168.1.1", 84);

  std::stringstream ss(ip_raw);
  ipv4_header ipv4_hdr;
  ss >> ipv4_hdr;

  EXPECT_TRUE(ss.good());
  const std::size_t icmp_length = ipv4_hdr.total_length() - ipv4_hdr.header_length();
  EXPECT_EQ(64u, icmp_length);  // 8 byte ICMP header + 56 byte payload
}

// ============================================================================
// icmp_header overwrite behavior
// ============================================================================

TEST(IcmpHeader, OverwriteFieldsPreservesOtherFields) {
  icmp_header hdr;
  hdr.type(icmp_header::echo_request);
  hdr.code(0);
  hdr.identifier(0xAAAA);
  hdr.sequence_number(0xBBBB);

  // Overwrite only identifier
  hdr.identifier(0xCCCC);
  EXPECT_EQ(icmp_header::echo_request, hdr.type());
  EXPECT_EQ(0, hdr.code());
  EXPECT_EQ(0xCCCC, hdr.identifier());
  EXPECT_EQ(0xBBBB, hdr.sequence_number());
}

// ============================================================================
// ipv4_header address edge cases
// ============================================================================

TEST(Ipv4Header, ParseLoopbackAddress) {
  std::string raw = make_ipv4_header_bytes(64, 1, "127.0.0.1", "127.0.0.1");
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.good());
  EXPECT_EQ(boost::asio::ip::make_address_v4("127.0.0.1"), hdr.source_address());
  EXPECT_EQ(boost::asio::ip::make_address_v4("127.0.0.1"), hdr.destination_address());
}

TEST(Ipv4Header, ParseBroadcastAddress) {
  const std::string raw = make_ipv4_header_bytes(1, 1, "255.255.255.255", "0.0.0.0");
  std::stringstream ss(raw);
  ipv4_header hdr;
  ss >> hdr;
  EXPECT_TRUE(ss.good());
  EXPECT_EQ(boost::asio::ip::make_address_v4("255.255.255.255"), hdr.source_address());
  EXPECT_EQ(boost::asio::ip::make_address_v4("0.0.0.0"), hdr.destination_address());
}

// ============================================================================
// pinger construction (requires no actual network)
// ============================================================================

TEST(Pinger, RejectsADestinationWithNoAddressInTheRequestedFamily) {
  // Resolution happens before the (privileged) raw socket is opened, so this
  // case is reachable without any capability: an IPv4 literal simply has no
  // IPv6 address, and the pinger must say so rather than silently pinging over
  // the other family.
  boost::asio::io_context io_service;
  result_container result;
  EXPECT_THROW(pinger(io_service, result, "127.0.0.1", 1000, 42, "payload", net::address_family::ipv6), std::exception);
  EXPECT_THROW(pinger(io_service, result, "::1", 1000, 42, "payload", net::address_family::ipv4), std::exception);
}

TEST(Pinger, PingerSendsToResolvedEndpointOverIpv6) {
  boost::asio::io_context io_service;
  result_container result;
  try {
    pinger p(io_service, result, "::1", 1000, 42, "payload", net::address_family::ipv6);
  } catch (const std::exception &e) {
    GTEST_SKIP() << "Skipping: unable to create ICMPv6 socket or resolve address: " << e.what();
  }
  EXPECT_EQ("::1", result.destination_);
  EXPECT_EQ("::1", result.ip_);
  EXPECT_EQ(0u, result.num_send_);
}

TEST(Pinger, PingerSendsToResolvedEndpoint) {
  // Construct a pinger targeting localhost — constructor resolves the name
  // but does not send until ping() is called
  boost::asio::io_context io_service;
  result_container result;

  // Use "127.0.0.1" which resolves without DNS
  try {
    pinger p(io_service, result, "127.0.0.1", 1000, 42, "payload");
  } catch (const boost::system::system_error &e) {
    GTEST_SKIP() << "Skipping: unable to create ICMP socket or resolve address: " << e.what();
  } catch (const std::exception &e) {
    GTEST_SKIP() << "Skipping: pinger construction failed: " << e.what();
  }

  EXPECT_EQ("127.0.0.1", result.destination_);
  EXPECT_EQ("127.0.0.1", result.ip_);
  EXPECT_EQ(0u, result.num_send_);
  EXPECT_EQ(0u, result.num_replies_);
  EXPECT_EQ(0u, result.num_timeouts_);
}

TEST(Pinger, ResolveFailureThrowsWithDestinationInMessage) {
  // RFC 2606 reserves .invalid, so this name can never resolve. The pinger
  // must surface the failure as a runtime_error naming the destination —
  // this happens before any (privileged) raw socket is opened.
  boost::asio::io_context io_service;
  result_container result;
  try {
    pinger p(io_service, result, "no-such-host.invalid", 1000, 42, "payload");
    FAIL() << "expected resolve failure for reserved .invalid name";
  } catch (const std::runtime_error &e) {
    EXPECT_NE(std::string(e.what()).find("no-such-host.invalid"), std::string::npos) << e.what();
    EXPECT_NE(std::string(e.what()).find("Failed to resolve"), std::string::npos) << e.what();
  }
  // Nothing was sent and the result container carries no endpoint.
  EXPECT_EQ(0u, result.num_send_);
  EXPECT_TRUE(result.ip_.empty());
}

// ============================================================================
// End-to-end loopback ping — needs an ICMP socket: a raw one (CAP_NET_RAW /
// root), or failing that the datagram one the pinger falls back to
//
// Everything past socket-open in pinger.hpp (start_send, handle_receive,
// handle_timeout, the TTL socket option) only runs against a real raw socket:
// there is no seam to inject a fake transport. This test exercises the whole
// send/receive path against 127.0.0.1 when the privilege is available and
// skips (rather than fails) when it is not.
// ============================================================================

TEST(Pinger, EndToEndLoopbackPing) {
  boost::asio::io_context io_service;
  result_container result;
  const std::string payload = "nscp-pinger-test";
  std::unique_ptr<pinger> p;
  try {
    // ttl=64 also exercises the unicast::hops constructor branch.
    p = std::unique_ptr<pinger>(new pinger(io_service, result, "127.0.0.1", 2000, 0x4242, payload, net::address_family::ipv4, 64));
  } catch (const std::exception &e) {
    GTEST_SKIP() << "no ICMP socket available (needs CAP_NET_RAW/root, or a ping socket): " << e.what();
  }

  p->ping();
  io_service.run();

  EXPECT_EQ(1u, result.num_send_);
  EXPECT_EQ(1, result.sequence_number_);
  EXPECT_EQ("127.0.0.1", result.ip_);
  // Exactly one of the two outcomes happens: the reply was parsed (timer
  // cancelled) or the single receive saw something else and the timer fired.
  // On loopback a raw socket sees our own echo request as well as the reply,
  // and handle_receive does not re-arm, so a timeout here is legitimate.
  EXPECT_EQ(1u, result.num_replies_ + result.num_timeouts_);
  if (result.num_replies_ == 1) {
    ASSERT_EQ(1u, result.rtts_.size());
    EXPECT_EQ(result.time_, result.rtts_.back());
    // A raw IPv4 reply carries the IP header and so the TTL. Without the
    // privilege the pinger falls back to a datagram socket, where Linux strips
    // the header and the TTL is unknown.
    if (p->is_datagram())
      EXPECT_TRUE(result.ttl_ == -1 || result.ttl_ > 0) << result.ttl_;
    else
      EXPECT_GT(result.ttl_, 0);
    EXPECT_GE(result.length_, 8u + payload.size());
  }
}

// ============================================================================
// The unprivileged path: a datagram ICMP socket
// ============================================================================

TEST(IcmpSocketProtocol, DescribesTheSocketToOpen) {
  const auto raw4 = net::icmp_socket_protocol::raw(false);
  EXPECT_EQ(AF_INET, raw4.family());
  EXPECT_EQ(SOCK_RAW, raw4.type());
  EXPECT_EQ(IPPROTO_ICMP, raw4.protocol());
  EXPECT_FALSE(raw4.is_datagram());

  const auto dgram6 = net::icmp_socket_protocol::datagram(true);
  EXPECT_EQ(AF_INET6, dgram6.family());
  EXPECT_EQ(SOCK_DGRAM, dgram6.type());
  EXPECT_EQ(IPPROTO_ICMPV6, dgram6.protocol());
  EXPECT_TRUE(dgram6.is_datagram());

  EXPECT_EQ(raw4, net::icmp_socket_protocol::raw(false));
  EXPECT_NE(raw4, net::icmp_socket_protocol::datagram(false));
  EXPECT_NE(raw4, net::icmp_socket_protocol::raw(true));
}

TEST(IcmpSocketProtocol, OnlyAPermissionErrorIsWorthAnotherSocketType) {
  EXPECT_TRUE(net::is_permission_error(boost::asio::error::access_denied));
  EXPECT_TRUE(net::is_permission_error(boost::asio::error::no_permission));
  EXPECT_FALSE(net::is_permission_error(boost::asio::error::address_family_not_supported));
  EXPECT_FALSE(net::is_permission_error(boost::system::error_code()));
}

TEST(Ipv4HeaderLength, FindsTheHeaderAMacDatagramSocketDelivers) {
  // A 20 byte IPv4 header followed by an echo reply.
  std::vector<unsigned char> packet(28, 0);
  packet[0] = 0x45;
  EXPECT_EQ(20u, net::ipv4_header_length(packet.data(), packet.size()));

  // With 4 bytes of options.
  std::vector<unsigned char> with_options(32, 0);
  with_options[0] = 0x46;
  EXPECT_EQ(24u, net::ipv4_header_length(with_options.data(), with_options.size()));
}

TEST(Ipv4HeaderLength, ABareEchoReplyHasNoHeader) {
  // What a Linux ping socket delivers: the ICMP message, type 0 first.
  const std::vector<unsigned char> reply = {0, 0, 0x12, 0x34, 0x42, 0x42, 0, 1, 'h', 'e', 'l', 'l', 'o', ' ', 'w', 'o', 'r', 'l', 'd', '!', '!', '!'};
  EXPECT_EQ(0u, net::ipv4_header_length(reply.data(), reply.size()));
}

TEST(Ipv4HeaderLength, RejectsWhatCannotBeAHeader) {
  EXPECT_EQ(0u, net::ipv4_header_length(nullptr, 0));

  std::vector<unsigned char> too_short(19, 0);
  too_short[0] = 0x45;
  EXPECT_EQ(0u, net::ipv4_header_length(too_short.data(), too_short.size()));

  // A header length below the 20 byte minimum.
  std::vector<unsigned char> bad_ihl(28, 0);
  bad_ihl[0] = 0x44;
  EXPECT_EQ(0u, net::ipv4_header_length(bad_ihl.data(), bad_ihl.size()));

  // A header that claims to be longer than the packet.
  std::vector<unsigned char> overlong(28, 0);
  overlong[0] = 0x4F;
  EXPECT_EQ(0u, net::ipv4_header_length(overlong.data(), overlong.size()));

  // IPv6 version nibble.
  std::vector<unsigned char> v6(48, 0);
  v6[0] = 0x60;
  EXPECT_EQ(0u, net::ipv4_header_length(v6.data(), v6.size()));
}

// The same loopback ping over the socket an unprivileged agent gets. macOS
// opens one for anybody; Linux only for the groups in
// net.ipv4.ping_group_range, which is closed by default on some distributions
// and in most containers - so this skips where the socket is refused.
//
// Unlike a raw socket, a ping socket on Linux receives only its own replies,
// so there the reply must arrive; on macOS the socket also sees the request
// looping back, which the pinger now reads past.
TEST(Pinger, EndToEndLoopbackPingOverADatagramSocket) {
  boost::asio::io_context io_service;
  result_container result;
  const std::string payload = "nscp-pinger-test";
  std::unique_ptr<pinger> p;
  try {
    p = std::unique_ptr<pinger>(
        new pinger(io_service, result, "127.0.0.1", 2000, 0x4243, payload, net::address_family::ipv4, 64, pinger::socket_mode::datagram));
  } catch (const std::exception &e) {
    GTEST_SKIP() << "datagram ICMP socket unavailable (net.ipv4.ping_group_range on Linux): " << e.what();
  }
  EXPECT_TRUE(p->is_datagram());

  p->ping();
  io_service.run();

  EXPECT_EQ(1u, result.num_send_);
  EXPECT_EQ(1u, result.num_replies_);
  EXPECT_EQ(0u, result.num_timeouts_);
  ASSERT_EQ(1u, result.rtts_.size());
  // The ICMP header plus the payload, whether or not an IP header came along.
  EXPECT_EQ(8u + payload.size(), result.length_);
  // The TTL is there exactly when the IP header was (macOS), and unknown
  // otherwise (Linux) - never a made-up number.
  EXPECT_TRUE(result.ttl_ == -1 || result.ttl_ > 0) << result.ttl_;
}

TEST(Pinger, RawModeDoesNotFallBack) {
  boost::asio::io_context io_service;
  result_container result;
  try {
    const pinger p(io_service, result, "127.0.0.1", 2000, 0x4244, "payload", net::address_family::ipv4, 0, pinger::socket_mode::raw);
    EXPECT_FALSE(p.is_datagram());
  } catch (const std::exception &) {
    // No privilege for a raw socket: refusing is the point of the mode.
    SUCCEED();
  }
}

// ============================================================================
// Which reply is ours, and addresses that need no resolver
// ============================================================================

TEST(SameHost, ComparesAddressesWithoutTheIpv6Scope) {
  using boost::asio::ip::make_address;
  EXPECT_TRUE(net::same_host(make_address("192.0.2.1"), make_address("192.0.2.1")));
  EXPECT_FALSE(net::same_host(make_address("192.0.2.1"), make_address("192.0.2.2")));
  EXPECT_TRUE(net::same_host(make_address("2001:db8::1"), make_address("2001:db8::1")));
  EXPECT_FALSE(net::same_host(make_address("2001:db8::1"), make_address("2001:db8::2")));
  // Different families never match, not even a v4-mapped address.
  EXPECT_FALSE(net::same_host(make_address("127.0.0.1"), make_address("::ffff:127.0.0.1")));

  // The kernel reports a link-local sender with its interface; the address we
  // were given usually has none.
  boost::asio::ip::address_v6 scoped = boost::asio::ip::make_address_v6("fe80::1");
  scoped.scope_id(3);
  EXPECT_TRUE(net::same_host(scoped, make_address("fe80::1")));
}

TEST(Pinger, AnAddressIsNotHandedToTheResolver) {
  // "::1" with no family pinned used to go through the resolver, which only
  // returns addresses of a family the host has a route for - so it failed to
  // resolve on a machine without IPv6 connectivity. Opening the socket can
  // still fail (no privilege, no IPv6 at all); resolving must not.
  boost::asio::io_context io_service;
  result_container result;
  try {
    pinger p(io_service, result, "::1", 1000, 42, "payload");
    EXPECT_EQ("::1", result.ip_);
  } catch (const std::runtime_error &e) {
    EXPECT_EQ(std::string::npos, std::string(e.what()).find("Failed to resolve")) << e.what();
  }
}

// A reply from another host must not be taken for ours. Two pingers with the
// same identifier, as two nscp processes can have: one to 127.0.0.1 and one to
// 127.0.0.2. A raw socket, and a datagram one on macOS, is handed every echo
// reply that reaches the host, so each pinger sees the other's reply, with a
// matching identifier and sequence number. Only the sender tells them apart.
// 127.0.0.2 answers on Linux and not on macOS, where this is the dead host
// that used to be reported as alive.
TEST(Pinger, AReplyFromAnotherHostIsNotOurs) {
  boost::asio::io_context io_service;
  result_container first;
  result_container second;
  std::unique_ptr<pinger> a;
  std::unique_ptr<pinger> b;
  try {
    a = std::unique_ptr<pinger>(new pinger(io_service, first, "127.0.0.1", 1000, 0x4250, "payload", net::address_family::ipv4));
    b = std::unique_ptr<pinger>(new pinger(io_service, second, "127.0.0.2", 1000, 0x4250, "payload", net::address_family::ipv4));
  } catch (const std::exception &e) {
    GTEST_SKIP() << "no ICMP socket available (needs CAP_NET_RAW/root, or a ping socket): " << e.what();
  }
  try {
    a->ping();
    b->ping();
  } catch (const std::exception &e) {
    GTEST_SKIP() << "cannot send to 127.0.0.2 here: " << e.what();
  }
  io_service.run();

  EXPECT_EQ(1u, first.num_replies_ + first.num_timeouts_);
  EXPECT_EQ(1u, second.num_replies_ + second.num_timeouts_);
  if (first.num_replies_ == 1) EXPECT_EQ("127.0.0.1", first.reply_ip_);
  if (second.num_replies_ == 1) EXPECT_EQ("127.0.0.2", second.reply_ip_);
}

// A timeout that lands between two replies meant for other pingers must end
// the ping. A raw ICMP socket is handed every echo reply that reaches the
// host. When two of them are waiting, the first is read and - not being ours -
// the pinger listens again; that second receive completes at once and its
// handler is queued behind the timeout, which closes the socket. The handler
// then ran with no error on a closed socket, listened again, failed with "bad
// descriptor" and called itself for ever.
//
// Set up exactly that: a ping to an address that never answers (192.0.2.1,
// TEST-NET-1), two replies from 127.0.0.1 to other pingers waiting in its
// socket, and its timeout already expired before the io_context first runs.
TEST(Pinger, ATimeoutBetweenTwoForeignRepliesEndsThePing) {
  boost::asio::io_context io_service;
  result_container result;
  std::unique_ptr<pinger> silent;
  try {
    silent = std::unique_ptr<pinger>(new pinger(io_service, result, "192.0.2.1", 20, 0x4301, "payload", net::address_family::ipv4));
    silent->ping();
  } catch (const std::exception &e) {
    GTEST_SKIP() << "cannot ping 192.0.2.1 here (no ICMP socket, or no route): " << e.what();
  }

  // Replies for somebody else. They are never run: their arrival is all that
  // matters, and loopback delivers them before send_to returns.
  boost::asio::io_context other_io;
  result_container other_result;
  std::vector<std::unique_ptr<pinger>> others;
  try {
    for (unsigned short i = 0; i < 2; i++) {
      others.push_back(std::unique_ptr<pinger>(new pinger(other_io, other_result, "127.0.0.1", 1000, static_cast<unsigned short>(0x4310 + i), "payload")));
      others.back()->ping();
    }
  } catch (const std::exception &e) {
    GTEST_SKIP() << "cannot ping 127.0.0.1 here: " << e.what();
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(100));

  // With nothing left to do run_for() returns well inside the limit and the
  // io_context is stopped; a handler that re-queues itself keeps it busy until
  // the limit and leaves it not stopped.
  io_service.run_for(std::chrono::seconds(3));
  EXPECT_TRUE(io_service.stopped()) << "the pinger was still busy after its timeout";
  EXPECT_EQ(1u, result.num_timeouts_);
  EXPECT_EQ(0u, result.num_replies_);
}
