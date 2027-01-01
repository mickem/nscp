// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#ifdef WIN32
#include <objbase.h>
#endif

#include "check_network.hpp"

// ============================================================================
// helper::parse_prd_name tests
// ============================================================================

TEST(NetworkHelper, ParsePrdNameNoSpecialChars) { EXPECT_EQ(network_check::helper::parse_prd_name("Intel Ethernet"), "Intel Ethernet"); }

TEST(NetworkHelper, ParsePrdNameSquareBrackets) { EXPECT_EQ(network_check::helper::parse_prd_name("NIC [1]"), "NIC (1)"); }

TEST(NetworkHelper, ParsePrdNameHash) { EXPECT_EQ(network_check::helper::parse_prd_name("NIC#2"), "NIC_2"); }

TEST(NetworkHelper, ParsePrdNameSlashes) { EXPECT_EQ(network_check::helper::parse_prd_name("a/b\\c"), "a_b_c"); }

TEST(NetworkHelper, ParsePrdNameCombined) { EXPECT_EQ(network_check::helper::parse_prd_name("[eth#0/vlan\\1]"), "(eth_0_vlan_1)"); }

TEST(NetworkHelper, ParsePrdNameEmpty) { EXPECT_EQ(network_check::helper::parse_prd_name(""), ""); }

TEST(NetworkHelper, ParseNifNamePassthrough) {
  // parse_nif_name is identity
  EXPECT_EQ(network_check::helper::parse_nif_name("Ethernet 1"), "Ethernet 1");
}

// ============================================================================
// network_interface struct tests
// ============================================================================

TEST(NetworkInterface, DefaultConstruction) {
  network_check::network_interface n;
  EXPECT_EQ(n.name, "");
  EXPECT_EQ(n.NetConnectionID, "");
  EXPECT_EQ(n.MACAddress, "");
  EXPECT_EQ(n.NetConnectionStatus, "");
  EXPECT_EQ(n.NetEnabled, "");
  EXPECT_EQ(n.Speed, "");
  EXPECT_FALSE(n.has_nif);
  EXPECT_FALSE(n.has_prd);
  EXPECT_EQ(n.BytesReceivedPersec, 0);
  EXPECT_EQ(n.BytesSentPersec, 0);
  EXPECT_EQ(n.BytesTotalPersec, 0);
}

TEST(NetworkInterface, Accessors) {
  network_check::network_interface n;
  n.name = "Intel Ethernet";
  n.NetConnectionID = "Ethernet 1";
  n.MACAddress = "AA:BB:CC:DD:EE:FF";
  n.NetConnectionStatus = "2";
  n.NetEnabled = "true";
  n.Speed = "1000000000";
  n.BytesReceivedPersec = 500;
  n.BytesSentPersec = 300;
  n.BytesTotalPersec = 800;

  EXPECT_EQ(n.get_name(), "Intel Ethernet");
  EXPECT_EQ(n.get_NetConnectionID(), "Ethernet 1");
  EXPECT_EQ(n.get_MACAddress(), "AA:BB:CC:DD:EE:FF");
  EXPECT_EQ(n.get_NetConnectionStatus(), "2");
  EXPECT_EQ(n.get_NetEnabled(), "true");
  EXPECT_EQ(n.get_Speed(), "1000000000");
  EXPECT_EQ(n.getBytesReceivedPersec(), 500);
  EXPECT_EQ(n.getBytesSentPersec(), 300);
  EXPECT_EQ(n.getBytesTotalPersec(), 800);
}

TEST(NetworkInterface, ShowFormat) {
  network_check::network_interface n;
  n.name = "Intel Ethernet";
  n.NetConnectionID = "Ethernet 1";
  EXPECT_EQ(n.show(), "Intel Ethernet (Ethernet 1)");
}

TEST(NetworkInterface, IsCompleteRequiresNifOrPrd) {
  network_check::network_interface n;
  EXPECT_FALSE(n.is_compleate());
  n.has_nif = true;
  EXPECT_TRUE(n.is_compleate());
  n.has_nif = false;
  n.has_prd = true;
  // Team aggregate path: perfraw-only entries must still report as complete.
  EXPECT_TRUE(n.is_compleate());
}

TEST(NetworkInterface, DefaultSourceIsInterface) {
  const network_check::network_interface n;
  EXPECT_EQ(n.get_source(), "interface");
}

TEST(NetworkInterface, SourceAccessor) {
  network_check::network_interface n;
  n.source = "adapter";
  EXPECT_EQ(n.get_source(), "adapter");
}

TEST(NetworkInterface, CopyConstruction) {
  network_check::network_interface n;
  n.name = "eth0";
  n.NetConnectionID = "Ethernet";
  n.MACAddress = "11:22:33:44:55:66";
  n.has_nif = true;
  n.has_prd = true;
  n.BytesReceivedPersec = 1000;
  n.BytesSentPersec = 2000;
  n.BytesTotalPersec = 3000;

  const network_check::network_interface copy(n);
  EXPECT_EQ(copy.name, "eth0");
  EXPECT_EQ(copy.NetConnectionID, "Ethernet");
  EXPECT_EQ(copy.MACAddress, "11:22:33:44:55:66");
  EXPECT_TRUE(copy.has_nif);
  EXPECT_TRUE(copy.has_prd);
  EXPECT_EQ(copy.BytesReceivedPersec, 1000);
  EXPECT_EQ(copy.BytesSentPersec, 2000);
  EXPECT_EQ(copy.BytesTotalPersec, 3000);
}

TEST(NetworkInterface, BuildMetricsWithoutPrd) {
  network_check::network_interface n;
  n.name = "eth0";
  n.NetConnectionID = "Ethernet";
  n.MACAddress = "AA:BB:CC:DD:EE:FF";
  n.NetConnectionStatus = "2";
  n.NetEnabled = "true";
  n.Speed = "1000000000";
  n.has_prd = false;

  PB::Metrics::MetricsBundle section;
  n.build_metrics(&section);

  // Without prd data: 5 string metrics (NetConnectionID, MACAddress, NetConnectionStatus, NetEnabled, Speed)
  EXPECT_EQ(section.value_size(), 5);
}

TEST(NetworkInterface, BuildMetricsWithPrd) {
  network_check::network_interface n;
  n.name = "eth0";
  n.NetConnectionID = "Ethernet";
  n.MACAddress = "AA:BB:CC:DD:EE:FF";
  n.NetConnectionStatus = "2";
  n.NetEnabled = "true";
  n.Speed = "1000000000";
  n.has_prd = true;
  n.BytesReceivedPersec = 100;
  n.BytesSentPersec = 200;
  n.BytesTotalPersec = 300;
  n.PacketsReceivedPersec = 10;
  n.PacketsSentPersec = 20;
  n.PacketsReceivedErrors = 1;
  n.PacketsOutboundErrors = 2;
  n.PacketsReceivedDiscarded = 3;
  n.PacketsOutboundDiscarded = 4;

  PB::Metrics::MetricsBundle section;
  n.build_metrics(&section);

  // With prd data: 5 string metrics + 3 byte metrics + 6 packet/error/discard metrics = 14
  EXPECT_EQ(section.value_size(), 14);
}

TEST(NetworkInterface, PacketErrorDiscardAccessors) {
  network_check::network_interface n;
  n.PacketsReceivedPersec = 11;
  n.PacketsSentPersec = 22;
  n.PacketsReceivedErrors = 3;
  n.PacketsOutboundErrors = 4;
  n.PacketsReceivedDiscarded = 5;
  n.PacketsOutboundDiscarded = 6;
  EXPECT_EQ(n.getPacketsReceivedPersec(), 11);
  EXPECT_EQ(n.getPacketsSentPersec(), 22);
  EXPECT_EQ(n.getPacketsReceivedErrors(), 3);
  EXPECT_EQ(n.getPacketsOutboundErrors(), 4);
  EXPECT_EQ(n.getPacketsReceivedDiscarded(), 5);
  EXPECT_EQ(n.getPacketsOutboundDiscarded(), 6);
}

TEST(NetworkInterface, PacketCountersDefaultZeroAndCopy) {
  network_check::network_interface n;
  EXPECT_EQ(n.getPacketsReceivedPersec(), 0);
  EXPECT_EQ(n.getPacketsOutboundDiscarded(), 0);
  n.PacketsReceivedErrors = 7;
  const network_check::network_interface copy(n);  // exercises defaulted copy ctor
  EXPECT_EQ(copy.getPacketsReceivedErrors(), 7);
}

// ============================================================================
// network_data thread-safety tests (require COM for WMI)
// ============================================================================

class NetworkDataTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    com_initialized_ = SUCCEEDED(hr) || hr == S_FALSE;
    CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL);
  }

  static void TearDownTestSuite() {
    if (com_initialized_) {
      CoUninitialize();
    }
  }

  static bool com_initialized_;
};

bool NetworkDataTest::com_initialized_ = false;

TEST(NetworkData, GetReturnsEmptyBeforeFetch) {
  network_check::network_data data;
  const auto result = data.get();
  EXPECT_TRUE(result.empty());
}

TEST_F(NetworkDataTest, FetchDoesNotThrow) {
  network_check::network_data data;
  EXPECT_NO_THROW(data.fetch());
}

TEST_F(NetworkDataTest, FetchedDataHasNames) {
  network_check::network_data data;
  data.fetch();
  for (const auto &n : data.get()) {
    EXPECT_FALSE(n.name.empty());
  }
}

// total=true: one more record that adds up the interfaces.
TEST(NetworkInterface, ATotalAddsUpInterfaces) {
  network_check::network_interface total = network_check::make_total();
  EXPECT_EQ("total", total.get_name());
  EXPECT_EQ("total", total.get_source());
  EXPECT_EQ(1, total.get_is_total());
  EXPECT_EQ(0, total.getBytesTotalPersec());

  network_check::network_interface nic;
  nic.name = "Ethernet";
  nic.SpeedBps = 1000LL * 1000 * 1000;
  nic.BytesReceivedPersec = 1000;
  nic.BytesSentPersec = 500;
  nic.BytesTotalPersec = 1500;
  nic.PacketsReceivedPersec = 10;
  nic.PacketsSentPersec = 5;
  nic.PacketsReceivedErrors = 2;
  nic.PacketsOutboundErrors = 1;
  nic.PacketsReceivedDiscarded = 4;
  nic.PacketsOutboundDiscarded = 3;
  nic.totals.bytes_received = 6000000000LL;
  nic.totals.bytes_sent = 7;
  nic.totals.packets_received = 8;
  nic.totals.packets_sent = 9;
  nic.totals.errors_received = 10;
  nic.totals.errors_sent = 11;
  nic.totals.discards_received = 12;
  nic.totals.discards_sent = 13;
  EXPECT_EQ(0, nic.get_is_total());

  total.add(network_check::network_interface());  // an interface that carries nothing
  EXPECT_EQ(0, total.getBytesTotalPersec());
  total.add(nic);
  total.add(nic);
  EXPECT_EQ(2000, total.getBytesReceivedPersec());
  EXPECT_EQ(1000, total.getBytesSentPersec());
  EXPECT_EQ(3000, total.getBytesTotalPersec());
  EXPECT_EQ(20, total.getPacketsReceivedPersec());
  EXPECT_EQ(10, total.getPacketsSentPersec());
  EXPECT_EQ(4, total.getPacketsReceivedErrors());
  EXPECT_EQ(2, total.getPacketsOutboundErrors());
  EXPECT_EQ(8, total.getPacketsReceivedDiscarded());
  EXPECT_EQ(6, total.getPacketsOutboundDiscarded());
  EXPECT_EQ(12000000000LL, total.getReceivedTotal());
  EXPECT_EQ(14, total.getSentTotal());
  EXPECT_EQ(16, total.getReceivedPacketsTotal());
  EXPECT_EQ(18, total.getSentPacketsTotal());
  EXPECT_EQ(20, total.getRxErrors());
  EXPECT_EQ(22, total.getTxErrors());
  EXPECT_EQ(24, total.getRxDropped());
  EXPECT_EQ(26, total.getTxDropped());
  // A sum has no link speed: usage reads 0, as for any interface whose speed
  // is unknown.
  EXPECT_EQ(0, total.getSpeedBps());
  EXPECT_EQ(0, total.getUsageTotalPct());
  EXPECT_EQ("total", total.get_name());
}

TEST_F(NetworkDataTest, FetchedInterfacesAreComplete) {
  network_check::network_data data;
  data.fetch();
  for (const auto &n : data.get()) {
    EXPECT_TRUE(n.is_compleate());
  }
}

// --- the network metrics section and its total ------------------------------

namespace {
network_check::network_interface adapter_with(const std::string &name, const std::string &source, bool has_prd, long long received) {
  network_check::network_interface n;
  n.name = name;
  n.source = source;
  n.has_nif = true;
  n.has_prd = has_prd;
  n.BytesReceivedPersec = received;
  n.BytesSentPersec = received / 2;
  n.BytesTotalPersec = received + received / 2;
  n.PacketsReceivedPersec = 1;
  return n;
}

const PB::Metrics::Metric *find_metric(const PB::Metrics::MetricsBundle &section, const std::string &key) {
  for (const PB::Metrics::Metric &m : section.value()) {
    if (m.key() == key) return &m;
  }
  return nullptr;
}
}  // namespace

// Both WMI classes report an adapter; the section publishes it once, and
// prefers the copy that has counters.
TEST(NetworkMetrics, AdaptersAreDeDuplicatedPreferringTheOneWithCounters) {
  const network_check::nics_type data = {adapter_with("Intel", "interface", false, 0), adapter_with("Realtek", "interface", true, 10),
                                         adapter_with("Intel", "adapter", true, 100), adapter_with("Realtek", "adapter", true, 99)};
  const std::vector<const network_check::network_interface *> adapters = network_check::metrics_adapters(data);
  ASSERT_EQ(2u, adapters.size());
  EXPECT_EQ("Intel", adapters[0]->get_name());
  EXPECT_EQ("adapter", adapters[0]->get_source());
  EXPECT_EQ("Realtek", adapters[1]->get_name());
  EXPECT_EQ("interface", adapters[1]->get_source());
}

TEST(NetworkMetrics, TheLoopbackIsRecognisedByName) {
  EXPECT_TRUE(network_check::is_loopback_adapter("Software Loopback Interface 1"));
  EXPECT_TRUE(network_check::is_loopback_adapter("Microsoft KM-TEST Loopback Adapter"));
  EXPECT_FALSE(network_check::is_loopback_adapter("Intel(R) Ethernet Connection I219-LM"));
}

// The total adds up the de-duplicated adapters - an adapter both classes
// report counts once - leaving out the loopback and the adapters with no
// counters.
TEST(NetworkMetrics, TheTotalAddsUpEachAdapterOnceAndSkipsTheLoopback) {
  const network_check::nics_type data = {adapter_with("Intel", "interface", true, 100), adapter_with("Intel", "adapter", true, 100),
                                         adapter_with("Realtek", "interface", true, 10), adapter_with("Software Loopback Interface 1", "interface", true, 5000),
                                         adapter_with("Metadata only", "interface", false, 0)};
  network_check::network_interface total;
  ASSERT_TRUE(network_check::metrics_total(network_check::metrics_adapters(data), total));
  EXPECT_EQ("total", total.get_name());
  EXPECT_EQ(110, total.getBytesReceivedPersec());
  EXPECT_EQ(55, total.getBytesSentPersec());
  EXPECT_EQ(165, total.getBytesTotalPersec());
  EXPECT_EQ(2, total.getPacketsReceivedPersec());

  // Rates only: none of the five strings an adapter carries adds up.
  PB::Metrics::MetricsBundle section;
  total.build_rate_metrics(&section);
  EXPECT_EQ(9, section.value_size());
  const PB::Metrics::Metric *received = find_metric(section, "total.BytesReceivedPersec");
  ASSERT_NE(nullptr, received);
  EXPECT_DOUBLE_EQ(110, received->gauge_value().value());
  ASSERT_EQ(1, received->dims_size());
  EXPECT_EQ("nic", received->dims(0).key());
  EXPECT_EQ("total", received->dims(0).value());
  EXPECT_EQ(nullptr, find_metric(section, "total.MACAddress"));
}

// A row the perf class reported under a name Win32_NetworkAdapter does not
// have - the team aggregate, or a second spelling of an adapter in the list -
// carries bytes the listed adapters already counted.
TEST(NetworkMetrics, TheTotalLeavesOutRowsThePerfClassNamedOnItsOwn) {
  network_check::network_interface perf_only = adapter_with("Intel(R) I350 _2", "adapter", true, 100);
  perf_only.has_nif = false;
  const network_check::nics_type data = {adapter_with("Intel(R) I350 #2", "interface", true, 100), perf_only};
  network_check::network_interface total;
  ASSERT_TRUE(network_check::metrics_total(network_check::metrics_adapters(data), total));
  EXPECT_EQ(100, total.getBytesReceivedPersec());

  const network_check::nics_type nothing_listed = {perf_only};
  EXPECT_FALSE(network_check::metrics_total(network_check::metrics_adapters(nothing_listed), total));
}

// A NIC team: the members are counted, the team's own adapter is not -
// whether the perf class alone reports it or Windows lists it as physical.
TEST(NetworkMetrics, TheTotalCountsATeamsMembersAndNotTheTeam) {
  network_check::network_interface a = adapter_with("Intel(R) I350", "interface", true, 100);
  a.NetConnectionID = "NIC1";
  a.team = "Team0";
  network_check::network_interface b = adapter_with("Intel(R) I350 _2", "interface", true, 40);
  b.NetConnectionID = "NIC2";
  b.team = "Team0";
  network_check::network_interface listed_team = adapter_with("Microsoft Network Adapter Multiplexor Driver", "interface", true, 140);
  listed_team.NetConnectionID = "Team0";
  network_check::network_interface perf_team = adapter_with("Team0", "adapter", true, 140);
  perf_team.has_nif = false;
  const network_check::nics_type data = {a, b, listed_team, perf_team};
  network_check::network_interface total;
  ASSERT_TRUE(network_check::metrics_total(network_check::metrics_adapters(data), total));
  EXPECT_EQ(140, total.getBytesReceivedPersec());
}

TEST(NetworkMetrics, NoTotalOfNothingOrOverAnAdapterNamedTotal) {
  network_check::network_interface total;
  EXPECT_FALSE(network_check::metrics_total({}, total));
  const network_check::nics_type loopback_only = {adapter_with("Software Loopback Interface 1", "interface", true, 5)};
  EXPECT_FALSE(network_check::metrics_total(network_check::metrics_adapters(loopback_only), total));
  const network_check::nics_type named_total = {adapter_with("Intel", "interface", true, 5), adapter_with("total", "interface", true, 5)};
  EXPECT_FALSE(network_check::metrics_total(network_check::metrics_adapters(named_total), total));
}

// Splitting the rates out of build_metrics left an adapter's own metrics
// exactly as they were: five strings, then the nine rates.
TEST(NetworkMetrics, AnAdapterStillPublishesItsStringsThenItsRates) {
  PB::Metrics::MetricsBundle section;
  adapter_with("Intel", "interface", true, 100).build_metrics(&section);
  ASSERT_EQ(14, section.value_size());
  EXPECT_EQ("Intel.Speed", section.value(4).key());
  EXPECT_EQ("Intel.BytesReceivedPersec", section.value(5).key());
  EXPECT_EQ("Intel.PacketsOutboundDiscarded", section.value(13).key());
}

// ============================================================================
// Counters since boot, and the rates taken from them
// ============================================================================

namespace {
network_check::network_counters reading(const long long base) {
  network_check::network_counters c;
  c.bytes_received = base * 100;
  c.bytes_sent = base * 50;
  c.bytes_total = base * 150;
  c.packets_received = base * 10;
  c.packets_sent = base * 5;
  c.errors_received = base * 4;
  c.errors_sent = base * 3;
  c.discards_received = base * 2;
  c.discards_sent = base;
  return c;
}
}  // namespace

// Everything since boot is not one interval's traffic.
TEST(NetworkCounters, TheFirstReadingHasTotalsAndNoRates) {
  network_check::network_interface n;
  n.update_counters(reading(1000), 1);
  EXPECT_EQ(0, n.getBytesReceivedPersec());
  EXPECT_EQ(0, n.getPacketsReceivedDiscarded());
  EXPECT_EQ(100000, n.getReceivedTotal());
  EXPECT_EQ(50000, n.getSentTotal());
  EXPECT_EQ(10000, n.getReceivedPacketsTotal());
  EXPECT_EQ(5000, n.getSentPacketsTotal());
  EXPECT_EQ(4000, n.getRxErrors());
  EXPECT_EQ(3000, n.getTxErrors());
  EXPECT_EQ(2000, n.getRxDropped());
  EXPECT_EQ(1000, n.getTxDropped());
}

TEST(NetworkCounters, RatesAreTheGrowthPerSecond) {
  network_check::network_interface n;
  n.update_counters(reading(1000), 1);
  n.update_counters(reading(1020), 10);
  EXPECT_EQ(200, n.getBytesReceivedPersec());
  EXPECT_EQ(100, n.getBytesSentPersec());
  EXPECT_EQ(300, n.getBytesTotalPersec());
  EXPECT_EQ(20, n.getPacketsReceivedPersec());
  EXPECT_EQ(10, n.getPacketsSentPersec());
  EXPECT_EQ(8, n.getPacketsReceivedErrors());
  EXPECT_EQ(6, n.getPacketsOutboundErrors());
  EXPECT_EQ(4, n.getPacketsReceivedDiscarded());
  EXPECT_EQ(2, n.getPacketsOutboundDiscarded());
  EXPECT_EQ(102000, n.getReceivedTotal());
}

// Samples are some twelve seconds apart, and one error is an error.
TEST(NetworkCounters, ASingleErrorOrDiscardIsNotRoundedAway) {
  network_check::network_interface n;
  network_check::network_counters c = reading(1000);
  n.update_counters(c, 1);
  ++c.packets_received;
  ++c.errors_received;
  ++c.errors_sent;
  ++c.discards_received;
  ++c.discards_sent;
  n.update_counters(c, 12);
  EXPECT_DOUBLE_EQ(0.083, n.getPacketsReceivedPersec());
  EXPECT_EQ(1, n.getPacketsReceivedErrors());
  EXPECT_EQ(1, n.getPacketsOutboundErrors());
  EXPECT_EQ(1, n.getPacketsReceivedDiscarded());
  EXPECT_EQ(1, n.getPacketsOutboundDiscarded());
  n.update_counters(c, 12);
  EXPECT_EQ(0, n.getPacketsReceivedErrors());
}

TEST(NetworkCounters, PacketsHaveDecimalsAndBytesAreRounded) {
  network_check::network_interface n;
  network_check::network_counters c = reading(1000);
  n.update_counters(c, 1);
  c.packets_received += 10;
  c.packets_sent += 5;
  c.bytes_received += 47;
  n.update_counters(c, 12);
  EXPECT_DOUBLE_EQ(0.833, n.getPacketsReceivedPersec());
  EXPECT_DOUBLE_EQ(0.417, n.getPacketsSentPersec());
  EXPECT_EQ(4, n.getBytesReceivedPersec());
}

TEST(NetworkCounters, ATotalIsRoundedOnce) {
  network_check::network_interface n;
  network_check::network_counters c = reading(1000);
  n.update_counters(c, 1);
  c.packets_received += 6;
  c.bytes_received += 6;
  n.update_counters(c, 12);
  EXPECT_DOUBLE_EQ(0.5, n.getPacketsReceivedPersec());
  EXPECT_EQ(1, n.getBytesReceivedPersec());
  network_check::network_interface total = network_check::make_total();
  for (int i = 0; i < 4; ++i) total.add(n);
  EXPECT_DOUBLE_EQ(2, total.getPacketsReceivedPersec());
  EXPECT_EQ(2, total.getBytesReceivedPersec());
}

// One of two 32-bit counters starting over does not show in their sum.
TEST(NetworkCounters, ASumOf32BitCountersStartsOverAsOne) {
  using network_check::add_counters;
  EXPECT_EQ(12, add_counters(5, 7, true));
  const long long before = add_counters(4294967290LL, 500000000LL, true);
  const long long after = add_counters(4, 500000000LL, true);
  EXPECT_EQ(499999994LL, before);
  EXPECT_EQ(10, after - before);
  EXPECT_EQ(4, add_counters(4294967290LL, 10, true));
  EXPECT_EQ(4794967290LL, add_counters(4294967290LL, 500000000LL, false));
}

TEST(NetworkCounters, NoTimeOrACounterThatWentBackwardsIsNoTraffic) {
  network_check::network_interface n;
  n.update_counters(reading(1000), 1);
  n.update_counters(reading(1020), 0);
  EXPECT_EQ(0, n.getBytesReceivedPersec());
  EXPECT_EQ(102000, n.getReceivedTotal());
  n.update_counters(reading(3), 10);
  EXPECT_EQ(0, n.getBytesReceivedPersec());
  EXPECT_EQ(300, n.getReceivedTotal());
}

TEST(NetworkCounters, AnAdapterPublishesThemAsCountersAndATotalDoesNot) {
  network_check::network_interface n = adapter_with("Intel", "interface", true, 100);
  n.update_counters(reading(1000), 1);
  PB::Metrics::MetricsBundle section;
  n.build_metrics(&section);
  ASSERT_EQ(22, section.value_size());
  const PB::Metrics::Metric *sent = find_metric(section, "Intel.sent_bytes");
  ASSERT_NE(nullptr, sent);
  ASSERT_TRUE(sent->has_counter_value());
  EXPECT_DOUBLE_EQ(50000, sent->counter_value().value());
  EXPECT_EQ("bytes", sent->unit());
  const PB::Metrics::Metric *dropped = find_metric(section, "Intel.rx_dropped");
  ASSERT_NE(nullptr, dropped);
  EXPECT_DOUBLE_EQ(2000, dropped->counter_value().value());
  EXPECT_TRUE(dropped->unit().empty());

  network_check::network_interface total = network_check::make_total();
  total.add(n);
  PB::Metrics::MetricsBundle sum;
  total.build_rate_metrics(&sum);
  for (const PB::Metrics::Metric &m : sum.value()) EXPECT_FALSE(m.has_counter_value()) << m.key();
}
