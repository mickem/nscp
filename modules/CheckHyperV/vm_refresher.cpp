// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "vm_refresher.hpp"

#include <boost/date_time/posix_time/posix_time_types.hpp>
#include <nscapi/macros.hpp>
#include <string>
#include <threads/guarded_thread.hpp>

void vm_refresher::set_enabled(const bool enabled) {
  {
    const boost::lock_guard<boost::mutex> lock(mutex_);
    enabled_ = enabled;
    if (enabled) return;
  }
  // Disabled under the lock first, so no ensure_started() can start a thread
  // once stop() has taken the running one away.
  stop();
}

void vm_refresher::ensure_started(const long long counted_vms) {
  const boost::lock_guard<boost::mutex> lock(mutex_);
  if (!enabled_) return;
  counted_vms_ = counted_vms;
  if (thread_) return;
  stop_requested_ = false;
  // A walk that cannot be aborted cannot be joined either, so without the
  // primitive no thread is started (see threads::stop_signal); the next
  // interval tries again.
  std::string error;
  if (!abort_signal_.create(error)) {
    NSC_LOG_ERROR("Failed to create the Hyper-V refresh abort signal, the virtual machines are not refreshed: " + error);
    return;
  }
  thread_ = threads::start_guarded_thread("checkhyperv vm refresh", [this]() { this->thread_proc(); }, NSC_THREAD_REPORTER);
}

void vm_refresher::stop() {
  std::shared_ptr<boost::thread> thread;
  {
    const boost::lock_guard<boost::mutex> lock(mutex_);
    stop_requested_ = true;
    // The walk in flight watches abort_signal_, the wait between walks the CV.
    abort_signal_.signal();
    thread.swap(thread_);
  }
  stop_cv_.notify_all();
  if (thread) thread->join();
  // After the join, so a stop/start cycle gets a fresh, unsignalled primitive
  // and the stopped thread's snapshot is not published; unless a start that
  // raced this stop owns both by now.
  const boost::lock_guard<boost::mutex> lock(mutex_);
  if (!thread_) {
    abort_signal_.close();
    snapshot_.reset();
  }
}

std::shared_ptr<const vm_refresher::snapshot> vm_refresher::get() {
  const boost::lock_guard<boost::mutex> lock(mutex_);
  return snapshot_;
}

bool vm_refresher::running() {
  const boost::lock_guard<boost::mutex> lock(mutex_);
  return static_cast<bool>(thread_);
}

void vm_refresher::thread_proc() {
  while (true) {
    try {
      refresh();
    } catch (const threads::stop_requested &) {
      return;  // stop() aborted the walk
    } catch (const std::exception &e) {
      // Anything the walk did not turn into an unusable snapshot itself: log
      // it and try again next interval rather than let the guard end the
      // thread for good.
      NSC_LOG_ERROR("Failed to refresh Hyper-V virtual machines: " + std::string(e.what()));
    }
    boost::unique_lock<boost::mutex> lock(mutex_);
    const boost::posix_time::seconds wait(static_cast<long>(interval_.count()));
    if (stop_cv_.timed_wait(lock, wait, [this]() { return stop_requested_; })) return;
  }
}

void vm_refresher::refresh() {
  long long counted = -1;
  {
    const boost::lock_guard<boost::mutex> lock(mutex_);
    counted = counted_vms_;
  }
  auto next = std::make_shared<snapshot>(walk_(counted, abort_signal_));
  const boost::lock_guard<boost::mutex> lock(mutex_);
  snapshot_ = next;
}
