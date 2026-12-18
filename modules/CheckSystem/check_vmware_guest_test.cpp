// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_vmware_guest.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using vmware_guest_check::build_guests;
using vmware_guest_check::guest_sample;
using vmware_guest_check::limit_value;
using vmware_guest_check::stolen_percent;
using vmware_guest_check::stolen_rate;
using vmware_guest_check::vmware_guest;
namespace names = vmware_guest_check::names;

namespace {

const long long kMiB = 1024ll * 1024ll;

std::string join_lines(const PB::Commands::QueryResponseMessage::Response &r) {
  std::string out;
  for (int i = 0; i < r.lines_size(); ++i) {
    if (!out.empty()) out += "\n";
    out += r.lines(i).message();
  }
  return out;
}

PB::Common::ResultCode run_check(const guest_sample &sample, const std::vector<std::string> &args, PB::Commands::QueryResponseMessage::Response &response) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_vmware_guest");
  for (const std::string &a : args) request.add_arguments(a);
  vmware_guest_check::check_vmware_guest_from(request, &response, sample);
  return response.result();
}

// A healthy 4 vCPU guest on a 2.6 GHz host: no limit, no ballooning, no
// swapping, and `stolen_ms` of stolen time over one second.
guest_sample healthy(const double stolen_ms = 0, const double ballooned_mb = 0, const double swapped_mb = 0) {
  guest_sample s;
  s.cpu_present = true;
  s.memory_present = true;
  s.vcpus = 4;
  s.cpu[names::cpu_load] = 12.34;
  s.cpu[names::cpu_effective_mhz] = 1250;
  s.cpu[names::cpu_host_mhz] = 2600;
  s.cpu[names::cpu_limit] = 4294967295.0;
  s.cpu[names::cpu_reservation] = 0;
  s.cpu[names::cpu_shares] = 4000;
  s.stolen_sampled = true;
  s.stolen_first_ms = 100000;
  s.stolen_second_ms = 100000 + stolen_ms;
  s.elapsed_ms = 1000;
  s.memory[names::memory_active] = 1024;
  s.memory[names::memory_ballooned] = ballooned_mb;
  s.memory[names::memory_limit] = 4294967295.0;
  s.memory[names::memory_mapped] = 8192;
  s.memory[names::memory_overhead] = 60;
  s.memory[names::memory_reservation] = 0;
  s.memory[names::memory_shared] = 10;
  s.memory[names::memory_shared_saved] = 5;
  s.memory[names::memory_shares] = 81920;
  s.memory[names::memory_swapped] = swapped_mb;
  s.memory[names::memory_target] = 8192;
  s.memory[names::memory_used] = 7000;
  return s;
}

vmware_guest only(const guest_sample &s) {
  const std::vector<vmware_guest> guests = build_guests(s);
  EXPECT_EQ(guests.size(), 1u);
  return guests.empty() ? vmware_guest() : guests[0];
}

}  // namespace

// --- arithmetic --------------------------------------------------------------

TEST(CheckVmwareGuest, StolenPercentIsNormalisedPerVcpu) {
  // 200 ms stolen over one second on 4 vCPUs: 5% of the vCPU time.
  EXPECT_DOUBLE_EQ(stolen_percent(1000, 1200, 1000, 4), 5.0);
  // One vCPU: the same delta is 20%.
  EXPECT_DOUBLE_EQ(stolen_percent(1000, 1200, 1000, 1), 20.0);
  // Unknown vCPU count: not normalised.
  EXPECT_DOUBLE_EQ(stolen_percent(1000, 1200, 1000, 0), 20.0);
  // The interval is honoured: 200 ms over 2 s on one vCPU.
  EXPECT_DOUBLE_EQ(stolen_percent(1000, 1200, 2000, 1), 10.0);
  // Rounded to one decimal.
  EXPECT_DOUBLE_EQ(stolen_percent(0, 1, 1003, 1), 0.1);
}

TEST(CheckVmwareGuest, StolenRateIsMillisecondsPerSecond) {
  EXPECT_DOUBLE_EQ(stolen_rate(1000, 1200, 1000), 200.0);
  EXPECT_DOUBLE_EQ(stolen_rate(1000, 1200, 2000), 100.0);
}

TEST(CheckVmwareGuest, CounterGoingBackwardsOrNoTimeIsZero) {
  // VMware Tools restarted, or the VM moved: the total restarts from 0.
  EXPECT_DOUBLE_EQ(stolen_percent(5000, 10, 1000, 2), 0.0);
  EXPECT_DOUBLE_EQ(stolen_rate(5000, 10, 1000), 0.0);
  EXPECT_DOUBLE_EQ(stolen_percent(1000, 1200, 0, 2), 0.0);
  EXPECT_DOUBLE_EQ(stolen_rate(1000, 1200, -5), 0.0);
}

TEST(CheckVmwareGuest, LimitsAtTheSentinelAreUnlimited) {
  EXPECT_EQ(limit_value(4294967295.0), -1);
  EXPECT_EQ(limit_value(18446744073709551615.0), -1);
  EXPECT_EQ(limit_value(-1), -1);
  EXPECT_EQ(limit_value(2000), 2000);
  EXPECT_EQ(limit_value(0), 0);
}

// --- record ------------------------------------------------------------------

TEST(CheckVmwareGuest, RecordCarriesTheCounters) {
  const vmware_guest g = only(healthy(80, 0, 0));
  EXPECT_EQ(g.name, "vmware");
  EXPECT_EQ(g.host_info, "available");
  EXPECT_EQ(g.missing_counters, "");
  EXPECT_EQ(g.vcpus, 4);
  EXPECT_DOUBLE_EQ(g.cpu_load, 12.3);
  EXPECT_DOUBLE_EQ(g.cpu_stolen_pct, 2.0);
  EXPECT_DOUBLE_EQ(g.cpu_stolen_rate, 80.0);
  EXPECT_EQ(g.cpu_stolen_ms, 100080);
  EXPECT_EQ(g.cpu_effective_mhz, 1250);
  EXPECT_EQ(g.cpu_host_mhz, 2600);
  EXPECT_EQ(g.cpu_limit, -1);
  EXPECT_EQ(g.cpu_shares, 4000);
  EXPECT_EQ(g.memory_active, 1024 * kMiB);
  EXPECT_EQ(g.memory_limit, -1);
  EXPECT_EQ(g.memory_mapped, 8192 * kMiB);
  EXPECT_EQ(g.memory_shares, 81920);
  EXPECT_EQ(g.memory_target, 8192 * kMiB);
  EXPECT_EQ(g.memory_used, 7000 * kMiB);
}

TEST(CheckVmwareGuest, ConfiguredLimitsAreConvertedToBytes) {
  guest_sample s = healthy();
  s.cpu[names::cpu_limit] = 2000;
  s.memory[names::memory_limit] = 4096;
  const vmware_guest g = only(s);
  EXPECT_EQ(g.cpu_limit, 2000);
  EXPECT_EQ(g.memory_limit, 4096 * kMiB);
}

TEST(CheckVmwareGuest, NeitherCounterSetMeansNoRecord) { EXPECT_TRUE(build_guests(guest_sample()).empty()); }

TEST(CheckVmwareGuest, AllZeroHostFiguresAreHidden) {
  // The counter sets exist, but the host withholds its figures: every value
  // reads 0, which must not be mistaken for an uncontended VM.
  guest_sample s;
  s.cpu_present = true;
  s.memory_present = true;
  s.vcpus = 2;
  for (const std::string &c : vmware_guest_check::cpu_gauge_counters()) s.cpu[c] = 0;
  s.cpu[names::cpu_load] = 0;
  for (const std::string &c : vmware_guest_check::memory_counters()) s.memory[c] = 0;
  s.stolen_sampled = true;
  s.elapsed_ms = 1000;
  EXPECT_EQ(only(s).host_info, "hidden");
}

TEST(CheckVmwareGuest, MissingCountersArePartialAndListed) {
  guest_sample s = healthy();
  s.memory.erase(names::memory_swapped);
  s.cpu.erase(names::cpu_shares);
  const vmware_guest g = only(s);
  EXPECT_EQ(g.host_info, "partial");
  EXPECT_EQ(g.missing_counters, "VM Processor\\Shares, VM Memory\\Memory Swapped in MB");

  // A counter the thresholds do not need is listed but does not make the
  // figures partial.
  guest_sample extra = healthy();
  extra.cpu.erase(names::cpu_shares);
  const vmware_guest e = only(extra);
  EXPECT_EQ(e.host_info, "available");
  EXPECT_EQ(e.missing_counters, "VM Processor\\Shares");
}

TEST(CheckVmwareGuest, UnreadableStolenTimeIsPartial) {
  guest_sample s = healthy();
  s.stolen_sampled = false;
  const vmware_guest g = only(s);
  EXPECT_EQ(g.host_info, "partial");
  EXPECT_DOUBLE_EQ(g.cpu_stolen_pct, 0.0);
  EXPECT_EQ(g.missing_counters, "VM Processor\\CPU stolen time");
}

TEST(CheckVmwareGuest, OneCounterSetAloneIsPartial) {
  guest_sample s = healthy();
  s.memory_present = false;
  s.memory.clear();
  const vmware_guest g = only(s);
  EXPECT_EQ(g.host_info, "partial");
  EXPECT_NE(g.missing_counters.find("VM Memory\\Memory Ballooned in MB"), std::string::npos) << g.missing_counters;
}

// --- check -------------------------------------------------------------------

TEST(CheckVmwareGuest, HealthyGuestIsOk) {
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check(healthy(40), {}, response), PB::Common::ResultCode::OK) << join_lines(response);
  EXPECT_NE(join_lines(response).find("VMware guest: CPU stolen 1"), std::string::npos) << join_lines(response);
  EXPECT_NE(join_lines(response).find("host info available"), std::string::npos) << join_lines(response);
}

TEST(CheckVmwareGuest, BallooningWarns) {
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check(healthy(0, 512), {}, response), PB::Common::ResultCode::WARNING) << join_lines(response);
}

TEST(CheckVmwareGuest, HostSwappingIsCritical) {
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check(healthy(0, 512, 1), {}, response), PB::Common::ResultCode::CRITICAL) << join_lines(response);
}

TEST(CheckVmwareGuest, StealThresholds) {
  // 4 vCPUs over one second: 240 ms is 6%, 480 ms is 12%.
  PB::Commands::QueryResponseMessage::Response warn;
  EXPECT_EQ(run_check(healthy(240), {}, warn), PB::Common::ResultCode::WARNING) << join_lines(warn);
  PB::Commands::QueryResponseMessage::Response crit;
  EXPECT_EQ(run_check(healthy(480), {}, crit), PB::Common::ResultCode::CRITICAL) << join_lines(crit);
  PB::Commands::QueryResponseMessage::Response custom;
  EXPECT_EQ(run_check(healthy(480), {"warn=cpu_stolen_pct > 20", "crit=cpu_stolen_pct > 30"}, custom), PB::Common::ResultCode::OK) << join_lines(custom);
}

TEST(CheckVmwareGuest, HiddenHostInfoWarnsByDefault) {
  guest_sample s = healthy();
  s.cpu[names::cpu_host_mhz] = 0;
  s.cpu[names::cpu_effective_mhz] = 0;
  s.memory[names::memory_mapped] = 0;
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check(s, {}, response), PB::Common::ResultCode::WARNING) << join_lines(response);
  EXPECT_NE(join_lines(response).find("host info hidden"), std::string::npos) << join_lines(response);
}

TEST(CheckVmwareGuest, SizeUnitsWorkOnMemoryKeywords) {
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check(healthy(0, 600), {"warn=memory_ballooned > 512M", "crit=memory_ballooned > 1G"}, response), PB::Common::ResultCode::WARNING)
      << join_lines(response);
}

TEST(CheckVmwareGuest, NotAGuestIsTheUnknownEmptyState) {
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check(guest_sample(), {}, response), PB::Common::ResultCode::UNKNOWN) << join_lines(response);
  EXPECT_NE(join_lines(response).find("No VMware guest counters found"), std::string::npos) << join_lines(response);

  // A mixed fleet can make it OK.
  PB::Commands::QueryResponseMessage::Response ok;
  EXPECT_EQ(run_check(guest_sample(), {"empty-state=ok"}, ok), PB::Common::ResultCode::OK) << join_lines(ok);
  EXPECT_NE(join_lines(ok).find("No VMware guest counters found"), std::string::npos) << join_lines(ok);
}

TEST(CheckVmwareGuest, KeywordsRenderInDetailSyntax) {
  guest_sample s = healthy(0, 256);
  s.memory[names::memory_limit] = 4096;
  PB::Commands::QueryResponseMessage::Response response;
  EXPECT_EQ(run_check(s,
                      {"warn=none", "crit=none", "top-syntax=${list}",
                       "detail-syntax=${name} vcpus=${vcpus} host=${cpu_host_mhz} limit=${cpu_limit} mlimit=${memory_limit} shares=${memory_shares}"},
                      response),
            PB::Common::ResultCode::OK)
      << join_lines(response);
  EXPECT_EQ(join_lines(response), "vmware vcpus=4 host=2600 limit=-1 mlimit=4GB shares=81920");
}
