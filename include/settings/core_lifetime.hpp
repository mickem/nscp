// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <settings/settings_core.hpp>
#include <utility>
#include <vector>

namespace settings {

// Who may touch the settings core, and when it may die.
//
// Every access takes a lease: a short-lived, counted claim that keeps the core
// usable for the lease's lifetime. retire() closes the door to new leases,
// waits for the ones in flight to drain, and only then destroys the core - on
// the retiring thread, so once it returns the core is gone and whatever the
// core referenced (the provider, the logger) can be torn down after it.
//
// A core that is never retired is never destroyed: abandon() and the
// destructor leak it on purpose. Destroying it from a static destructor or a
// DLL unload would run its destructor after its provider and logger are gone
// (and, on Windows, under the loader lock), which is worse than the leak.
class core_lifetime {
 public:
  explicit core_lifetime(std::shared_ptr<settings_core> core) : core_(std::move(core)) {}
  core_lifetime(const core_lifetime &) = delete;
  core_lifetime &operator=(const core_lifetime &) = delete;
  ~core_lifetime() { abandon(); }

  // A counted claim on the core. Move-only; an empty lease (closed or retired
  // core) tests false. Nested leases on one thread are fine: it is a count,
  // not a lock.
  template <class View>
  class lease {
   public:
    lease() = default;
    lease(const lease &) = delete;
    lease &operator=(const lease &) = delete;
    lease(lease &&other) noexcept : owner_(std::move(other.owner_)), view_(other.view_) { other.view_ = nullptr; }
    lease &operator=(lease &&other) noexcept {
      if (this != &other) {
        release();
        owner_ = std::move(other.owner_);
        view_ = other.view_;
        other.view_ = nullptr;
      }
      return *this;
    }
    // A lease on a derived view converts to one on its base (NSCSettingsImpl
    // to settings_core), carrying the same claim.
    template <class Other>
    lease(lease<Other> &&other) noexcept : owner_(std::move(other.owner_)), view_(other.view_) {
      other.view_ = nullptr;
    }
    ~lease() { release(); }

    View *get() const { return view_; }
    View *operator->() const {
      if (view_ == nullptr) throw settings_exception(__FILE__, __LINE__, "Settings core is not available");
      return view_;
    }
    explicit operator bool() const { return view_ != nullptr; }

   private:
    friend class core_lifetime;
    template <class>
    friend class lease;
    lease(std::shared_ptr<core_lifetime> owner, View *view) : owner_(std::move(owner)), view_(view) {}
    void release() {
      if (owner_) owner_->release_one();
      owner_.reset();
      view_ = nullptr;
    }
    std::shared_ptr<core_lifetime> owner_;
    View *view_ = nullptr;
  };

  // A lease, or an empty one if the core is closed. View is the type the
  // caller sees the core as: settings_core, or the concrete class the owner
  // knows it created (a static_cast, so it has to be the right one).
  template <class View>
  static lease<View> try_acquire(const std::shared_ptr<core_lifetime> &self) {
    if (!self) return lease<View>();
    std::lock_guard<std::mutex> lock(self->mutex_);
    if (self->closed_ || !self->core_) return lease<View>();
    ++self->active_;
    return lease<View>(self, static_cast<View *>(self->core_.get()));
  }
  // As try_acquire, but a closed core is an error.
  template <class View>
  static lease<View> acquire(const std::shared_ptr<core_lifetime> &self) {
    lease<View> l = try_acquire<View>(self);
    if (!l) throw settings_exception(__FILE__, __LINE__, "Settings core has been shut down");
    return l;
  }

  // Close, wait up to `timeout` for the leases in flight, then destroy the
  // core on this thread. Returns false, and leaks the core instead, when a
  // lease is still held at the deadline: destroying it under that caller would
  // be the use-after-free this class exists to prevent.
  bool retire(std::chrono::milliseconds timeout) {
    std::shared_ptr<settings_core> doomed;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      closed_ = true;
      if (!idle_.wait_for(lock, timeout, [this] { return active_ == 0; })) {
        leak_locked();
        return false;
      }
      doomed = std::move(core_);
    }
    doomed.reset();  // the core's destructor runs here, outside the lock
    return true;
  }

  // Close without destroying: stale leases fail from now on, and the core is
  // leaked rather than destroyed at some later, unknown point.
  void abandon() {
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = true;
    leak_locked();
  }

  // The core's logger, for reporting on a core that could not be retired.
  // Empty once the core is gone.
  nsclient::logging::logger_instance logger() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const settings_core *core = core_ ? core_.get() : leaked_;
    return core ? core->get_logger() : nullptr;
  }

 private:
  void release_one() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (active_ > 0 && --active_ == 0) idle_.notify_all();
  }
  void leak_locked() {
    if (!core_) return;
    leaked_ = core_.get();
    // Parked where nothing ever destroys it, and where it stays reachable, so
    // LeakSanitizer sees a deliberate leak rather than a lost pointer.
    static std::mutex *graveyard_mutex = new std::mutex();
    static std::vector<std::shared_ptr<settings_core>> *graveyard = new std::vector<std::shared_ptr<settings_core>>();
    std::lock_guard<std::mutex> lock(*graveyard_mutex);
    graveyard->push_back(std::move(core_));
  }

  mutable std::mutex mutex_;
  std::condition_variable idle_;
  std::shared_ptr<settings_core> core_;
  settings_core *leaked_ = nullptr;  // still alive: owned by the graveyard
  unsigned int active_ = 0;
  bool closed_ = false;
};

}  // namespace settings
