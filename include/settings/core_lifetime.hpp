// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <chrono>
#include <memory>
#include <mutex>
#include <settings/settings_core.hpp>
#include <thread>
#include <utility>
#include <vector>

namespace settings {

// Who may touch the settings core, and when it may die.
//
// Every access takes a lease: a copy of the owning pointer, held for one
// expression or one short scope. retire() takes the core out so no new lease
// can be had, waits for the ones in flight to be dropped, and only then
// destroys the core - on the retiring thread, so once it returns the core is
// gone and whatever the core referenced (the provider, the logger) can be torn
// down after it.
//
// A core that is never retired is never destroyed: abandon() and the
// destructor leak it on purpose. Destroying it from a static destructor or a
// DLL unload would run its destructor after its provider and logger are gone
// (and, on Windows, under the loader lock), which is worse than the leak.
//
// Leases must only come from here. A weak_ptr to the core would let a caller
// revive it behind retire()'s back; nothing may hold one.
class core_lifetime {
 public:
  typedef std::shared_ptr<settings_core> lease;

  explicit core_lifetime(lease core) : core_(std::move(core)) {}
  core_lifetime(const core_lifetime &) = delete;
  core_lifetime &operator=(const core_lifetime &) = delete;
  ~core_lifetime() { abandon(); }

  // A lease, or an empty one once the core is retired or abandoned.
  lease try_acquire() {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_;
  }
  // As try_acquire, but a core that is gone is an error.
  lease acquire() {
    lease l = try_acquire();
    if (!l) throw settings_exception(__FILE__, __LINE__, "Settings core has been shut down");
    return l;
  }

  // Close, wait up to `timeout` for the leases in flight, then destroy the
  // core on this thread. Returns false, and leaks the core instead, when a
  // lease is still held at the deadline: destroying it under that caller would
  // be the use-after-free this class exists to prevent.
  bool retire(std::chrono::milliseconds timeout) {
    lease doomed = take();
    // Nobody can copy the pointer out of this object any more, so once ours is
    // the only one left it stays the only one.
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + timeout;
    while (doomed.use_count() > 1) {
      if (std::chrono::steady_clock::now() >= deadline) {
        leak(std::move(doomed));
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;  // the core's destructor runs here, as doomed goes out of scope
  }

  // Close without destroying: no new leases, and the core is leaked rather
  // than destroyed at some later, unknown point.
  void abandon() { leak(take()); }

 private:
  lease take() {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::move(core_);
  }
  // Kept in a list that a static pointer reaches, so the core stays
  // reachable and LeakSanitizer sees a deliberate leak rather than a lost
  // pointer: a bare `new lease(...)` whose result was dropped was reported as
  // a direct leak. Neither the list nor its mutex is ever destroyed, as this
  // can run from a static destructor.
  static void leak(lease core) {
    if (!core) return;
    static std::mutex *const kept_mutex = new std::mutex();
    static std::vector<lease> *const kept = new std::vector<lease>();
    std::lock_guard<std::mutex> lock(*kept_mutex);
    kept->push_back(std::move(core));
  }

  std::mutex mutex_;
  lease core_;
};

}  // namespace settings
