// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <atomic>
#include <boost/thread/condition_variable.hpp>
#include <boost/thread/mutex.hpp>
#include <boost/thread/thread.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mssql_metrics.hpp"

// The thread that reads the engine counters for the metrics.
//
// fetchMetrics runs on the core's one metrics thread, shared by every module,
// and a read is a login and a query against a server that may be down: up to
// the login timeout plus the query timeout. So the read runs here, once per
// `metrics interval`, and fetchMetrics only takes the last result, which
// costs a lock and a shared_ptr copy. The same shape as CheckProxmox's
// pve_metrics_refresher.
//
// Created by loadModuleEx only while `metrics` is on (off by default, like
// CheckProxmox's and CheckHyperV's walks), and started by the first
// fetchMetrics after it - the core calls fetchMetrics on every metrics
// interval whether or not anything reads the result, so the setting, not the
// call, is what decides whether the server is logged in to. A server that
// cannot be read is retried ever less often (retry_wait): every failed login
// is a line in SQL Server's error log.
//
// Stopping is final: a settings reload replaces the refresher with a new one
// (new interval, new connection) and retires the old (mssql_metrics_slot
// below), so nothing a reload races with can restart a refresher that is on
// its way out.
class mssql_metrics_refresher {
 public:
  typedef check_mssql_counters_command::counters_info snapshot;
  // Read the counters into `out`; false with `error` set on failure. Always
  // called from the refresher's one thread.
  typedef std::function<bool(snapshot &out, std::string &error)> walk_fn;
  // Logs a line: how a thread's death, a read failing (once, not every
  // interval; `problem` true) and the server answering again are reported.
  typedef std::function<void(const std::string &)> log_fn;
  typedef std::function<void(bool problem, const std::string &)> walk_log_fn;

  // What the reads have produced so far.
  struct status {
    // The last read that succeeded, and when; null before one has.
    std::shared_ptr<const snapshot> good;
    std::chrono::steady_clock::time_point good_at;
    // Whether any read has finished, and whether the latest one succeeded.
    bool attempted = false;
    bool last_ok = false;
    long long walks = 0;
    // When the thread was (last) started. A first read that never finishes
    // is measured from here.
    std::chrono::steady_clock::time_point started_at;
    bool started = false;
    // Threads started after one died (see ensure_started).
    long long restarts = 0;
  };

  // `thread_reporter` is handed a thread's death (NSC_THREAD_REPORTER in the
  // module), `log` the reads' failures and recoveries.
  mssql_metrics_refresher(std::chrono::seconds interval, walk_fn walk, log_fn thread_reporter, walk_log_fn log);
  ~mssql_metrics_refresher() { stop(); }
  mssql_metrics_refresher(const mssql_metrics_refresher &) = delete;
  mssql_metrics_refresher &operator=(const mssql_metrics_refresher &) = delete;

  // Start the thread unless it runs, or this refresher was stopped. Cheap
  // enough to call on every metrics interval. A thread that ended without
  // being stopped died (the guard has reported it): it is started again, at
  // most once per interval, so a body that dies at once cannot spin.
  void ensure_started();
  // Ask the thread to end, and return at once; final. The wait between
  // reads ends at once; a read in flight is not interrupted, and the thread
  // ends when it returns. running() turns false then.
  void request_stop();
  // request_stop() and join. A read in flight is not interrupted, so this
  // can take as long as one read: never call it on a thread that must not
  // wait (a settings reload) - retire the refresher into an
  // mssql_metrics_slot instead.
  void stop();
  bool running();

  status get();
  std::chrono::seconds interval() const { return interval_; }

  // How long to wait before the next read after `consecutive_failures`
  // failed ones: the interval while reads succeed, then doubled per failure
  // up to max_retry_wait (or the interval, when that is longer).
  static std::chrono::seconds retry_wait(std::chrono::seconds interval, int consecutive_failures);
  static const std::chrono::seconds max_retry_wait;

  // What fetchMetrics publishes at `now` from `s`: the values of the last
  // good read while it is at most `stale_after` old, and `up` and the age
  // once a read has finished. `up` is 1 only while the latest read succeeded
  // AND that is at most `stale_after` ago: a read that hangs or a thread
  // that died stops producing reads without producing a failure, and `up`
  // must not stand at 1 through that. For the same reason a first read that
  // has not finished `stale_after` after the thread started publishes `up`
  // 0. Otherwise, before any read has finished, `silent` is set and nothing
  // is published.
  // The result's `data` points into `s.good` and owns nothing: `s` must
  // outlive every use of it, so never pass a temporary.
  static mssql_metrics::publication publication_of(const status &s, std::chrono::steady_clock::time_point now, std::chrono::seconds stale_after);

 private:
  void thread_proc();
  bool should_stop();

  const std::chrono::seconds interval_;
  const walk_fn walk_;
  const log_fn thread_reporter_;
  const walk_log_fn log_;
  boost::mutex mutex_;  // guards everything below
  boost::condition_variable stop_cv_;
  std::shared_ptr<boost::thread> thread_;
  bool stop_requested_ = false;
  status status_;
  // Set by the thread's body as it ends, whichever way: an end that was not
  // asked for (stop_requested_ false) is a death.
  std::shared_ptr<std::atomic<bool>> exited_;
};

// The module's refresher across reloads.
//
// A reload must not wait for a read in flight: the read is a login and a
// query against a server that may not answer, and the reload runs on the
// thread that applies settings (and, at shutdown, the service stop). So a
// reload replaces the refresher and retires the old one - asked to stop, not
// joined - and the old one is dropped once its thread has ended, by the next
// current() or replace(). Only shutdown() joins, because after it the module's
// code may be unloaded; it asks every thread to stop before joining any, so
// it waits for the slowest read, not for the sum of them.
//
// While a retired refresher's read is still running, current() says the new
// one may not start yet, so two refreshers do not log in at once - for at
// most `max_hold`. A read is bounded by its ODBC timeouts, but those are the
// driver's to honour; one that outlasts `max_hold` is given up on (reported
// once through current()) and the new refresher starts beside it, rather
// than the metrics staying silent for as long as it hangs.
class mssql_metrics_slot {
 public:
  // Longer than a read can take when the driver honours its timeouts.
  explicit mssql_metrics_slot(const std::chrono::milliseconds max_hold = std::chrono::seconds(60)) : max_hold_(max_hold) {}
  ~mssql_metrics_slot() { shutdown(); }
  mssql_metrics_slot(const mssql_metrics_slot &) = delete;
  mssql_metrics_slot &operator=(const mssql_metrics_slot &) = delete;

  // Install `next` (null: none) and retire the one it replaces. Never waits.
  void replace(std::shared_ptr<mssql_metrics_refresher> next);
  // The installed refresher (null when none). `may_start` is false while a
  // retired refresher's thread is still running and was retired less than
  // max_hold() ago. `gave_up`, when given, is set the one time a retired
  // refresher is found still running past that: something to log.
  std::shared_ptr<mssql_metrics_refresher> current(bool &may_start, bool *gave_up = nullptr);
  std::chrono::milliseconds max_hold() const { return max_hold_; }
  // Stop and join everything, the installed refresher included.
  void shutdown();
  // Retired refreshers whose thread has not been seen to end yet.
  std::size_t retired();

 private:
  // Moves the retired refreshers whose thread has ended into `done`, to be
  // destroyed outside the lock. Called with mutex_ held.
  void reap(std::vector<std::shared_ptr<mssql_metrics_refresher>> &done);

  struct retiree {
    std::shared_ptr<mssql_metrics_refresher> refresher;
    std::chrono::steady_clock::time_point since;
    bool given_up = false;
  };

  const std::chrono::milliseconds max_hold_;
  boost::mutex mutex_;  // guards everything below
  std::shared_ptr<mssql_metrics_refresher> current_;
  std::vector<retiree> retired_;
};
