// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The `mssql` metrics: joining two reads of the counters into rates, the
// bundle that is published (keys, types, units, and what is left out), the
// staleness rule, the retry backoff and the sampler thread's lifecycle.

#include "mssql_metrics.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

#include "check_mssql_counters.hpp"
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

// --- the slot: what a reload does to the refresher ---------------------------------

namespace {

// A read that blocks until released: a login to a server that does not answer.
struct gate {
  std::mutex mutex;
  std::condition_variable cv;
  bool open = false;
  std::atomic<bool> entered{false};
  void wait() {
    entered = true;
    std::unique_lock<std::mutex> lock(mutex);
    cv.wait(lock, [this]() { return open; });
  }
  void release() {
    {
      const std::lock_guard<std::mutex> lock(mutex);
      open = true;
    }
    cv.notify_all();
  }
};

// Declared after the slot, so it opens the gate before the slot's destructor
// joins: a failed ASSERT then fails the test rather than hanging it on a read
// nobody releases.
struct release_on_exit {
  gate &g;
  ~release_on_exit() { g.release(); }
};

}  // namespace

TEST(MssqlMetricsSlot, AReloadDoesNotWaitForAReadInFlight) {
  recorder r;
  recorder r2;
  gate g;
  mssql_metrics_slot slot;
  const release_on_exit release{g};
  slot.replace(make_refresher(r, [&](counters_info &, std::string &) {
    ++r.walks;
    g.wait();
    return true;
  }));
  bool may_start = false;
  std::shared_ptr<mssql_metrics_refresher> first = slot.current(may_start);
  ASSERT_TRUE(first);
  EXPECT_TRUE(may_start);
  first->ensure_started();
  ASSERT_TRUE(eventually([&]() { return g.entered.load(); }));

  // The reload: returns although the read never does on its own - the gate
  // is still closed, and the old refresher is retired with its thread running.
  slot.replace(make_refresher(r2, [&r2](counters_info &, std::string &) {
    ++r2.walks;
    return true;
  }));
  EXPECT_EQ(slot.retired(), 1u);
  EXPECT_TRUE(first->running());

  // The new refresher is installed but held back: one login at a time.
  const std::shared_ptr<mssql_metrics_refresher> second = slot.current(may_start);
  ASSERT_TRUE(second);
  EXPECT_NE(second, first);
  EXPECT_FALSE(may_start);

  // Stopped is final for the retired one, whatever a racing fetchMetrics does.
  first->ensure_started();
  g.release();
  ASSERT_TRUE(eventually([&]() { return !first->running(); }));
  EXPECT_EQ(slot.retired(), 0u);
  slot.current(may_start);
  EXPECT_TRUE(may_start);
  EXPECT_EQ(r.walks.load(), 1);
  EXPECT_FALSE(first->get().attempted) << "a read that ends after the stop is not recorded";

  second->ensure_started();
  ASSERT_TRUE(eventually([&]() { return r2.walks.load() == 1; }));
  slot.shutdown();
  EXPECT_FALSE(second->running());
  EXPECT_EQ(r.deaths.load() + r2.deaths.load(), 0);
}

TEST(MssqlMetricsSlot, TurningMetricsOffRetiresWithoutWaiting) {
  recorder r;
  gate g;
  mssql_metrics_slot slot;
  const release_on_exit release{g};
  slot.replace(make_refresher(r, [&](counters_info &, std::string &) {
    g.wait();
    return true;
  }));
  bool may_start = false;
  slot.current(may_start)->ensure_started();
  ASSERT_TRUE(eventually([&]() { return g.entered.load(); }));
  // Returns with the gate still closed: it did not wait for the read.
  slot.replace(nullptr);
  EXPECT_EQ(slot.retired(), 1u);
  EXPECT_FALSE(slot.current(may_start));
  EXPECT_FALSE(may_start);
  g.release();
  ASSERT_TRUE(eventually([&]() { return slot.retired() == 0; }));
}

TEST(MssqlMetricsSlot, AReadThatOutlastsTheHoldNoLongerKeepsTheNewRefresherBack) {
  recorder r;
  recorder r2;
  gate g;
  mssql_metrics_slot slot(std::chrono::milliseconds(50));
  const release_on_exit release{g};
  slot.replace(make_refresher(r, [&](counters_info &, std::string &) {
    g.wait();
    return true;
  }));
  bool may_start = false;
  slot.current(may_start)->ensure_started();
  ASSERT_TRUE(eventually([&]() { return g.entered.load(); }));
  slot.replace(make_refresher(r2, [&r2](counters_info &, std::string &) {
    ++r2.walks;
    return true;
  }));

  // The read never returns: after the hold the new refresher may start
  // beside it, and that is reported exactly once.
  int reports = 0;
  ASSERT_TRUE(eventually([&]() {
    bool gave_up = false;
    slot.current(may_start, &gave_up);
    if (gave_up) ++reports;
    return may_start;
  }));
  EXPECT_EQ(reports, 1);
  bool gave_up = true;
  const std::shared_ptr<mssql_metrics_refresher> second = slot.current(may_start, &gave_up);
  EXPECT_TRUE(may_start);
  EXPECT_FALSE(gave_up) << "reported once, not on every metrics interval";
  EXPECT_EQ(slot.retired(), 1u) << "the stuck one is still joined at shutdown";
  ASSERT_TRUE(second);
  second->ensure_started();
  ASSERT_TRUE(eventually([&]() { return r2.walks.load() == 1; }));

  g.release();
  ASSERT_TRUE(eventually([&]() { return slot.retired() == 0; }));
  slot.shutdown();
  EXPECT_EQ(r.deaths.load() + r2.deaths.load(), 0);
}

TEST(MssqlMetricsSlot, ARefresherThatNeverStartedIsDroppedAtOnce) {
  recorder r;
  mssql_metrics_slot slot;
  slot.replace(make_refresher(r, [](counters_info &, std::string &) { return true; }));
  slot.replace(make_refresher(r, [](counters_info &, std::string &) { return true; }));
  EXPECT_EQ(slot.retired(), 0u);
  bool may_start = false;
  EXPECT_TRUE(slot.current(may_start));
  EXPECT_TRUE(may_start);
}

TEST(MssqlMetricsSlot, ShutdownJoinsEveryThreadTheInstalledOneIncluded) {
  recorder r;
  gate g;
  std::atomic<int> reads_done{0};
  mssql_metrics_slot slot;
  const release_on_exit release{g};
  auto blocking = [&](counters_info &, std::string &) {
    g.wait();
    ++reads_done;
    return true;
  };
  slot.replace(make_refresher(r, blocking));
  bool may_start = false;
  const auto first = slot.current(may_start);
  first->ensure_started();
  ASSERT_TRUE(eventually([&]() { return g.entered.load(); }));
  slot.replace(make_refresher(r, [](counters_info &, std::string &) { return true; }));
  const auto second = slot.current(may_start);
  // The read in flight ends a little after shutdown has started waiting.
  std::thread releaser([&g]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    g.release();
  });
  slot.shutdown();
  EXPECT_EQ(reads_done.load(), 1) << "shutdown returned before the read it had to wait for";
  EXPECT_FALSE(first->running());
  EXPECT_FALSE(second->running());
  EXPECT_FALSE(slot.current(may_start));
  releaser.join();
}
