// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/thread/condition_variable.hpp>
#include <boost/thread/mutex.hpp>
#include <boost/thread/thread.hpp>
#include <map>
#include <memory>
#include <nscapi/nscapi_core_wrapper.hpp>
#include <set>
#include <string>
#include <threads/stop_signal.hpp>
#include <trend/trend_buffer.hpp>

#include "check_disk_io.hpp"
#include "used_history.hpp"

// Consecutive-failure tracker for a single collection.
//
// A collection is only given up on after `limit` failures in a row; a single
// failed fetch is not evidence that the data source is unavailable (WMI is
// routinely busy for a tick), so the collector keeps retrying until the
// failures persist. A limit of 0 or less never gives up. Any success resets
// the count, so intermittent errors never accumulate into a give-up.
class collector_failure_tracker {
  int limit_;
  int consecutive_;
  bool given_up_;

 public:
  explicit collector_failure_tracker(const int limit = 0) : limit_(limit), consecutive_(0), given_up_(false) {}

  bool given_up() const { return given_up_; }
  int consecutive() const { return consecutive_; }
  int limit() const { return limit_; }

  void succeeded() { consecutive_ = 0; }
  // Records a failure; returns true when this was the failure that gave up
  // (so the caller can log the transition exactly once).
  bool failed() {
    if (given_up_) return false;
    ++consecutive_;
    if (limit_ > 0 && consecutive_ >= limit_) {
      given_up_ = true;
      return true;
    }
    return false;
  }
};

class collector_thread {
 public:
  typedef std::map<std::string, trend::trend_buffer> trend_map;
  // Immutable snapshot handed to checks: shared, never copied per check.
  typedef std::shared_ptr<const trend_map> trend_snapshot;
  // The used_change_1h/24h values per volume, as of the last disk-free fetch.
  typedef std::shared_ptr<const used_history::change_map> change_snapshot;

 private:
  std::shared_ptr<boost::thread> thread_;
  // Portable stop signalling (replaces the Win32 event so the collector is
  // cross-platform): set the flag under the mutex and notify the CV; the
  // worker waits on the CV with a timeout equal to the collection interval.
  boost::mutex stop_mutex_;
  boost::condition_variable stop_cv_;
  bool stop_requested_;
  // The same stop request as a kernel primitive, for the fetches themselves:
  // the CV only wakes the wait between ticks, while a fetch that is blocked
  // inside a provider (the PerfDisk WMI classes stall for tens of seconds
  // while WmiApSrv restarts) needs something it can poll or wait on to let go
  // (#1504). Signalled in stop() before the CV, closed after the join.
  threads::stop_signal abort_signal_;
  int plugin_id_;
  nscapi::core_wrapper *core_;

  disk_io_check::disk_io_data disk_io_;
  disk_free_check::disk_free_data disk_free_;

  // Used-bytes history per drive (keyed like disk_free_: mountpoint on Unix,
  // "C:" on Windows), feeding check_drivesize's full_in/rate keywords. Fed
  // from the same fetch as disk_free_; the buffers subsample to trend_interval.
  boost::mutex trends_mutex_;
  trend_map trends_;
  // Copy-on-publish view of trends_, rebuilt once per collector tick.
  trend_snapshot snapshot_;
  // Storage keys written by save_trends(), so rows for drives that have since
  // aged out can be cleared instead of lingering in nsclient.db forever.
  std::set<std::string> saved_keys_;
  // Whether load_trends() read the stored history (an empty one counts).
  // False after a read that failed, which keeps save_trends() from writing
  // this run's short history over the one it could not see. Only touched on
  // the collector thread, like saved_keys_.
  bool trends_loaded_ = false;

  // Used bytes per volume over the last hour and day (see used_history.hpp),
  // fed from every disk-free fetch on a monotonic clock. Only the collector
  // thread touches the tracker; readers get the published change values.
  used_history::tracker used_history_;
  boost::mutex changes_mutex_;
  change_snapshot changes_;

 public:
  int collection_interval;
  std::string disable_;
  // Trend cadence/retention in seconds (settings `trend interval` /
  // `trend retention` under the disk alias); set before start().
  long long trend_interval;
  long long trend_retention;
  // How many consecutive failed fetches disable a collection for the rest of
  // the process lifetime (setting `max collection errors`; 0 = never give up).
  // A single failure is not evidence that the source is gone - WMI is
  // routinely busy for a tick - so the collector retries and only stops once
  // the failures persist. Success resets the count.
  int max_collection_errors;

  collector_thread(nscapi::core_wrapper *core, const int plugin_id)
      : stop_requested_(false),
        plugin_id_(plugin_id),
        core_(core),
        collection_interval(10),
        trend_interval(300),
        trend_retention(7 * 24 * 3600),
        max_collection_errors(10) {}

  // Join the collector before the mutexes and buffers it ticks against go.
  ~collector_thread() { stop(); }

  disk_io_check::disks_type get_disk_io();
  disk_free_check::drives_type get_disk_free();
  // May be null before the first collector tick has published anything.
  trend_snapshot get_drive_trends();
  // Null before the first disk-free fetch (and with disk_free disabled); a
  // volume without enough history has a key with unset values.
  change_snapshot get_used_changes();
  // Carry the used-space history over a settings reload, which replaces the
  // collector: copy it out of the stopped one and into the fresh one before
  // it starts. Only valid while the collector's thread is not running.
  used_history::tracker get_used_history() const { return used_history_; }
  void seed_used_history(const used_history::tracker &history);

  bool start();
  bool stop();

  static std::string to_string() { return "disk_collector"; }

 private:
  void thread_proc();
  // Whether stop() has been called; checked between the fetches of one tick
  // so a stop that lands in the disk I/O fetch does not start the disk free
  // one.
  bool stop_pending();
  void update_trends(long long now);
  // Feed the last disk-free fetch into used_history_ and republish changes_.
  void update_used_history();
  // Rebuild snapshot_ from trends_; must be called with trends_mutex_ held.
  void publish_trends();
  // Persistence via the core storage API (context "disk.trends", one key per
  // drive): loaded on start, saved hourly and on clean stop. The stored form
  // is downsampled to 30-minute granularity to keep nsclient.db small.
  void load_trends();
  void save_trends();
};
