// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/thread/condition_variable.hpp>
#include <boost/thread/mutex.hpp>
#include <boost/thread/thread.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <threads/stop_signal.hpp>
#include <vector>

#include "check_hyperv_internal.hpp"

// The virtual machines the metrics publish, read on a thread of their own.
//
// fetchMetrics runs on the core's one metrics thread, shared by every module,
// and the VM walk is seven WMI queries that grow with every VM and checkpoint
// and can stall for as long as the Hyper-V management provider takes to
// start - the reason the startup facts round stays off the namespace too.
// So the walk runs here, once per interval, and fetchMetrics only takes the
// last snapshot, which costs a lock and a shared_ptr copy.
//
// The walk is opt-in (`vm metrics` in [/settings/hyperv], off by default).
// The core calls fetchMetrics every metrics interval whether or not anything
// reads the result, so "started by the first fetchMetrics" alone would mean
// every loaded module walks the namespace once a minute forever. While the
// refresher is disabled ensure_started() starts nothing; set_enabled(false)
// stops a running thread and drops its snapshot. Both take the same lock as
// ensure_started(), so a reload that turns it off cannot race the metrics
// thread into starting it again.
//
// The walk itself is passed in, which keeps this class free of WMI: the unit
// test drives the thread with a fake walk on every platform.
class vm_refresher {
 public:
  struct snapshot {
    std::vector<check_hyperv::check_hyperv_internal::vm_record> vms;
    // False when the walk failed (no role, a stopped service) or the list
    // cannot be vouched for (VMs hidden from this account): publish no
    // per-VM metrics and no vms.total rather than a 0 that is not true.
    bool usable = false;
  };

  // One walk: what the host's health summary counters count (-1 when
  // unknown) in, the snapshot out. It runs on the refresher's thread and
  // watches `stop`, throwing a threads::stop_requested when it fires; any
  // other exception is logged and the walk is retried next interval.
  using walk_function = std::function<snapshot(long long counted_vms, const threads::stop_signal &stop)>;

  vm_refresher(std::chrono::seconds interval, walk_function walk) : interval_(interval), walk_(std::move(walk)) {}
  ~vm_refresher() { stop(); }
  vm_refresher(const vm_refresher &) = delete;
  vm_refresher &operator=(const vm_refresher &) = delete;

  // Whether ensure_started() may start the thread. Off disables it and stops
  // a running thread (joining it) and drops the last snapshot, so nothing
  // stale is published; on does not start anything by itself. Idempotent:
  // called on every load, a settings reload included.
  void set_enabled(bool enabled);

  // Start the thread unless it is running or the refresher is disabled, and
  // hand it what the host's health summary counters count right now
  // (counted_vms; -1 when unknown): the walk uses it to vouch for an empty
  // list instead of reading PDH itself. Cheap to call on every interval.
  // Without a stop signal no thread is started (see threads::stop_signal),
  // and the next call tries again.
  void ensure_started(long long counted_vms);
  // Stop and join. The walk in flight is aborted between rows; one blocked
  // connecting to the namespace is not, and holds the join until it returns.
  void stop();

  // The last walk's result, or null before the first one has finished and
  // while disabled.
  std::shared_ptr<const snapshot> get();
  // Whether the thread is running (started and not stopped).
  bool running();

 private:
  void thread_proc();
  void refresh();

  const std::chrono::seconds interval_;
  const walk_function walk_;
  std::shared_ptr<boost::thread> thread_;
  boost::mutex mutex_;  // guards enabled_, thread_, stop_requested_, counted_vms_ and snapshot_
  boost::condition_variable stop_cv_;
  bool enabled_ = false;
  bool stop_requested_ = false;
  long long counted_vms_ = -1;
  threads::stop_signal abort_signal_;
  std::shared_ptr<const snapshot> snapshot_;
};
