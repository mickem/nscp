// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/thread/condition_variable.hpp>
#include <boost/thread/mutex.hpp>
#include <atomic>
#include <boost/thread/thread.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <string>

#include "pve_metrics.hpp"

// The thread that walks the Proxmox VE API for the metrics.
//
// fetchMetrics runs on the core's one metrics thread, shared by every module,
// and a walk is five HTTPS requests to a server that may be down - each one
// up to `timeout` per network step, per url tried. So the walk runs here,
// once per `metrics interval`, and fetchMetrics only takes the last result,
// which costs a lock and a shared_ptr copy.
//
// Created by loadModuleEx only while `metrics` is on, and started by the
// first fetchMetrics after it - the core calls fetchMetrics on every metrics
// interval whether or not anything reads the result, so the setting, not
// the call, is what decides whether the API is polled. stop() is final: a
// settings reload replaces the refresher with a new one (new interval, new
// urls) and stops the old, so nothing a reload races with can restart a
// refresher that is on its way out.
class pve_metrics_refresher {
 public:
  // Walk the API into `out`; false with `error` set on failure. `stopping`
  // turns true when stop() is called: a walk checks it between requests and
  // gives up (see the stop worst case on stop()).
  typedef std::function<bool(pve_metrics::snapshot &out, std::string &error, const std::function<bool()> &stopping)> walk_fn;
  // Logs a line: how a thread's death, a walk failing (once, not every
  // interval; `problem` true) and the API answering again are reported.
  typedef std::function<void(const std::string &)> log_fn;
  typedef std::function<void(bool problem, const std::string &)> walk_log_fn;

  // What the walks have produced so far.
  struct status {
    // The last walk that succeeded, and when; null before one has.
    std::shared_ptr<const pve_metrics::snapshot> good;
    std::chrono::steady_clock::time_point good_at;
    // Whether any walk has finished, and whether the latest one succeeded.
    bool attempted = false;
    bool last_ok = false;
    long long walks = 0;
    // When the thread was (last) started; the epoch before it ever was. A
    // first walk that never finishes is measured from here.
    std::chrono::steady_clock::time_point started_at;
    bool started = false;
    // Threads started after one died (see ensure_started).
    long long restarts = 0;
  };

  // `thread_reporter` is handed a thread's death (NSC_THREAD_REPORTER in the
  // module), `log` the walk's failures and recoveries.
  pve_metrics_refresher(std::chrono::seconds interval, walk_fn walk, log_fn thread_reporter, walk_log_fn log);
  ~pve_metrics_refresher() { stop(); }
  pve_metrics_refresher(const pve_metrics_refresher &) = delete;
  pve_metrics_refresher &operator=(const pve_metrics_refresher &) = delete;

  // Start the thread unless it runs, or this refresher was stopped. Cheap
  // enough to call on every metrics interval. A thread that ended without
  // being stopped died (the guard has reported it): it is started again, at
  // most once per interval, so a body that dies at once cannot spin.
  void ensure_started();
  // Stop and join; final. The wait between walks ends at once. A walk in
  // flight stops before its next request (and before failing over to the
  // next url), so the worst case is the one request in progress: up to
  // `timeout` for each of its network steps - the TCP connect, the TLS
  // handshake, each read - against the one url it is trying, 30s or so with
  // the default 10. Name resolution is the one step the HTTP client does not
  // bound: a resolver that hangs holds the stop as long as it hangs.
  void stop();
  bool running();

  status get();
  std::chrono::seconds interval() const { return interval_; }

  // What fetchMetrics publishes at `now` from `s`: the values of the last
  // good walk while it is at most `stale_after` old, and `up` and the age
  // once a walk has finished. `up` is 1 only while the latest walk succeeded
  // AND that is at most `stale_after` ago: a walk that hangs (name
  // resolution has no deadline) or a thread that died stops producing walks
  // without producing a failure, and `up` must not stand at 1 through that.
  // For the same reason a first walk that has not finished `stale_after`
  // after the thread started publishes `up` 0. Otherwise, before any walk
  // has finished, `silent` is set and nothing is published.
  // The result's `data` points into `s.good` and owns nothing: `s` must
  // outlive every use of it, so never pass a temporary.
  static pve_metrics::publication publication_of(const status &s, std::chrono::steady_clock::time_point now, std::chrono::seconds stale_after);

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
