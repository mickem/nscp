// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include "collector_source.h"
#include "realtime_thread.hpp"

namespace {

collector_source::cpu_times make_times(const std::string &name, unsigned long long user, unsigned long long system, unsigned long long idle) {
  collector_source::cpu_times t;
  t.name = name;
  t.user = user;
  t.system = system;
  t.idle = idle;
  return t;
}

}  // namespace

TEST(collector_calc, core_index_reads_the_number_not_the_position) {
  EXPECT_EQ(collector_source::core_index("cpu"), -1);
  EXPECT_EQ(collector_source::core_index("cpu0"), 0);
  EXPECT_EQ(collector_source::core_index("cpu10"), 10);
  EXPECT_EQ(collector_source::core_index("cpux"), -2);
  EXPECT_EQ(collector_source::core_index("intr"), -2);
}

TEST(collector_calc, cores_past_ten_keep_their_own_numbers) {
  // std::map orders cpu10 and cpu11 before cpu2; each core must still be
  // reported under its own number.
  std::map<std::string, collector_source::cpu_times> before, after;
  before["cpu"] = make_times("cpu", 0, 0, 0);
  after["cpu"] = make_times("cpu", 120, 0, 1080);
  for (int i = 0; i < 12; ++i) {
    const std::string name = "cpu" + std::to_string(i);
    before[name] = make_times(name, 0, 0, 0);
    // Core i is busy i*5 percent of the interval.
    after[name] = make_times(name, static_cast<unsigned long long>(i) * 5, 0, 100 - static_cast<unsigned long long>(i) * 5);
  }
  const cpu_load load = collector_calc::calculate_cpu_load(before, after);
  ASSERT_EQ(load.cores, 12);
  for (int i = 0; i < 12; ++i) {
    EXPECT_EQ(load.core[i].core, i);
    EXPECT_DOUBLE_EQ(load.core[i].user, i * 5.0) << "core " << i;
  }
  EXPECT_DOUBLE_EQ(load.total.user, 10.0);
  EXPECT_DOUBLE_EQ(load.total.idle, 90.0);
}

TEST(collector_calc, rows_without_iowait_or_steal_still_add_up) {
  // The Darwin reader fills user, nice, system and idle only.
  std::map<std::string, collector_source::cpu_times> before, after;
  before["cpu"] = make_times("cpu", 100, 100, 800);
  after["cpu"] = make_times("cpu", 150, 125, 925);
  const cpu_load load = collector_calc::calculate_cpu_load(before, after);
  EXPECT_DOUBLE_EQ(load.total.user, 25.0);
  EXPECT_DOUBLE_EQ(load.total.kernel, 12.5);
  EXPECT_DOUBLE_EQ(load.total.idle, 62.5);
}

TEST(collector_calc, memory_views) {
  collector_source::memory_sample s;
  s.physical_total = 1000;
  s.physical_free = 100;
  s.cached_free = 400;
  s.available_free = 300;
  s.swap_total = 50;
  s.swap_free = 20;
  const memory_info m = collector_calc::to_memory_info(s);
  EXPECT_EQ(m.physical.total, 1000u);
  EXPECT_EQ(m.physical.get_used(), 900u);
  EXPECT_EQ(m.cached.total, 1000u);
  EXPECT_EQ(m.cached.get_used(), 600u);
  EXPECT_EQ(m.available.total, 1000u);
  EXPECT_EQ(m.available.get_used(), 700u);
  EXPECT_EQ(m.swap.get_used(), 30u);
}

TEST(collector_calc, cached_free_never_exceeds_the_total) {
  collector_source::memory_sample s;
  s.physical_total = 1000;
  s.cached_free = 1200;
  EXPECT_EQ(collector_calc::to_memory_info(s).cached.get_used(), 0u);
}

TEST(collector_calc, available_free_never_exceeds_the_total) {
  collector_source::memory_sample s;
  s.physical_total = 1000;
  s.available_free = 1200;
  EXPECT_EQ(collector_calc::to_memory_info(s).available.get_used(), 0u);
}

TEST(collector_calc, network_rates_and_metadata) {
  std::map<std::string, collector_source::net_sample> before, after;
  collector_source::net_sample a;
  a.rx_bytes = 1000;
  a.tx_bytes = 500;
  a.rx_packets = 10;
  collector_source::net_sample b = a;
  b.rx_bytes = 3000;
  b.tx_bytes = 1500;
  b.rx_packets = 30;
  b.rx_errors = 4;
  b.tx_errors = 2;
  b.rx_dropped = 20;
  b.tx_dropped = 6;
  b.tx_packets = 7;
  b.status = "up";
  b.mac = "aa:bb:cc:dd:ee:ff";
  b.speed_bps = 1000000000LL;
  before["en0"] = a;
  after["en0"] = b;
  collector_source::net_sample fresh;
  after["utun0"] = fresh;

  const network_check::nics_type nics = collector_calc::calculate_network(before, after, 2.0);
  ASSERT_EQ(nics.size(), 2u);
  const network_check::network_interface &en0 = nics.front();
  EXPECT_EQ(en0.name, "en0");
  EXPECT_EQ(en0.rx_bytes_per_sec, 1000);
  EXPECT_EQ(en0.tx_bytes_per_sec, 500);
  EXPECT_EQ(en0.rx_packets_per_sec, 10);
  EXPECT_EQ(en0.rx_errors, 4);
  // The counters as they stand, and what the errors and drops grew by.
  EXPECT_EQ(en0.rx_dropped, 20);
  EXPECT_EQ(en0.tx_dropped, 6);
  EXPECT_EQ(en0.rx_bytes_total, 3000);
  EXPECT_EQ(en0.tx_bytes_total, 1500);
  EXPECT_EQ(en0.rx_packets_total, 30);
  EXPECT_EQ(en0.tx_packets_total, 7);
  EXPECT_EQ(en0.rx_errors_per_sec, 2);
  EXPECT_EQ(en0.tx_errors_per_sec, 1);
  EXPECT_EQ(en0.rx_dropped_per_sec, 10);
  EXPECT_EQ(en0.tx_dropped_per_sec, 3);
  EXPECT_EQ(en0.status, "up");
  EXPECT_EQ(en0.mac, "aa:bb:cc:dd:ee:ff");
  EXPECT_EQ(en0.speed_bps, 1000000000LL);
  // An interface with no previous sample has no rate yet, and no status is
  // "unknown" rather than an empty string.
  EXPECT_EQ(nics.back().rx_bytes_per_sec, 0);
  EXPECT_EQ(nics.back().status, "unknown");
}

TEST(collector_calc, a_counter_that_went_backwards_reads_as_no_traffic) {
  std::map<std::string, collector_source::net_sample> before, after;
  before["en0"].rx_bytes = 5000;
  after["en0"].rx_bytes = 100;
  const network_check::nics_type nics = collector_calc::calculate_network(before, after, 1.0);
  EXPECT_EQ(nics.front().rx_bytes_per_sec, 0);
  EXPECT_EQ(nics.front().rx_bytes_total, 100);
}

// The sample interval is a little over a second, and one error is an error.
TEST(collector_calc, a_single_error_or_drop_is_not_rounded_away) {
  std::map<std::string, collector_source::net_sample> before, after;
  after["en0"].rx_errors = after["en0"].tx_errors = after["en0"].rx_dropped = after["en0"].tx_dropped = 1;
  before["en0"];
  const network_check::nics_type nics = collector_calc::calculate_network(before, after, 1.0002);
  EXPECT_EQ(nics.front().rx_errors_per_sec, 1);
  EXPECT_EQ(nics.front().tx_errors_per_sec, 1);
  EXPECT_EQ(nics.front().rx_dropped_per_sec, 1);
  EXPECT_EQ(nics.front().tx_dropped_per_sec, 1);
  const network_check::nics_type quiet = collector_calc::calculate_network(after, after, 1.0002);
  EXPECT_EQ(quiet.front().rx_errors_per_sec, 0);
}

// 4 packets in a little over a second are not 3 a second.
TEST(collector_calc, packets_have_decimals_and_bytes_are_rounded) {
  std::map<std::string, collector_source::net_sample> before, after;
  before["en0"];
  after["en0"].rx_packets = 4;
  after["en0"].tx_bytes = 1000;
  const network_check::nics_type nics = collector_calc::calculate_network(before, after, 1.0002);
  EXPECT_DOUBLE_EQ(nics.front().get_received_packets(), 3.999);
  EXPECT_EQ(nics.front().get_sent(), 1000);
}

TEST(collector_calc, a_total_is_rounded_once) {
  std::map<std::string, collector_source::net_sample> before, after;
  before["en0"];
  after["en0"].rx_packets = after["en0"].rx_bytes = 1;
  const network_check::network_interface nic = collector_calc::calculate_network(before, after, 2.0).front();
  EXPECT_DOUBLE_EQ(nic.get_received_packets(), 0.5);
  network_check::network_interface total = network_check::make_total();
  for (int i = 0; i < 4; ++i) total.add(nic);
  EXPECT_EQ(nic.get_received(), 1);
  EXPECT_EQ(total.get_received(), 2);
  EXPECT_DOUBLE_EQ(total.get_received_packets(), 2);
}

TEST(collector_calc, the_first_sample_has_totals_and_no_rates) {
  std::map<std::string, collector_source::net_sample> after;
  after["en0"].tx_bytes = 700;
  after["en0"].rx_dropped = 3;
  const network_check::nics_type nics = collector_calc::calculate_network({}, after, 1.0);
  EXPECT_EQ(nics.front().tx_bytes_total, 700);
  EXPECT_EQ(nics.front().rx_dropped, 3);
  EXPECT_EQ(nics.front().rx_dropped_per_sec, 0);
}

TEST(collector_calc, cpu_seconds_since_boot) {
  std::map<std::string, collector_source::cpu_times> times;
  const auto row = [&times](const std::string &name, const unsigned long long user) {
    collector_source::cpu_times t;
    t.name = name;
    t.user = user;
    t.nice = 100;
    t.system = 200;
    t.irq = 10;
    t.softirq = 20;
    t.steal = 20;
    t.idle = 5000;
    t.iowait = 900;
    times[name] = t;
  };
  row("cpu", 400);
  row("cpu10", 300);
  row("cpu2", 200);
  row("cpufoo", 1);
  const std::vector<collector_calc::cpu_seconds> s = collector_calc::to_cpu_seconds(times, 100);
  ASSERT_EQ(s.size(), 3u);
  EXPECT_EQ(s[0].core, -1);
  EXPECT_EQ(s[1].core, 2);
  EXPECT_EQ(s[2].core, 10);
  EXPECT_DOUBLE_EQ(s[0].user, 5);
  EXPECT_DOUBLE_EQ(s[0].kernel, 2.5);
  // Without the time spent waiting for I/O, which may go down.
  EXPECT_DOUBLE_EQ(s[0].idle, 50);
  EXPECT_TRUE(collector_calc::to_cpu_seconds(times, 0).empty());
}

TEST(collector_calc, a_32_bit_tick_counter_that_wrapped_is_measured_across_the_wrap) {
  std::map<std::string, collector_source::cpu_times> before, after;
  before["cpu0"] = make_times("cpu0", 1000, 1000, 0xFFFFFFF0ull);
  // idle wrapped: 0x10 ticks before the wrap and 0x40 after it.
  after["cpu0"] = make_times("cpu0", 1010, 1010, 0x40ull);
  before["cpu0"].counters_32bit = after["cpu0"].counters_32bit = true;
  const cpu_load load = collector_calc::calculate_cpu_load(before, after);
  const double total = 10 + 10 + 0x50;
  ASSERT_EQ(load.core.size(), 1u);
  EXPECT_DOUBLE_EQ(load.core[0].idle, 100.0 * 0x50 / total);
  EXPECT_DOUBLE_EQ(load.core[0].user, 100.0 * 10 / total);
  // No aggregate row (Darwin): the machine is the sum of the corrected cores.
  EXPECT_DOUBLE_EQ(load.total.idle, 100.0 * 0x50 / total);
  EXPECT_DOUBLE_EQ(load.total.user, 100.0 * 10 / total);
}

TEST(collector_calc, one_core_wrapping_on_a_machine_past_2_32_total_ticks_is_not_a_busy_second) {
  // Eight busy-ish cores whose idle counters sum well past 2^32. A summed
  // aggregate row would have dropped by almost 2^32 when core 0 wrapped, and
  // the old heuristic (prev > 2^32, so not a wrap) read that as zero idle.
  std::map<std::string, collector_source::cpu_times> before, after;
  for (int i = 0; i < 8; ++i) {
    const std::string name = "cpu" + std::to_string(i);
    before[name] = make_times(name, 5000, 5000, i == 0 ? 0xFFFFFFF0ull : 0xF0000000ull);
    after[name] = make_times(name, 5010, 5010, i == 0 ? 0x50ull : 0xF0000060ull);
    before[name].counters_32bit = after[name].counters_32bit = true;
  }
  const cpu_load load = collector_calc::calculate_cpu_load(before, after);
  ASSERT_EQ(load.core.size(), 8u);
  const double per_core = 10 + 10 + 0x60;
  EXPECT_DOUBLE_EQ(load.core[0].idle, 100.0 * 0x60 / per_core);
  EXPECT_DOUBLE_EQ(load.total.idle, 100.0 * 0x60 / per_core);
  EXPECT_DOUBLE_EQ(load.total.user, 100.0 * 10 / per_core);
}

TEST(collector_calc, a_64_bit_counter_that_went_down_is_no_time_not_a_wrap) {
  // proc(5): iowait can decrease. A one-tick drop on a counter still under
  // 2^32 used to be "corrected" into a ~4.29e9-tick delta and a 100% idle
  // sample.
  std::map<std::string, collector_source::cpu_times> before, after;
  before["cpu"] = make_times("cpu", 1000, 1000, 5000);
  after["cpu"] = make_times("cpu", 1060, 1020, 5020);
  before["cpu"].iowait = 700;
  after["cpu"].iowait = 699;
  const cpu_load load = collector_calc::calculate_cpu_load(before, after);
  const double total = 60 + 20 + 20;
  EXPECT_DOUBLE_EQ(load.total.idle, 100.0 * 20 / total);
  EXPECT_DOUBLE_EQ(load.total.user, 100.0 * 60 / total);
  EXPECT_DOUBLE_EQ(load.total.kernel, 100.0 * 20 / total);
}

TEST(collector_calc, counter_delta_only_wraps_a_32_bit_counter) {
  EXPECT_EQ(collector_source::counter_delta(5, 3, false), 2ull);
  EXPECT_EQ(collector_source::counter_delta(3, 5, false), 0ull);
  EXPECT_EQ(collector_source::counter_delta(0x10, 0xFFFFFFF0ull, true), 0x20ull);
  // Above 2^32 a 32-bit counter cannot have been: a reset, not a wrap.
  EXPECT_EQ(collector_source::counter_delta(0x10, 0x1FFFFFFF0ull, true), 0ull);
}

TEST(collector_calc, aggregate_delta_prefers_the_aggregate_row_and_otherwise_sums_the_cores) {
  std::map<std::string, collector_source::cpu_times> before, after;
  before["cpu0"] = make_times("cpu0", 10, 10, 10);
  after["cpu0"] = make_times("cpu0", 15, 12, 20);
  before["cpu1"] = make_times("cpu1", 10, 10, 10);
  after["cpu1"] = make_times("cpu1", 11, 14, 30);
  collector_source::cpu_times d;
  ASSERT_TRUE(collector_source::aggregate_delta(before, after, d));
  EXPECT_EQ(d.user, 6ull);
  EXPECT_EQ(d.system, 6ull);
  EXPECT_EQ(d.idle, 30ull);

  before["cpu"] = make_times("cpu", 100, 100, 100);
  after["cpu"] = make_times("cpu", 101, 101, 101);
  ASSERT_TRUE(collector_source::aggregate_delta(before, after, d));
  EXPECT_EQ(d.user, 1ull);

  EXPECT_FALSE(collector_source::aggregate_delta({}, after, d));
}
