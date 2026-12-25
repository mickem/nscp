// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "collector_thread.hpp"

#include <chrono>
#include <ctime>
#include <functional>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nsclient/nsclient_exception.hpp>
#include <str/utf8.hpp>
#include <str/xtos.hpp>
#include <string>
#include <threads/guarded_thread.hpp>
#include <vector>

namespace {
// Granularity of the persisted form: coarse enough to keep nsclient.db small,
// fine enough that a long-window trend survives a restart usefully. The
// in-memory 5-minute resolution rebuilds within the hour after a restart.
const long long trend_save_granularity = 30 * 60;
const long long trend_save_interval = 3600;
}  // namespace

disk_io_check::disks_type collector_thread::get_disk_io() { return disk_io_.get(); }

disk_free_check::drives_type collector_thread::get_disk_free() { return disk_free_.get(); }

collector_thread::trend_snapshot collector_thread::get_drive_trends() {
  const boost::lock_guard<boost::mutex> lock(trends_mutex_);
  return snapshot_;
}

collector_thread::change_snapshot collector_thread::get_used_changes() {
  const boost::lock_guard<boost::mutex> lock(changes_mutex_);
  return changes_;
}

void collector_thread::seed_used_history(const used_history::tracker &history) {
  used_history_ = history;
  const change_snapshot seeded = std::make_shared<const used_history::change_map>(used_history_.get());
  const boost::lock_guard<boost::mutex> lock(changes_mutex_);
  changes_ = seeded;
}

void collector_thread::update_used_history() {
  // Spaced on the monotonic clock: the wall clock steps (NTP, a VM's time
  // sync), and the windows are about elapsed time, not dates.
  const long long now = static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
  std::vector<used_history::reading> readings;
  try {
    for (const disk_free_check::disk_free &d : disk_free_.get()) readings.push_back(used_history::reading{d.name, d.total - d.free, d.total});
  } catch (const std::exception &e) {
    // The sample just stored could not be read back: skip the tick, as a
    // failed fetch does, rather than read every volume as gone.
    NSC_LOG_ERROR("Failed to read disk free data for the used-space history: " + utf8::utf8_from_native(e.what()));
    return;
  }
  used_history_.update(now, readings);
  const change_snapshot fresh = std::make_shared<const used_history::change_map>(used_history_.get());
  const boost::lock_guard<boost::mutex> lock(changes_mutex_);
  changes_ = fresh;
}

bool collector_thread::start() {
  {
    const boost::lock_guard<boost::mutex> lock(stop_mutex_);
    stop_requested_ = false;
  }
  // Without the abort primitive the collector still works, its fetches are
  // just not interruptible (fetch() gets a null signal), so this is a
  // warning rather than a refusal to start.
  std::string error;
  if (!abort_signal_.create(error)) {
    NSC_LOG_ERROR("Failed to create the disk collector abort signal, a stalled fetch will delay shutdown: " + error);
  }
  thread_ = threads::start_guarded_thread("checkdisk collector", [this]() { this->thread_proc(); }, NSC_THREAD_REPORTER);
  return true;
}

bool collector_thread::stop() {
  {
    const boost::lock_guard<boost::mutex> lock(stop_mutex_);
    stop_requested_ = true;
  }
  // Order matters: the fetch in flight watches abort_signal_, the wait
  // between ticks watches the CV. Signal both before joining.
  abort_signal_.signal();
  stop_cv_.notify_all();
  if (thread_) {
    thread_->join();
    thread_.reset();
  }
  // After the join so a stop/start cycle gets a fresh, unsignalled primitive.
  abort_signal_.close();
  return true;
}

bool collector_thread::stop_pending() {
  const boost::lock_guard<boost::mutex> lock(stop_mutex_);
  return stop_requested_;
}

void collector_thread::update_trends(const long long now) {
  const disk_free_check::drives_type drives = disk_free_.get();
  const boost::lock_guard<boost::mutex> lock(trends_mutex_);
  for (const disk_free_check::disk_free &d : drives) {
    // A drive that momentarily reports no size at all is not a resize: taking
    // it at face value would flip the trend context to 0, discard the whole
    // history, and flip back on the next tick.
    if (d.total <= 0) continue;
    trend_map::iterator it = trends_.find(d.name);
    if (it == trends_.end()) it = trends_.insert(trend_map::value_type(d.name, trend::trend_buffer(trend_interval, trend_retention))).first;
    // Track used bytes; the total is the reset context (a resize invalidates
    // the history).
    it->second.append(now, d.total - d.free, d.total);
  }
  // Drives that have come and gone age out with their samples.
  for (trend_map::iterator it = trends_.begin(); it != trends_.end();) {
    if (it->second.empty() || it->second.newest_ts() < now - trend_retention)
      it = trends_.erase(it);
    else
      ++it;
  }
  publish_trends();
}

// Republish the immutable snapshot handed to checks. Rebuilt once per
// collector tick rather than copied per check: at a 5-minute cadence and 7-day
// retention one drive carries ~2000 samples, and a busy poller would otherwise
// deep-copy every drive's history (under the collector's lock) on every single
// check_drivesize invocation.
void collector_thread::publish_trends() { snapshot_ = std::make_shared<const trend_map>(trends_); }

void collector_thread::load_trends() {
  try {
    nscapi::core_helper core(core_, plugin_id_);
    const long long now = static_cast<long long>(std::time(nullptr));
    trend_map loaded;
    nscapi::core_helper::storage_map stored;
    if (!core.read_storage("disk.trends", stored)) {
      // Not the same as nothing stored. This run starts without history, and
      // must not write what it gathers over the history it could not read:
      // save_trends() leaves the stored rows alone until a load has worked.
      NSC_LOG_ERROR("Failed to load drive trends: the stored history could not be read, and is left as it is. Trends start empty for this run.");
      return;
    }
    trends_loaded_ = true;
    for (const nscapi::core_helper::storage_map::value_type &e : stored) {
      // Remember every key we saw, including the ones that decode to nothing:
      // save_trends() clears the rows that no longer back a live drive.
      saved_keys_.insert(e.first);
      trend::trend_buffer buf = trend::trend_buffer::decode(e.second, trend_interval, trend_retention, now);
      if (!buf.empty()) loaded[e.first] = buf;
    }
    if (loaded.empty()) return;
    const boost::lock_guard<boost::mutex> lock(trends_mutex_);
    trends_.swap(loaded);
    publish_trends();
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("Failed to load drive trends: " + std::string(e.what()));
  } catch (...) {
    NSC_LOG_ERROR("Failed to load drive trends");
  }
}

void collector_thread::save_trends() {
  try {
    // A history that could not be read is still in the store: replacing it
    // with the few samples of this run would lose it (see load_trends()).
    if (!trends_loaded_) return;
    const trend_snapshot snapshot = get_drive_trends();
    if (!snapshot) return;
    nscapi::core_helper core(core_, plugin_id_);
    for (const trend_map::value_type &v : *snapshot) {
      if (v.second.empty()) continue;
      core.put_storage("disk.trends", v.first, v.second.encode(trend_save_granularity), false, false);
      saved_keys_.insert(v.first);
    }
    // Drives that have aged out of memory keep their stored row forever
    // otherwise: on a host with churning mounts (containers, removable media)
    // nsclient.db would grow without bound. An empty value decodes to an empty
    // buffer, which load_trends() drops.
    for (std::set<std::string>::iterator it = saved_keys_.begin(); it != saved_keys_.end();) {
      if (snapshot->find(*it) != snapshot->end()) {
        ++it;
        continue;
      }
      core.put_storage("disk.trends", *it, "", false, false);
      it = saved_keys_.erase(it);
    }
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("Failed to save drive trends: " + std::string(e.what()));
  } catch (...) {
    NSC_LOG_ERROR("Failed to save drive trends");
  }
}

void collector_thread::thread_proc() {
  bool disable_disk_io = disable_.find("disk_io") != std::string::npos;
  if (disable_disk_io) {
    NSC_LOG_MESSAGE("WARNING: disk I/O checking is disabled");
  } else if (!disk_io_check::unavailable_reason().empty()) {
    // A platform without a reader is not a failing source: there is nothing
    // to retry and nothing to log on every tick.
    NSC_DEBUG_MSG("Not collecting disk I/O: " + disk_io_check::unavailable_reason());
    disable_disk_io = true;
  }
  bool disable_disk_free = disable_.find("disk_free") != std::string::npos;
  if (disable_disk_free) {
    NSC_LOG_MESSAGE("WARNING: disk free checking is disabled");
  }
  // Trends ride on the disk_free fetch, so disabling that disables them too.
  bool disable_trend = disable_disk_free || disable_.find("trend") != std::string::npos;
  if (disable_trend && !disable_disk_free) {
    NSC_LOG_MESSAGE("WARNING: disk trend tracking is disabled");
  }

  if (!disable_trend) load_trends();

  // A failed fetch is retried on the next tick; only a run of consecutive
  // failures gives up on a collection (see collector_failure_tracker). The
  // fetchers keep their own permanent-disable paths for sources that answer
  // "this query is not supported here" (WBEM_E_INVALID_QUERY / _NOT_FOUND),
  // which is a different thing from a source that failed to answer.
  collector_failure_tracker io_failures(max_collection_errors);
  collector_failure_tracker free_failures(max_collection_errors);

  // Runs one fetch, logging the error and updating the tracker. `fetch` returns
  // false for "could not collect at all"; exceptions count the same, except
  // when `collected_anyway` says the source stored data before raising the
  // error - a partial failure degrades one part of the data, not the
  // collection, and must not count towards giving up on it.
  const auto run_fetch = [](collector_failure_tracker &failures, const char *what, const std::function<bool()> &fetch,
                            const std::function<bool()> &collected_anyway) -> bool {
    bool fetched = false;
    try {
      fetched = fetch();
      if (!fetched) NSC_LOG_ERROR(std::string("Failed to get ") + what + ": no data returned");
    } catch (const threads::stop_requested &) {
      // The collector is stopping and the fetch let go of its source. The
      // previous sample stays published and the failure tracker is left
      // alone: a shutdown is not evidence that the source is broken.
      NSC_DEBUG_MSG(std::string("Aborted collecting ") + what + ": collector is stopping");
      return false;
    } catch (const nsclient::nsclient_exception &e) {
      NSC_LOG_ERROR(std::string("Failed to get ") + what + ": " + e.reason());
      fetched = collected_anyway && collected_anyway();
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Failed to get ") + what + ": " + e.what());
      fetched = collected_anyway && collected_anyway();
    } catch (...) {
      NSC_LOG_ERROR(std::string("Failed to get ") + what);
      fetched = collected_anyway && collected_anyway();
    }
    if (fetched) {
      failures.succeeded();
    } else if (failures.failed()) {
      NSC_LOG_ERROR(std::string("Giving up on ") + what + " after " + str::xtos(failures.consecutive()) +
                    " consecutive failures, it will not be collected again until NSClient++ is restarted (see the 'max collection errors' setting)");
    }
    return fetched;
  };

  const std::function<bool()> fetch_disk_io = [this]() { return disk_io_.fetch(abort_signal_.valid() ? &abort_signal_ : nullptr); };
  // The Windows fetch stores the rates before raising a latency error, so the
  // rates keep flowing and only latency degrades; that must not accumulate
  // towards giving up on disk I/O altogether.
  const std::function<bool()> disk_io_stored_data = [this]() { return disk_io_.stored_data(); };
  const std::function<bool()> fetch_disk_free = [this]() { return disk_free_.fetch(); };

  // Initial fetch to populate data immediately. A stop that lands in the
  // first fetch must not start the second (#1504).
  if (!disable_disk_io) {
    run_fetch(io_failures, "disk I/O metrics", fetch_disk_io, disk_io_stored_data);
  }
  if (!disable_disk_free && !stop_pending()) {
    if (run_fetch(free_failures, "disk free metrics", fetch_disk_free, nullptr)) update_used_history();
  }

  const long long started = static_cast<long long>(std::time(nullptr));
  long long last_save = started;
  for (;;) {
    // A stop that landed in the initial fetches above arrives here without
    // passing the wait at the bottom of the loop, so check before starting
    // another fetch that would only be aborted straight away.
    if (stop_pending()) break;
    if (!disable_disk_io && !io_failures.given_up()) {
      run_fetch(io_failures, "disk I/O metrics", fetch_disk_io, disk_io_stored_data);
    }
    // Re-check between the fetches: the disk free probe cannot be
    // interrupted once started, so do not start it for a stop that arrived
    // during the disk I/O fetch.
    if (stop_pending()) break;
    if (!disable_disk_free && !free_failures.given_up()) {
      // A failed fetch leaves the previous snapshot in place. Timestamping it
      // as a fresh sample would feed the regression a fabricated flat segment,
      // so the trend simply skips the tick and leaves a gap (which OLS over
      // irregular timestamps handles natively).
      const bool fetched = run_fetch(free_failures, "disk free metrics", fetch_disk_free, nullptr);
      // The hour/day change values ride on every fetch; a failed one leaves a
      // gap, like the trend.
      if (fetched) update_used_history();
      if (!disable_trend && fetched) {
        const long long now = static_cast<long long>(std::time(nullptr));
        update_trends(now);
        if (now - last_save >= trend_save_interval) {
          save_trends();
          last_save = now;
        }
      }
    }
    // Everything this thread collects is either disabled or has been given up
    // on: keep the trends we have, but stop waking up to do nothing.
    if ((disable_disk_io || io_failures.given_up()) && (disable_disk_free || free_failures.given_up())) {
      NSC_LOG_MESSAGE("WARNING: nothing left to collect, stopping the disk collector");
      break;
    }
    // Sleep until the next interval, waking early if stop() was requested.
    boost::unique_lock<boost::mutex> lock(stop_mutex_);
    if (stop_cv_.timed_wait(lock, boost::posix_time::seconds(collection_interval), [this]() { return stop_requested_; })) {
      break;  // stop requested
    }
  }
  // Skip the shutdown save when the collector ran for less than one trend
  // interval: nothing worth persisting can have accumulated, and one-shot
  // client runs (nscp client --boot) would otherwise attempt (and, without a
  // writable data path, noisily fail) a storage write on every invocation.
  if (!disable_trend && static_cast<long long>(std::time(nullptr)) - started >= trend_interval) save_trends();
}
