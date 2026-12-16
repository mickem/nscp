// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The `mssql` metrics: joining two reads of the counters into rates, the
// bundle that is published (keys, types, units, and what is left out), the
// staleness rule, the retry backoff and the sampler thread's lifecycle.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include "check_mssql_counters.hpp"
#include "mssql_metrics.hpp"
#include "mssql_metrics_refresher.hpp"

namespace {

using check_mssql_counters_command::counter_sample;
using check_mssql_counters_command::counters_info;

counter_sample a_sample(const long long batches, const long long ple = 4210) {
  counter_sample s;
  s["Batch Requests/sec"] = batches;
  s["Page life expectancy"] = ple;
  s["Buffer cache hit ratio"] = 1000000 + batches;
  s["Buffer cache hit ratio base"] = 1000100 + batches;
  return s;
}

const PB::Metrics::MetricsBundle *child(const PB::Metrics::MetricsBundle &bundle, const std::string &key) {
  for (int i = 0; i < bundle.children_size(); ++i) {
    if (bundle.children(i).key() == key) return &bundle.children(i);
  }
  return nullptr;
}

const PB::Metrics::Metric *value(const PB::Metrics::MetricsBundle &bundle, const std::string &key) {
  for (int i = 0; i < bundle.value_size(); ++i) {
    if (bundle.value(i).key() == key) return &bundle.value(i);
  }
  return nullptr;
}

}  // namespace

// --- joining two reads -----------------------------------------------------------

TEST(MssqlMetricsJoin, AFirstReadHasNothingToCompareWith) {
  const counter_sample now = a_sample(500);
  const auto rows = check_mssql_counters_command::join_samples(nullptr, now, 0);
  ASSERT_EQ(rows.size(), now.size());
  for (const auto &row : rows) EXPECT_FALSE(row.has_prev) << row.name;
}

TEST(MssqlMetricsJoin, ACounterThePreviousReadLackedHasNoPreviousValue) {
  counter_sample before = a_sample(500);
  before.erase("Batch Requests/sec");
  const auto rows = check_mssql_counters_command::join_samples(&before, a_sample(560), 60000);
  for (const auto &row : rows) {
    EXPECT_EQ(row.elapsed_ms, 60000);
    EXPECT_EQ(row.has_prev, row.name != "Batch Requests/sec") << row.name;
  }
}

TEST(MssqlMetricsSampler, RatesAreTheAverageOverTheTimeBetweenTwoReads) {
  mssql_metrics::sampler sampler;
  const auto t0 = std::chrono::steady_clock::now();
  const counters_info first = sampler.next(a_sample(10000), t0);
  EXPECT_EQ(first.page_life_expectancy, 4210);
  EXPECT_LT(first.batch_requests, 0) << "no rate from one read";

  // 6000 batches in 60s.
  const counters_info second = sampler.next(a_sample(16000, 4270), t0 + std::chrono::seconds(60));
  EXPECT_DOUBLE_EQ(second.batch_requests, 100.0);
  EXPECT_EQ(second.page_life_expectancy, 4270);
  EXPECT_DOUBLE_EQ(second.hit_ratio, 100.0);  // 6000 hits of 6000 lookups in the window
}

TEST(MssqlMetricsSampler, ARestartedInstanceGivesNoRateRatherThanANegativeOne) {
  mssql_metrics::sampler sampler;
  const auto t0 = std::chrono::steady_clock::now();
  sampler.next(a_sample(16000), t0);
  // The counters restarted from 0 with the instance.
  const counters_info after = sampler.next(a_sample(40), t0 + std::chrono::seconds(60));
  EXPECT_LT(after.batch_requests, 0);
  // And the read after that compares with the restarted one.
  const counters_info later = sampler.next(a_sample(640), t0 + std::chrono::seconds(120));
  EXPECT_DOUBLE_EQ(later.batch_requests, 10.0);
}

// --- the bundle --------------------------------------------------------------------

TEST(MssqlMetricsPublish, PublishesTheCountersUnderTheCheckKeywordNames) {
  counters_info c;
  c.hit_ratio = 99.5;
  c.page_life_expectancy = 4210;
  c.batch_requests = 125;
  c.compilations = 3;
  c.recompilations = 1;
  c.lazy_writes = 0;
  c.deadlocks = 0;
  c.lock_waits = 2;
  c.latch_wait_ms = 7LL;
  mssql_metrics::publication what;
  what.data = &c;
  what.up = true;
  what.last_success_age = 12;

  PB::Metrics::MetricsMessage::Response response;
  mssql_metrics::publish(what, &response);
  ASSERT_EQ(response.bundles_size(), 1);
  const PB::Metrics::MetricsBundle &bundle = response.bundles(0);
  EXPECT_EQ(bundle.key(), "mssql");
  ASSERT_NE(value(bundle, "up"), nullptr);
  EXPECT_DOUBLE_EQ(value(bundle, "up")->gauge_value().value(), 1);
  ASSERT_NE(value(bundle, "last_success_age"), nullptr);
  EXPECT_EQ(value(bundle, "last_success_age")->unit(), "seconds");

  const PB::Metrics::MetricsBundle *counters = child(bundle, "counters");
  ASSERT_NE(counters, nullptr);
  const char *const rates[] = {"batch_requests", "compilations", "recompilations", "lazy_writes", "deadlocks", "lock_waits"};
  for (const char *name : rates) {
    const PB::Metrics::Metric *m = value(*counters, name);
    ASSERT_NE(m, nullptr) << name;
    EXPECT_TRUE(m->has_gauge_value()) << name << ": a rate goes down again";
    EXPECT_TRUE(m->unit().empty()) << name << ": a per-second rate declares no unit";
    EXPECT_FALSE(m->desc().empty()) << name;
  }
  EXPECT_DOUBLE_EQ(value(*counters, "batch_requests")->gauge_value().value(), 125);
  ASSERT_NE(value(*counters, "hit_ratio"), nullptr);
  EXPECT_EQ(value(*counters, "hit_ratio")->unit(), "percent");
  EXPECT_DOUBLE_EQ(value(*counters, "hit_ratio")->gauge_value().value(), 99.5);
  ASSERT_NE(value(*counters, "page_life_expectancy"), nullptr);
  EXPECT_EQ(value(*counters, "page_life_expectancy")->unit(), "seconds");
  ASSERT_NE(value(*counters, "latch_wait"), nullptr);
  EXPECT_EQ(value(*counters, "latch_wait")->unit(), "milliseconds");
  EXPECT_DOUBLE_EQ(value(*counters, "latch_wait")->gauge_value().value(), 7);
}

TEST(MssqlMetricsPublish, AnUnavailableCounterGetsNoSeries) {
  // A first read: the page life expectancy and nothing that needs two reads.
  counters_info c;
  c.page_life_expectancy = 4210;
  mssql_metrics::publication what;
  what.data = &c;
  what.up = true;
  what.last_success_age = 0;

  PB::Metrics::MetricsMessage::Response response;
  mssql_metrics::publish(what, &response);
  const PB::Metrics::MetricsBundle *counters = child(response.bundles(0), "counters");
  ASSERT_NE(counters, nullptr);
  EXPECT_EQ(counters->value_size(), 1) << "never a -1";
  EXPECT_NE(value(*counters, "page_life_expectancy"), nullptr);
  EXPECT_EQ(value(*counters, "latch_wait"), nullptr);
}

TEST(MssqlMetricsPublish, WithoutDataOnlyUpAndTheAgeArePublished) {
  mssql_metrics::publication what;
  what.last_success_age = 400;
  PB::Metrics::MetricsMessage::Response response;
  mssql_metrics::publish(what, &response);
  const PB::Metrics::MetricsBundle &bundle = response.bundles(0);
  EXPECT_DOUBLE_EQ(value(bundle, "up")->gauge_value().value(), 0);
  EXPECT_NE(value(bundle, "last_success_age"), nullptr);
  EXPECT_EQ(bundle.children_size(), 0);

  // No read has ever succeeded: there is no age to give.
  mssql_metrics::publication never;
  PB::Metrics::MetricsMessage::Response response2;
  mssql_metrics::publish(never, &response2);
  EXPECT_EQ(value(response2.bundles(0), "last_success_age"), nullptr);
}

// --- levels ([/settings/mssql/metrics]) ---------------------------------------------

namespace {
mssql_metrics::publication some_counters(const counters_info &c) {
  mssql_metrics::publication what;
  what.data = &c;
  what.up = true;
  what.last_success_age = 3;
  return what;
}
}  // namespace

TEST(MssqlMetricsLevels, TheDefaultPolicyAndSummaryAreTheSameAsBefore) {
  counters_info c;
  c.hit_ratio = 99.5;
  c.page_life_expectancy = 4210;
  c.batch_requests = 125;
  PB::Metrics::MetricsMessage::Response before;
  mssql_metrics::publish(some_counters(c), &before);
  // The counters describe the server as a whole: nothing for a summary to drop.
  for (const nscapi::metrics_level::level l : {nscapi::metrics_level::level::full, nscapi::metrics_level::level::summary}) {
    PB::Metrics::MetricsMessage::Response r;
    mssql_metrics::publish(some_counters(c), &r, nscapi::metrics_level::policy(l));
    EXPECT_EQ(r.SerializeAsString(), before.SerializeAsString()) << nscapi::metrics_level::to_string(l);
  }
}

TEST(MssqlMetricsLevels, OffPublishesNothingAndCountersOffLeavesUpAndTheAge) {
  counters_info c;
  c.page_life_expectancy = 4210;
  PB::Metrics::MetricsMessage::Response off;
  mssql_metrics::publish(some_counters(c), &off, nscapi::metrics_level::policy(nscapi::metrics_level::level::off));
  EXPECT_EQ(off.bundles_size(), 0);

  PB::Metrics::MetricsMessage::Response no_counters;
  mssql_metrics::publish(some_counters(c), &no_counters,
                         nscapi::metrics_level::policy(nscapi::metrics_level::level::full, {{"counters", nscapi::metrics_level::level::off}}));
  ASSERT_EQ(no_counters.bundles_size(), 1);
  EXPECT_EQ(no_counters.bundles(0).children_size(), 0);
  EXPECT_NE(value(no_counters.bundles(0), "up"), nullptr);
}

// --- staleness ---------------------------------------------------------------------

TEST(MssqlMetricsStaleness, TheLastGoodReadStandsForThreeIntervalsThenOnlyUpAndAgeRemain) {
  mssql_metrics_refresher::status s;
  const auto now = std::chrono::steady_clock::now();
  s.good = std::make_shared<counters_info>();
  s.good_at = now - std::chrono::seconds(30);
  s.attempted = true;
  s.last_ok = true;
  auto p = mssql_metrics_refresher::publication_of(s, now, std::chrono::seconds(180));
  EXPECT_TRUE(p.up);
  EXPECT_EQ(p.last_success_age, 30);
  EXPECT_EQ(p.data, s.good.get());

  // The latest read failed: still the last good numbers, but up says so.
  s.last_ok = false;
  s.good_at = now - std::chrono::seconds(180);
  p = mssql_metrics_refresher::publication_of(s, now, std::chrono::seconds(180));
  EXPECT_FALSE(p.up);
  EXPECT_EQ(p.data, s.good.get());

  s.good_at = now - std::chrono::seconds(181);
  p = mssql_metrics_refresher::publication_of(s, now, std::chrono::seconds(180));
  EXPECT_FALSE(p.up);
  EXPECT_EQ(p.last_success_age, 181);
  EXPECT_EQ(p.data, nullptr);
}

TEST(MssqlMetricsStaleness, NothingIsSaidBeforeTheFirstReadUnlessItNeverFinishes) {
  mssql_metrics_refresher::status s;
  const auto now = std::chrono::steady_clock::now();
  EXPECT_TRUE(mssql_metrics_refresher::publication_of(s, now, std::chrono::seconds(180)).silent) << "not started: nothing to say";

  s.started = true;
  s.started_at = now - std::chrono::seconds(30);
  EXPECT_TRUE(mssql_metrics_refresher::publication_of(s, now, std::chrono::seconds(180)).silent) << "the first read may still be running";

  s.started_at = now - std::chrono::seconds(181);
  const auto p = mssql_metrics_refresher::publication_of(s, now, std::chrono::seconds(180));
  EXPECT_FALSE(p.silent);
  EXPECT_FALSE(p.up);
  EXPECT_LT(p.last_success_age, 0) << "no success, so no age";

  // A server that never answered: a failure, said at once.
  s.attempted = true;
  s.last_ok = false;
  const auto failed = mssql_metrics_refresher::publication_of(s, now, std::chrono::seconds(180));
  EXPECT_FALSE(failed.silent);
  EXPECT_FALSE(failed.up);
  EXPECT_EQ(failed.data, nullptr);
}

// --- the retry backoff -------------------------------------------------------------

TEST(MssqlMetricsRetry, AServerThatCannotBeReadIsAskedLessAndLessOften) {
  const std::chrono::seconds minute(60);
  EXPECT_EQ(mssql_metrics_refresher::retry_wait(minute, 0), std::chrono::seconds(60));
  EXPECT_EQ(mssql_metrics_refresher::retry_wait(minute, 1), std::chrono::seconds(120));
  EXPECT_EQ(mssql_metrics_refresher::retry_wait(minute, 2), std::chrono::seconds(240));
  EXPECT_EQ(mssql_metrics_refresher::retry_wait(minute, 3), std::chrono::seconds(480));
  EXPECT_EQ(mssql_metrics_refresher::retry_wait(minute, 4), mssql_metrics_refresher::max_retry_wait);
  EXPECT_EQ(mssql_metrics_refresher::retry_wait(minute, 1000), mssql_metrics_refresher::max_retry_wait);
  // An interval longer than the cap is never shortened by it.
  EXPECT_EQ(mssql_metrics_refresher::retry_wait(std::chrono::seconds(3600), 5), std::chrono::seconds(3600));
}

// --- the sampler thread ------------------------------------------------------------

namespace {

// Polls `cond` for up to `seconds`.
template <class Cond>
bool eventually(Cond cond, const int seconds = 5) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (std::chrono::steady_clock::now() < deadline) {
    if (cond()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return cond();
}

struct recorder {
  std::atomic<int> walks{0};
  std::atomic<int> problems{0};
  std::atomic<int> recoveries{0};
  std::atomic<int> deaths{0};
};

std::shared_ptr<mssql_metrics_refresher> make_refresher(recorder &r, mssql_metrics_refresher::walk_fn walk, int interval_seconds = 60) {
  return std::make_shared<mssql_metrics_refresher>(
      std::chrono::seconds(interval_seconds), walk, [&r](const std::string &) { ++r.deaths; },
      [&r](const bool problem, const std::string &) { problem ? ++r.problems : ++r.recoveries; });
}

}  // namespace

TEST(MssqlMetricsRefresher, StartsOnceReadsAtOnceAndStopsWithoutWaitingForTheInterval) {
  recorder r;
  auto refresher = make_refresher(r, [&r](counters_info &out, std::string &) {
    ++r.walks;
    out.page_life_expectancy = 4210;
    return true;
  });
  EXPECT_FALSE(refresher->running());
  EXPECT_FALSE(refresher->get().attempted);
  refresher->ensure_started();
  refresher->ensure_started();
  ASSERT_TRUE(eventually([&]() { return refresher->get().walks == 1; }));
  const mssql_metrics_refresher::status s = refresher->get();
  EXPECT_TRUE(s.attempted);
  EXPECT_TRUE(s.last_ok);
  ASSERT_TRUE(s.good);
  EXPECT_EQ(s.good->page_life_expectancy, 4210);
  EXPECT_TRUE(refresher->running());

  // The next read is a minute away; stop does not wait for it.
  const auto before = std::chrono::steady_clock::now();
  refresher->stop();
  EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(2));
  EXPECT_FALSE(refresher->running());
  EXPECT_EQ(r.walks.load(), 1);  // one thread, one read
  EXPECT_EQ(r.deaths.load(), 0);

  // Stopped is final: a fetchMetrics racing a reload cannot bring it back.
  refresher->ensure_started();
  EXPECT_FALSE(refresher->running());
  EXPECT_EQ(r.walks.load(), 1);
}

TEST(MssqlMetricsRefresher, AFailedReadIsLoggedOnceAndTheRecoveryOnce) {
  recorder r;
  std::atomic<bool> fail{true};
  auto refresher = make_refresher(
      r,
      [&](counters_info &, std::string &error) {
        ++r.walks;
        if (fail.load()) {
          error = "Failed to connect to SQL Server 'localhost': [08001]";
          return false;
        }
        return true;
      },
      1);
  refresher->ensure_started();
  // The second read comes 2s after the first (the backoff): two failed
  // reads, one line. The status is updated before the line is logged, hence
  // the polling.
  ASSERT_TRUE(eventually([&]() { return refresher->get().walks >= 2; }));
  ASSERT_TRUE(eventually([&]() { return r.problems.load() == 1; }));
  EXPECT_FALSE(refresher->get().last_ok);
  EXPECT_FALSE(refresher->get().good);
  fail = false;
  // The third read comes 4s after the second.
  ASSERT_TRUE(eventually([&]() { return refresher->get().last_ok; }, 20));
  ASSERT_TRUE(eventually([&]() { return r.recoveries.load() == 1; }));
  EXPECT_EQ(r.problems.load(), 1);
  refresher->stop();
  EXPECT_EQ(r.deaths.load(), 0);
}

TEST(MssqlMetricsRefresher, AnExceptionInAReadIsAFailedReadNotADeadThread) {
  recorder r;
  auto refresher = make_refresher(r, [&r](counters_info &, std::string &) -> bool {
    ++r.walks;
    throw std::runtime_error("boom");
  });
  refresher->ensure_started();
  ASSERT_TRUE(eventually([&]() { return refresher->get().walks == 1; }));
  ASSERT_TRUE(eventually([&]() { return r.problems.load() == 1; }));
  EXPECT_TRUE(refresher->running());
  EXPECT_EQ(r.deaths.load(), 0);
  refresher.reset();  // the destructor stops and joins
}
