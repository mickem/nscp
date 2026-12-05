// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "pve_metrics_refresher.hpp"

#include <boost/date_time/posix_time/posix_time_types.hpp>
#include <threads/guarded_thread.hpp>
#include <utility>

pve_metrics_refresher::pve_metrics_refresher(const std::chrono::seconds interval, walk_fn walk, log_fn thread_reporter, walk_log_fn log)
    : interval_(interval), walk_(std::move(walk)), thread_reporter_(std::move(thread_reporter)), log_(std::move(log)) {}

void pve_metrics_refresher::ensure_started() {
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
      "checkproxmox metrics",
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

void pve_metrics_refresher::stop() {
  std::shared_ptr<boost::thread> thread;
  {
    const boost::lock_guard<boost::mutex> lock(mutex_);
    stop_requested_ = true;
    thread.swap(thread_);
  }
  stop_cv_.notify_all();
  if (thread) thread->join();
}

bool pve_metrics_refresher::running() {
  const boost::lock_guard<boost::mutex> lock(mutex_);
  return thread_ && !exited_->load();
}

bool pve_metrics_refresher::should_stop() {
  const boost::lock_guard<boost::mutex> lock(mutex_);
  return stop_requested_;
}

pve_metrics_refresher::status pve_metrics_refresher::get() {
  const boost::lock_guard<boost::mutex> lock(mutex_);
  return status_;
}

void pve_metrics_refresher::thread_proc() {
  const std::function<bool()> stopping = [this]() { return this->should_stop(); };
  bool reported_failure = false;
  while (true) {
    auto next = std::make_shared<pve_metrics::snapshot>();
    std::string error;
    bool ok = false;
    try {
      ok = walk_(*next, error, stopping);
    } catch (const std::exception &e) {
      // Anything the walk did not turn into an error of its own: a failed
      // walk like any other, so the thread lives on to try again rather than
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
    // Once per outage, not once per interval.
    try {
      if (!ok && !reported_failure) {
        log_(true, "CheckProxmox: failed to read the Proxmox VE API for the metrics (retried every " + std::to_string(interval_.count()) + "s): " + error);
      } else if (ok && reported_failure) {
        log_(false, "CheckProxmox: the Proxmox VE API answers the metrics again");
      }
    } catch (...) {
      // A logger that fails costs a log line, not the thread.
    }
    reported_failure = !ok;

    boost::unique_lock<boost::mutex> lock(mutex_);
    const boost::posix_time::seconds wait(static_cast<long>(interval_.count()));
    if (stop_cv_.timed_wait(lock, wait, [this]() { return stop_requested_; })) return;
  }
}

pve_metrics::publication pve_metrics_refresher::publication_of(const status &s, const std::chrono::steady_clock::time_point now,
                                                               const std::chrono::seconds stale_after) {
  pve_metrics::publication out;
  if (!s.attempted) {
    // No walk has finished. Before the window that is just a start; past it
    // the first walk is stuck, which is a failure to report.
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
