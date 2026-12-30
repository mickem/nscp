// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>

namespace win_list_processes {

// Remembers which account name a SID resolved to, for every thread of the
// process. The lookup itself is handed in, so nothing here calls Windows and
// the unit test runs on every platform.
//
//   * A name that was found is kept for good: a SID never changes account.
//   * A lookup that failed is remembered as an empty name for `failure_ttl`,
//     counted from when it failed. That is long enough not to repeat it for
//     every process a scan finds, and short enough that a domain controller
//     which was briefly unreachable does not leave the owner blank until the
//     agent restarts. Whether it has expired is judged at the time the caller's
//     scan started, so a scan that takes longer than `failure_ttl` does not
//     repeat its own failures.
//   * The lock is not held during a lookup, which can block for seconds, so
//     names that are known already are served meanwhile. A thread asking for
//     the very SID being looked up waits for that answer instead of sending
//     the same question - unless the lookup is the retry of a failure, when it
//     gets the empty name it would have had a moment earlier.
class account_name_cache {
 public:
  typedef std::chrono::steady_clock clock;
  typedef std::function<clock::time_point()> now_function;
  // Fills in the name and returns true, or returns false when there is none.
  typedef std::function<bool(std::string &name)> lookup_function;

  explicit account_name_cache(const clock::duration failure_ttl, now_function now = &clock::now) : failure_ttl_(failure_ttl), now_(std::move(now)) {}
  account_name_cache(const account_name_cache &) = delete;
  account_name_cache &operator=(const account_name_cache &) = delete;

  // The account name for `sid`, or an empty string when it has none.
  // `scan_started` is one time for a whole scan, on the cache's clock. An
  // exception from `lookup` reaches the caller and nothing is remembered; a
  // thread that was waiting for the answer then does the lookup itself.
  std::string resolve(const std::string &sid, const clock::time_point scan_started, const lookup_function &lookup) {
    {
      std::unique_lock<std::mutex> lock(mutex_);
      while (true) {
        const std::map<std::string, entry>::const_iterator it = entries_.find(sid);
        const bool known = it != entries_.end();
        if (known && (it->second.found || scan_started < it->second.expires)) return it->second.name;
        if (in_progress_.insert(sid).second) break;
        if (known) return it->second.name;
        done_.wait(lock);
      }
    }
    const progress_guard guard(*this, sid);

    entry result;
    result.found = lookup(result.name);
    if (!result.found) {
      result.name.clear();
      result.expires = now_() + failure_ttl_;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    entries_[sid] = result;
    return result.name;
  }

 private:
  struct entry {
    std::string name;
    bool found = false;
    clock::time_point expires;  // Only read when !found.
  };

  // Ends the lookup however resolve() is left: a SID that stayed in
  // in_progress_ would block every later caller for good.
  class progress_guard {
   public:
    progress_guard(account_name_cache &owner, const std::string &sid) : owner_(owner), sid_(sid) {}
    ~progress_guard() {
      std::lock_guard<std::mutex> lock(owner_.mutex_);
      owner_.in_progress_.erase(sid_);
      owner_.done_.notify_all();
    }
    progress_guard(const progress_guard &) = delete;
    progress_guard &operator=(const progress_guard &) = delete;

   private:
    account_name_cache &owner_;
    const std::string &sid_;
  };

  const clock::duration failure_ttl_;
  const now_function now_;
  std::mutex mutex_;
  std::condition_variable done_;
  std::map<std::string, entry> entries_;
  std::set<std::string> in_progress_;
};

}  // namespace win_list_processes
