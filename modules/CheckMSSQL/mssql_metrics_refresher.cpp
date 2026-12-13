// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "mssql_metrics_refresher.hpp"

#include <algorithm>
#include <boost/date_time/posix_time/posix_time_types.hpp>
#include <iterator>
#include <threads/guarded_thread.hpp>
#include <utility>

const std::chrono::seconds mssql_metrics_refresher::max_retry_wait(900);

mssql_metrics_refresher::mssql_metrics_refresher(const std::chrono::seconds interval, walk_fn walk, log_fn thread_reporter, walk_log_fn log)
    : interval_(interval), walk_(std::move(walk)), thread_reporter_(std::move(thread_reporter)), log_(std::move(log)) {}

void mssql_metrics_refresher::ensure_started() {
  const boost::lock_guard<boost::mutex> lock(mutex_);
  if (stop_requested_) return;
  const auto now = std::chrono::steady_clock::now();
  if (thread_) {
    if (!exited_->load()) return;
    // Died: the guard reported it. Once per interval at most.
    if (now - status_.started_at < interval_) return;
    thread_->join();  // its body has ended: only the guard's report is left
    thread_.reset();
    ++status_.restarts;
  }
  const log_fn reporter = thread_reporter_;
  const std::shared_ptr<std::atomic<bool>> exited = std::make_shared<std::atomic<bool>>(false);
  exited_ = exited;
  status_.started = true;
  status_.started_at = now;
  thread_ = threads::start_guarded_thread(
      "checkmssql metrics",
      [this, exited]() {
        // Marked on the way out, an exception included: the destructor runs
        // before the guard catches it.
        struct mark_exited {
          std::atomic<bool> &flag;
          ~mark_exited() { flag.store(true); }
        } mark{*exited};
        this->thread_proc();
      },
      [reporter](const std::string &message) { reporter(message); });
}

void mssql_metrics_refresher::request_stop() {
  {
    const boost::lock_guard<boost::mutex> lock(mutex_);
    stop_requested_ = true;
  }
  stop_cv_.notify_all();
}

void mssql_metrics_refresher::stop() {
  std::shared_ptr<boost::thread> thread;
  {
    const boost::lock_guard<boost::mutex> lock(mutex_);
    stop_requested_ = true;
    thread.swap(thread_);
  }
  stop_cv_.notify_all();
  if (thread) thread->join();
}

bool mssql_metrics_refresher::running() {
  const boost::lock_guard<boost::mutex> lock(mutex_);
  return thread_ && !exited_->load();
}

bool mssql_metrics_refresher::should_stop() {
  const boost::lock_guard<boost::mutex> lock(mutex_);
  return stop_requested_;
}

mssql_metrics_refresher::status mssql_metrics_refresher::get() {
  const boost::lock_guard<boost::mutex> lock(mutex_);
  return status_;
}

std::chrono::seconds mssql_metrics_refresher::retry_wait(const std::chrono::seconds interval, const int consecutive_failures) {
  const std::chrono::seconds cap = std::max(interval, max_retry_wait);
  std::chrono::seconds wait = interval;
  for (int i = 0; i < consecutive_failures && wait < cap; ++i) wait *= 2;
  return std::min(wait, cap);
}

void mssql_metrics_refresher::thread_proc() {
  int failures = 0;
  while (true) {
    auto next = std::make_shared<snapshot>();
    std::string error;
    bool ok = false;
    try {
      ok = walk_(*next, error);
    } catch (const std::exception &e) {
      // Anything the read did not turn into an error of its own: a failed
      // read like any other, so the thread lives on to try again rather than
      // let the guard end it for good.
      error = e.what();
    }
    if (should_stop()) return;
    {
      const boost::lock_guard<boost::mutex> lock(mutex_);
      status_.attempted = true;
      status_.last_ok = ok;
      ++status_.walks;
      if (ok) {
        status_.good = next;
        status_.good_at = std::chrono::steady_clock::now();
      }
    }
    // Once per outage, not once per read.
    try {
      if (!ok && failures == 0) {
        log_(true, "CheckMSSQL: failed to read the engine counters for the metrics (retried every " + std::to_string(interval_.count()) +
                       "s, then less often, up to every " + std::to_string(retry_wait(interval_, 1000).count()) +
                       "s; set `metrics = false` under [/settings/mssql] to stop): " + error);
      } else if (ok && failures > 0) {
        log_(false, "CheckMSSQL: SQL Server answers the metrics again");
      }
    } catch (...) {
      // A logger that fails costs a log line, not the thread.
    }
    failures = ok ? 0 : std::min(failures + 1, 1000);

    boost::unique_lock<boost::mutex> lock(mutex_);
    const boost::posix_time::seconds wait(static_cast<long>(retry_wait(interval_, failures).count()));
    if (stop_cv_.timed_wait(lock, wait, [this]() { return stop_requested_; })) return;
  }
}

mssql_metrics::publication mssql_metrics_refresher::publication_of(const status &s, const std::chrono::steady_clock::time_point now,
                                                                   const std::chrono::seconds stale_after) {
  mssql_metrics::publication out;
  if (!s.attempted) {
    // No read has finished. Before the window that is just a start; past it
    // the first read is stuck, which is a failure to report.
    out.silent = !s.started || now - s.started_at <= stale_after;
    return out;
  }
  if (!s.good) return out;
  const long long age = static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(now - s.good_at).count());
  out.last_success_age = age < 0 ? 0 : age;
  const bool fresh = out.last_success_age <= static_cast<long long>(stale_after.count());
  if (fresh) out.data = s.good.get();
  out.up = s.last_ok && fresh;
  return out;
}

void mssql_metrics_slot::reap(std::vector<std::shared_ptr<mssql_metrics_refresher>> &done) {
  const auto ended = std::stable_partition(retired_.begin(), retired_.end(), [](const retiree &r) { return r.refresher->running(); });
  for (auto it = ended; it != retired_.end(); ++it) done.push_back(std::move(it->refresher));
  retired_.erase(ended, retired_.end());
}

void mssql_metrics_slot::replace(std::shared_ptr<mssql_metrics_refresher> next) {
  // Destroyed after the lock is released: a refresher's destructor joins its
  // (already ended) thread.
  std::vector<std::shared_ptr<mssql_metrics_refresher>> done;
  std::shared_ptr<mssql_metrics_refresher> old;
  {
    const boost::lock_guard<boost::mutex> lock(mutex_);
    old.swap(current_);
    current_ = std::move(next);
    reap(done);
    if (old) {
      old->request_stop();
      if (old->running())
        retired_.push_back(retiree{old, std::chrono::steady_clock::now()});
      else
        done.push_back(old);
    }
  }
}

std::shared_ptr<mssql_metrics_refresher> mssql_metrics_slot::current(bool &may_start, bool *gave_up) {
  std::vector<std::shared_ptr<mssql_metrics_refresher>> done;
  const boost::lock_guard<boost::mutex> lock(mutex_);
  reap(done);
  may_start = true;
  if (gave_up != nullptr) *gave_up = false;
  const auto now = std::chrono::steady_clock::now();
  for (retiree &r : retired_) {
    if (now - r.since < max_hold_) {
      may_start = false;
    } else if (!r.given_up) {
      r.given_up = true;
      if (gave_up != nullptr) *gave_up = true;
    }
  }
  return current_;
}

std::size_t mssql_metrics_slot::retired() {
  std::vector<std::shared_ptr<mssql_metrics_refresher>> done;
  const boost::lock_guard<boost::mutex> lock(mutex_);
  reap(done);
  return retired_.size();
}

void mssql_metrics_slot::shutdown() {
  std::vector<std::shared_ptr<mssql_metrics_refresher>> all;
  {
    const boost::lock_guard<boost::mutex> lock(mutex_);
    for (retiree &r : retired_) all.push_back(std::move(r.refresher));
    retired_.clear();
    if (current_) all.push_back(std::move(current_));
    current_.reset();
  }
  for (const auto &r : all) r->request_stop();
  for (const auto &r : all) r->stop();
}
