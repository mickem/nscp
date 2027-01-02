// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_oom.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using oom_check::evaluate;
using oom_check::filter_obj;
using oom_check::kill_watch;
using oom_check::log_kill;
using oom_check::parse_kmsg_record;
using oom_check::reading;

namespace {

const long long hour = 3600;

// The machine has been up for 100 hours.
const long long now = 100 * hour;

log_kill killed(const long long at, const std::string &process, const long long pid) {
  log_kill k;
  k.at = at;
  k.process = process;
  k.pid = pid;
  return k;
}

reading count_only(const long long total, const long long at = now) {
  reading r;
  r.total = total;
  r.now = at;
  return r;
}

reading with_log(const long long total, const std::vector<log_kill> &log) {
  reading r = count_only(total);
  r.log_readable = true;
  r.log = log;
  return r;
}

struct result {
  PB::Common::ResultCode code;
  std::string message;
  int reads;
};

result run(const std::vector<std::string> &args, const reading &data, kill_watch &watch) {
  PB::Commands::QueryRequestMessage::Request request;
  request.set_command("check_oom");
  for (const std::string &a : args) request.add_arguments(a);
  PB::Commands::QueryResponseMessage::Response response;
  result out;
  out.reads = 0;
  oom_check::check_from(request, &response, watch, [&]() {
    out.reads++;
    return data;
  });
  out.code = response.result();
  if (response.lines_size() > 0) out.message = response.lines(0).message();
  return out;
}

}  // namespace

// --- the kernel log ----------------------------------------------------------

TEST(CheckOomLog, ParsesTheKillOfEveryKernel) {
  log_kill k;
  ASSERT_TRUE(parse_kmsg_record("3,1234,5678901234,-;Out of memory: Killed process 42 (java) total-vm:1234kB, anon-rss:1000kB, UID:0\n", k));
  EXPECT_EQ(5678, k.at);
  EXPECT_EQ(42, k.pid);
  EXPECT_EQ("java", k.process);
  ASSERT_TRUE(parse_kmsg_record("3,7,1000000,-,caller=T1;Memory cgroup out of memory: Killed process 7 (node) total-vm:1kB\n SUBSYSTEM=x\n", k));
  EXPECT_EQ(1, k.at);
  EXPECT_EQ("node", k.process);
  // Before Linux 5.0.
  ASSERT_TRUE(parse_kmsg_record("3,7,1000000,-;Killed process 8 (httpd) total-vm:1kB, anon-rss:1kB", k));
  EXPECT_EQ("httpd", k.process);
  ASSERT_TRUE(parse_kmsg_record("3,7,1000000,-;Killed process 9, UID 48, (httpd) total-vm:1kB, anon-rss:1kB", k));
  EXPECT_EQ(9, k.pid);
  EXPECT_EQ("httpd", k.process);
}

TEST(CheckOomLog, ANameMayHoldBracketsAndCannotStartPerfdata) {
  log_kill k;
  ASSERT_TRUE(parse_kmsg_record("3,7,1000000,-;Out of memory: Killed process 5 (a) (b|'x'=1) total-vm:1kB\n", k));
  EXPECT_EQ("a) (b_'x'=1", k.process);
}

TEST(CheckOomLog, IgnoresEverythingElse) {
  log_kill k;
  EXPECT_FALSE(parse_kmsg_record("", k));
  EXPECT_FALSE(parse_kmsg_record("no header", k));
  EXPECT_FALSE(parse_kmsg_record(";", k));
  EXPECT_FALSE(parse_kmsg_record("3,7;Out of memory: Killed process 5 (a) total-vm:1kB", k));
  EXPECT_FALSE(parse_kmsg_record("3,7,x,-;Out of memory: Killed process 5 (a) total-vm:1kB", k));
  EXPECT_FALSE(parse_kmsg_record("6,7,1000000,-;oom_reaper: reaped process 5 (a), now anon-rss:0kB", k));
  EXPECT_FALSE(parse_kmsg_record("3,7,1000000,-;Out of memory: Kill process 5 (a) score 900 or sacrifice child", k));
  EXPECT_FALSE(parse_kmsg_record("3,7,1000000,-;Killed process 5", k));
  // Written to /dev/kmsg by a program (facility 1), not by the kernel.
  EXPECT_FALSE(parse_kmsg_record("11,7,1000000,-;Out of memory: Killed process 5 (a) total-vm:1kB", k));
}

// --- the watch ---------------------------------------------------------------

TEST(CheckOomWatch, TheFirstReadingIsTheBaseline) {
  kill_watch w;
  EXPECT_FALSE(w.get().started);
  w.observe(5, 100);
  EXPECT_TRUE(w.get().started);
  EXPECT_EQ(100, w.get().since);
  EXPECT_TRUE(w.get().increases.empty());
}

TEST(CheckOomWatch, RecordsOnlyIncreasesAndMergesThoseOfAMinute) {
  kill_watch w;
  w.observe(5, 100);
  w.observe(5, 110);
  w.observe(7, 120);
  w.observe(8, 150);
  w.observe(7, 155);  // an older reading arriving late
  w.observe(9, 200);
  const std::vector<kill_watch::increase> i = w.get().increases;
  ASSERT_EQ(2u, i.size());
  EXPECT_EQ(3, i[0].kills);
  EXPECT_EQ(150, i[0].last);
  EXPECT_EQ(1, i[1].kills);
}

TEST(CheckOomWatch, ForgetsWhatNoWindowReaches) {
  kill_watch w;
  w.observe(0, 0);
  for (long long minute = 1; minute <= 3 * 24 * 60; minute++) w.observe(minute, minute * 60);
  EXPECT_LE(w.get().increases.size(), 24u * 60 + 1);
}

// --- the verdict -------------------------------------------------------------

TEST(CheckOomVerdict, AKillSeenInTheWindowIsRecentUntilItLeavesIt) {
  kill_watch w;
  w.observe(2, now - 10 * hour);
  w.observe(3, now - 2 * hour);
  w.observe(4, now - 60);
  const filter_obj in_hour = evaluate(count_only(4), w.get(), hour);
  EXPECT_EQ(1, in_hour.recent);
  EXPECT_EQ(4, in_hour.since_boot);
  EXPECT_EQ(0, in_hour.undated);
  EXPECT_EQ(2, evaluate(count_only(4), w.get(), 3 * hour).recent);
}

// Started a minute ago, with kills on the counter and no log to date them.
TEST(CheckOomVerdict, KillsFromBeforeTheAgentStartedAreUndated) {
  kill_watch w;
  w.observe(3, now - 60);
  const filter_obj o = evaluate(count_only(3), w.get(), hour);
  EXPECT_EQ(0, o.recent);
  EXPECT_EQ(3, o.undated);
  // Once the agent has watched the whole window they cannot be in it.
  EXPECT_EQ(0, evaluate(count_only(3, now + 2 * hour), w.get(), hour).undated);
}

TEST(CheckOomVerdict, EveryKillIsRecentWhenTheMachineBootedInTheWindow) {
  kill_watch w;
  w.observe(3, 600);
  const filter_obj o = evaluate(count_only(3, 660), w.get(), hour);
  EXPECT_EQ(3, o.recent);
  EXPECT_EQ(0, o.undated);
}

TEST(CheckOomVerdict, ACompleteLogDatesAndNamesThem) {
  kill_watch w;
  w.observe(3, now - 60);
  const filter_obj o = evaluate(with_log(3, {killed(now - 5 * hour, "old", 1), killed(now - 1800, "java", 2), killed(now - 900, "node", 3)}), w.get(), hour);
  EXPECT_EQ(2, o.recent);
  EXPECT_EQ(0, o.undated);
  EXPECT_EQ("node (3), java (2)", o.victims);
}

// After months of uptime the log's clock can be minutes behind.
TEST(CheckOomVerdict, AKillTheWatchSawCountsEvenIfTheLogClockLags) {
  kill_watch w;
  w.observe(0, now - 10 * hour);
  w.observe(0, now - 40);
  w.observe(1, now - 30);
  const filter_obj o = evaluate(with_log(1, {killed(now - 450, "java", 2)}), w.get(), 300);
  EXPECT_EQ(1, o.recent);
  EXPECT_EQ("java (2)", o.victims);
}

// Nobody had read the count for hours: the log knows better when it was.
TEST(CheckOomVerdict, ACompleteLogDatesAKillThatWasNoticedLate) {
  kill_watch w;
  w.observe(0, now - 10 * hour);
  w.observe(1, now);
  const filter_obj o = evaluate(with_log(1, {killed(now - 5 * hour, "java", 2)}), w.get(), hour);
  EXPECT_EQ(0, o.recent);
  EXPECT_EQ("", o.victims);
}

// The log is a ring: its oldest records are overwritten.
TEST(CheckOomVerdict, ALogThatLostSomeIsCombinedWithTheWatch) {
  kill_watch w;
  w.observe(3, now - 1800);
  w.observe(5, now - 60);
  const filter_obj o = evaluate(with_log(5, {killed(now - 60, "java", 2)}), w.get(), hour);
  EXPECT_EQ(2, o.recent);
  EXPECT_EQ(3, o.undated);
}

TEST(CheckOomVerdict, ListsAtMostTenVictims) {
  std::vector<log_kill> log;
  for (int i = 1; i <= 12; i++) log.push_back(killed(now - 60, "p", i));
  kill_watch w;
  const std::string victims = evaluate(with_log(12, log), w.get(), hour).victims;
  EXPECT_EQ(0u, victims.find("p (12), p (11)"));
  EXPECT_EQ(std::string::npos, victims.find("p (2)"));
  EXPECT_NE(std::string::npos, victims.find(", ..."));
}

// --- the check ---------------------------------------------------------------

TEST(CheckOom, IsOkWithoutKills) {
  kill_watch w;
  const result r = run({}, count_only(0), w);
  EXPECT_EQ(PB::Common::ResultCode::OK, r.code);
  EXPECT_EQ("OK: no process killed by the OOM killer in the last 1h", r.message);
}

TEST(CheckOom, WarnsOnARecentKillByDefault) {
  kill_watch w;
  const result r = run({}, with_log(1, {killed(now - 60, "java", 42)}), w);
  EXPECT_EQ(PB::Common::ResultCode::WARNING, r.code);
  EXPECT_EQ("WARNING: 1 process(es) killed by the OOM killer in the last 1h: java (42)", r.message);
}

TEST(CheckOom, SaysWhyThereAreNoNames) {
  kill_watch w;
  w.observe(0, now - 2 * hour);
  const result r = run({}, count_only(2), w);
  EXPECT_EQ(PB::Common::ResultCode::WARNING, r.code);
  EXPECT_EQ("WARNING: 2 process(es) killed by the OOM killer in the last 1h (the kernel log, which has their names, cannot be read)", r.message);
}

TEST(CheckOom, MentionsUndatedKillsAndCanAlertOnThem) {
  kill_watch w;
  EXPECT_EQ("OK: no process killed by the OOM killer in the last 1h, 3 since boot, 3 at an unknown time before the agent started",
            run({}, count_only(3), w).message);
  EXPECT_EQ(PB::Common::ResultCode::WARNING, run({"warning=recent > 0 or undated > 0"}, count_only(3), w).code);
}

TEST(CheckOom, TheVictimCanDecideTheStatus) {
  kill_watch w;
  const reading data = with_log(1, {killed(now - 60, "postgres", 42)});
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, run({"critical=victims like 'postgres'"}, data, w).code);
  EXPECT_EQ(PB::Common::ResultCode::WARNING, run({"critical=victims like 'java'"}, data, w).code);
}

TEST(CheckOom, TheWindowIsValidatedBeforeAnythingIsRead) {
  kill_watch w;
  for (const std::string window : {"0", "25h", "soon", "-1h", ""}) {
    const result r = run({"window=" + window}, count_only(0), w);
    EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, r.code) << window;
    EXPECT_EQ(0, r.reads) << window;
  }
  EXPECT_EQ(PB::Common::ResultCode::OK, run({"window=24h"}, count_only(0), w).code);
}

TEST(CheckOom, WithoutACountTheReasonIsReported) {
  kill_watch w;
  reading data;
  data.unavailable = "no count here";
  const result r = run({}, data, w);
  EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, r.code);
  EXPECT_EQ("no count here", r.message);
  EXPECT_FALSE(w.get().started);
}
