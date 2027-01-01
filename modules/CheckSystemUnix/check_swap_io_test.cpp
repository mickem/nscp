// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_swap_io.h"

#include <gtest/gtest.h>

using swap_io_check::compute_swap_io;
using swap_io_check::count_swaps;
using swap_io_check::parse_vmstat_swap;
using swap_io_check::vmstat_swap;

namespace {
// How many times the last run_swap() read the counters.
int last_reads = 0;

std::string join_lines(const PB::Commands::QueryResponseMessage::Response &r) {
  std::string out;
  for (int i = 0; i < r.lines_size(); ++i) {
    if (!out.empty()) out += "\n";
    out += r.lines(i).message();
  }
  return out;
}

PB::Common::ResultCode run_swap(const vmstat_swap &prev, const vmstat_swap &cur, const std::vector<std::string> &args,
                                PB::Commands::QueryResponseMessage::Response &response) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_swap_io");
  for (const std::string &a : args) request.add_arguments(a);
  // The first read answers `prev`, the next one `cur`; the wait takes 2 s.
  int reads = 0;
  swap_io_check::swap_source source;
  source.read = [&](swap_io_check::swap_sample &out, std::string &error) {
    out.counters = reads++ == 0 ? prev : cur;
    out.page_size = 4096;
    if (!out.counters.valid) error = "Failed to read the counters";
    return out.counters.valid;
  };
  source.swap_count = []() { return 1; };
  source.wait = []() { return 2.0; };
  swap_io_check::check_swap_io_from(request, &response, source);
  last_reads = reads;
  return response.result();
}

std::string perf_text(const PB::Commands::QueryResponseMessage::Response &r) {
  std::string out;
  for (int i = 0; i < r.lines_size(); ++i) {
    for (const auto &p : r.lines(i).perf()) out += p.alias() + "=" + std::to_string(static_cast<long long>(p.float_value().value())) + ";";
  }
  return out;
}
}  // namespace

TEST(CheckSwapIo, ParsesVmstat) {
  const vmstat_swap s = parse_vmstat_swap("nr_free_pages 100\npswpin 500\npgfault 9\npswpout 1500\n");
  ASSERT_TRUE(s.valid);
  EXPECT_EQ(s.pswpin, 500u);
  EXPECT_EQ(s.pswpout, 1500u);
}

TEST(CheckSwapIo, MissingCounterIsInvalid) {
  EXPECT_FALSE(parse_vmstat_swap("pswpin 5\n").valid);
}

TEST(CheckSwapIo, CountsSwapDevices) {
  EXPECT_EQ(count_swaps("Filename\tType\tSize\tUsed\tPriority\n/dev/sda2 partition 1000 0 -2\n"), 1);
  EXPECT_EQ(count_swaps("Filename\tType\tSize\tUsed\tPriority\n/dev/sda2 partition 1000 0 -2\n/swapfile file 2000 0 -3\n"), 2);
  EXPECT_EQ(count_swaps("Filename\tType\tSize\tUsed\tPriority\n"), 0);
}

TEST(CheckSwapIo, ComputesRates) {
  vmstat_swap a;
  a.pswpin = 1000;
  a.pswpout = 2000;
  a.valid = true;
  vmstat_swap b;
  b.pswpin = 1200;   // +200 over 2s -> 100 pages/s
  b.pswpout = 2020;  // +20 over 2s -> 10 pages/s
  b.valid = true;

  const auto o = compute_swap_io(a, b, 2.0, 1, 4096);
  EXPECT_DOUBLE_EQ(o.swap_in, 100.0);
  EXPECT_DOUBLE_EQ(o.swap_out, 10.0);
  EXPECT_EQ(o.swap_in_bytes, 100 * 4096);
  EXPECT_EQ(o.swap_out_bytes, 10 * 4096);
  EXPECT_EQ(o.swap_count, 1);
}

TEST(CheckSwapIo, CounterResetIsZero) {
  vmstat_swap a;
  a.pswpin = 5000;
  a.valid = true;
  vmstat_swap b;  // reset
  b.valid = true;
  const auto o = compute_swap_io(a, b, 1.0, 0, 4096);
  EXPECT_DOUBLE_EQ(o.swap_in, 0.0);
}

TEST(CheckSwapIo, NoDefaultThresholdIsOk) {
  vmstat_swap a;
  a.valid = true;
  vmstat_swap b;
  b.pswpin = 1000000;  // heavy paging, but no default threshold
  b.valid = true;
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_swap(a, b, {}, response), PB::Common::ResultCode::OK) << join_lines(response);
}

TEST(CheckSwapIo, UserThresholdTrips) {
  vmstat_swap a;
  a.valid = true;
  vmstat_swap b;
  b.pswpin = 2000;  // +2000 over 2s -> 1000 pages/s
  b.valid = true;
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_swap(a, b, {"critical=swap_in > 500"}, response), PB::Common::ResultCode::CRITICAL) << join_lines(response);
}

TEST(CheckSwapIo, TotalsAreBytesSinceBoot) {
  vmstat_swap a;
  a.pswpin = 1000;
  a.pswpout = 3000000000ull;  // past 32 bits, in pages already
  a.valid = true;
  vmstat_swap b = a;
  b.pswpin = 1200;
  const auto o = compute_swap_io(a, b, 2.0, 1, 4096);
  EXPECT_EQ(o.swap_in_total_bytes, 1200LL * 4096);
  EXPECT_EQ(o.swap_out_total_bytes, 3000000000LL * 4096);
}

TEST(CheckSwapIo, TheDefaultOutputShowsTheRates) {
  vmstat_swap a;
  a.valid = true;
  vmstat_swap b;
  b.pswpin = 200;
  b.valid = true;
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_swap(a, b, {}, response), PB::Common::ResultCode::OK);
  EXPECT_EQ(last_reads, 2);
  EXPECT_EQ(join_lines(response), "OK: 1 swap device(s) in 100 pages/s, out 0 pages/s");
  EXPECT_EQ(perf_text(response), "io_swap_in=100;io_swap_in_bytes=409600;io_swap_out=0;io_swap_out_bytes=0;");
}

// rates=false reads the counters once and does not wait, so nothing is known
// per second.
TEST(CheckSwapIo, WithoutRatesOnlyTheTotalsAreReported) {
  vmstat_swap a;
  a.pswpin = 100;
  a.pswpout = 5;
  a.valid = true;
  const vmstat_swap never;
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_swap(a, never, {"rates=false"}, response), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_EQ(last_reads, 1);
  EXPECT_EQ(join_lines(response), "OK: 1 swap device(s) in 409600 bytes, out 20480 bytes since boot");
  EXPECT_EQ(perf_text(response), "io_swap_in_total_bytes=409600;io_swap_out_total_bytes=20480;");

  PB::Commands::QueryResponseMessage::Response asked;
  EXPECT_EQ(run_swap(a, never, {"rates=false", "critical=swap_in >= 0 or swap_out_bytes >= 0", "detail-syntax=${swap_in}/${swap_out_bytes}"}, asked),
            PB::Common::ResultCode::OK)
      << join_lines(asked);
  EXPECT_EQ(join_lines(asked), "OK: unknown/unknown");

  PB::Commands::QueryResponseMessage::Response judged;
  EXPECT_EQ(run_swap(a, never, {"rates=false", "critical=swap_in_total_bytes > 400000"}, judged), PB::Common::ResultCode::CRITICAL) << join_lines(judged);
}

TEST(CheckSwapIo, UnreadableCountersAreUnknown) {
  const vmstat_swap none;
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_swap(none, none, {}, response), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(join_lines(response), "Failed to read the counters");
}
