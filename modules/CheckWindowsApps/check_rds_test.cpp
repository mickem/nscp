// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <nscapi/nscapi_helper_singleton.hpp>

#include "check_rds_internal.hpp"

nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

using namespace check_rds::check_rds_internal;

TEST(CheckRdsLicenses, KeyPackTypeNamesMatchTheDocumentedValues) {
  EXPECT_EQ(keypack_type_name(0), "unknown");
  EXPECT_EQ(keypack_type_name(1), "retail");
  EXPECT_EQ(keypack_type_name(2), "volume");
  EXPECT_EQ(keypack_type_name(3), "concurrent");
  EXPECT_EQ(keypack_type_name(4), "temporary");
  EXPECT_EQ(keypack_type_name(5), "open");
  EXPECT_EQ(keypack_type_name(6), "built-in");
}

TEST(CheckRdsLicenses, UnknownKeyPackTypesRenderTheRawValue) { EXPECT_EQ(keypack_type_name(42), "type_42"); }

TEST(CheckRdsSessionLoad, ServicesIsNotAUserSession) {
  EXPECT_FALSE(is_session_instance("Services"));
  EXPECT_TRUE(is_session_instance("Console"));
  EXPECT_TRUE(is_session_instance("RDP-Tcp 55"));
}

TEST(CheckRdsLicenses, KeyPackDefaultsAreEmpty) {
  const license_key_pack pack;
  EXPECT_EQ(pack.id, 0);
  EXPECT_EQ(pack.total, 0);
  EXPECT_EQ(pack.issued, 0);
  EXPECT_EQ(pack.available, 0);
  EXPECT_TRUE(pack.description.empty());
}

namespace {
instance_values network_sample() {
  instance_values v;
  v["RDP-Tcp 3"]["Current UDP RTT"] = 42;
  v["RDP-Tcp 3"]["Base UDP RTT"] = 30;
  v["RDP-Tcp 3"]["Current UDP Bandwidth"] = 18000;
  v["RDP-Tcp 3"]["Total Sent Bytes"] = 123456;
  v["RDP-Tcp 7"]["Current TCP RTT"] = 180;
  v["RDP-Tcp 7"]["Current TCP Bandwidth"] = 900;
  return v;
}
}  // namespace

TEST(CheckRdsExperience, JoinsTheTwoCounterSetsBySession) {
  instance_values graphics;
  graphics["RDP-Tcp 3"]["Frame Quality"] = 85;
  graphics["RDP-Tcp 3"]["Average Encoding Time"] = 12;
  graphics["RDP-Tcp 3"]["Frames Skipped/Second - Insufficient Network Resources"] = 2;
  graphics["RDP-Tcp 3"]["Frames Skipped/Second - Insufficient Server Resources"] = 1;

  const std::vector<experience_record> records = merge_experience(network_sample(), graphics);
  ASSERT_EQ(records.size(), 2u);
  const experience_record &udp = records[0];
  EXPECT_EQ(udp.session, "RDP-Tcp 3");
  EXPECT_TRUE(udp.has_network);
  EXPECT_TRUE(udp.has_graphics);
  EXPECT_EQ(udp.transport(), "udp");
  EXPECT_DOUBLE_EQ(udp.rtt(), 42);
  EXPECT_DOUBLE_EQ(udp.base_rtt(), 30);
  EXPECT_DOUBLE_EQ(udp.bandwidth(), 18000);
  EXPECT_EQ(udp.sent_bytes, 123456);
  EXPECT_DOUBLE_EQ(udp.frame_quality, 85);
  EXPECT_DOUBLE_EQ(udp.encoding_time, 12);
  EXPECT_DOUBLE_EQ(udp.frames_skipped(), 3);

  // No graphics instance: flagged rather than read as "quality 0".
  const experience_record &tcp = records[1];
  EXPECT_EQ(tcp.session, "RDP-Tcp 7");
  EXPECT_FALSE(tcp.has_graphics);
  EXPECT_EQ(tcp.transport(), "tcp");
  EXPECT_DOUBLE_EQ(tcp.rtt(), 180);
  EXPECT_DOUBLE_EQ(tcp.bandwidth(), 900);
  EXPECT_DOUBLE_EQ(tcp.frame_quality, 0);
}

// Windows Server 2025 spells one session "RDP-tcp 0" in the network set and
// "RDP-Tcp 0" in the graphics set. Joined on the exact name that was two
// records, each with half the keywords reading 0.
TEST(CheckRdsExperience, ASessionTheTwoSetsSpellDifferentlyIsOneRecord) {
  instance_values network;
  network["RDP-tcp 0"]["Current TCP RTT"] = 82;
  network["RDP-tcp 0"]["Current TCP Bandwidth"] = 179459;
  instance_values graphics;
  graphics["RDP-Tcp 0"]["Frame Quality"] = 100;

  const std::vector<experience_record> records = merge_experience(network, graphics);
  ASSERT_EQ(records.size(), 1u);
  // Named as the network set spells it, with or without a graphics instance.
  EXPECT_EQ(records[0].session, "RDP-tcp 0");
  EXPECT_EQ(merge_experience(network, instance_values())[0].session, "RDP-tcp 0");
  EXPECT_TRUE(records[0].has_network);
  EXPECT_TRUE(records[0].has_graphics);
  EXPECT_DOUBLE_EQ(records[0].rtt(), 82);
  EXPECT_DOUBLE_EQ(records[0].bandwidth(), 179459);
  EXPECT_DOUBLE_EQ(records[0].frame_quality, 100);
}

// Sessions are still told apart by their number.
TEST(CheckRdsExperience, SessionsThatDifferInMoreThanCaseStayApart) {
  instance_values network;
  network["RDP-tcp 1"]["Current TCP RTT"] = 10;
  instance_values graphics;
  graphics["RDP-Tcp 10"]["Frame Quality"] = 90;
  EXPECT_EQ(merge_experience(network, graphics).size(), 2u);
}

TEST(CheckRdsExperience, ASessionOnlyTheGraphicsSetKnowsStillGetsARecord) {
  instance_values graphics;
  graphics["RDP-Tcp 9"]["Frame Quality"] = 60;
  const std::vector<experience_record> records = merge_experience(instance_values(), graphics);
  ASSERT_EQ(records.size(), 1u);
  EXPECT_EQ(records[0].session, "RDP-Tcp 9");
  EXPECT_FALSE(records[0].has_network);
  EXPECT_TRUE(records[0].has_graphics);
  EXPECT_EQ(records[0].transport(), "");
  EXPECT_DOUBLE_EQ(records[0].rtt(), 0);
}

// The TCP connection stays open under a UDP session: when both transports
// publish figures the combined keywords follow UDP for all three values,
// even where the idle TCP side reads higher (rtt) or lower (bandwidth).
TEST(CheckRdsExperience, ASessionWithBothTransportsReportsTheUdpOne) {
  instance_values network;
  network["RDP-Tcp 4"]["Current TCP RTT"] = 250;
  network["RDP-Tcp 4"]["Base TCP RTT"] = 200;
  network["RDP-Tcp 4"]["Current TCP Bandwidth"] = 90000;
  network["RDP-Tcp 4"]["Current UDP RTT"] = 35;
  network["RDP-Tcp 4"]["Base UDP RTT"] = 20;
  network["RDP-Tcp 4"]["Current UDP Bandwidth"] = 1200;
  const std::vector<experience_record> records = merge_experience(network, instance_values());
  ASSERT_EQ(records.size(), 1u);
  EXPECT_EQ(records[0].transport(), "udp");
  EXPECT_DOUBLE_EQ(records[0].rtt(), 35);
  EXPECT_DOUBLE_EQ(records[0].base_rtt(), 20);
  EXPECT_DOUBLE_EQ(records[0].bandwidth(), 1200);
  EXPECT_DOUBLE_EQ(records[0].tcp_rtt, 250);
}

TEST(CheckRdsExperience, NoSessionsIsAnEmptyResult) { EXPECT_TRUE(merge_experience(instance_values(), instance_values()).empty()); }

// A session that started on UDP and fell back keeps a base UDP RTT; that
// leftover must not pin the combined keywords to the dead transport.
TEST(CheckRdsExperience, ALeftoverBaseUdpRttDoesNotMeanTheSessionIsOnUdp) {
  instance_values network;
  network["RDP-Tcp 5"]["Base UDP RTT"] = 20;
  network["RDP-Tcp 5"]["Current TCP RTT"] = 320;
  network["RDP-Tcp 5"]["Base TCP RTT"] = 280;
  network["RDP-Tcp 5"]["Current TCP Bandwidth"] = 700;
  const std::vector<experience_record> records = merge_experience(network, instance_values());
  ASSERT_EQ(records.size(), 1u);
  EXPECT_EQ(records[0].transport(), "tcp");
  EXPECT_DOUBLE_EQ(records[0].rtt(), 320);
  EXPECT_DOUBLE_EQ(records[0].base_rtt(), 280);
  EXPECT_DOUBLE_EQ(records[0].bandwidth(), 700);
}
