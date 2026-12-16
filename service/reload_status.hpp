// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/thread/mutex.hpp>
#include <ctime>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace nsclient {
namespace core {

// How the last reload went, and how many there have been.
struct reload_outcome {
  // Reloads finished since the agent started. Only ever grows.
  unsigned long long generation = 0;
  // Reloads asked for since the agent started: `generation` plus the ones
  // queued or running. A caller that has just asked for a reload reads this,
  // and its reload has been applied once `generation` has reached it.
  unsigned long long requested = 0;
  // When the last reload finished (seconds since the epoch); 0 before the
  // first one.
  long long finished = 0;
  // What the last reload covered: "settings", "service" or a module.
  std::string scope;
  // False when the reload itself failed: it threw, or named a module that is
  // not loaded or that refused its settings.
  bool success = true;
  // Modules that refused to load or start during the last reload. After a
  // reload of everything they have been removed from the agent.
  std::vector<std::string> failed;
  // Modules that were reloaded while a check was still running inside them.
  std::vector<std::string> raced;
};

// Tells a caller when a reload it asked for has been applied.
//
// A reload asked for over REST is queued on the scheduler: the request is
// answered before anything has been applied, and by a module that is itself
// about to be reloaded. So the caller cannot be told how it went; it is told
// which generation to wait for, and reads the outcome once that one is there.
//
// Reloads can run on more than one scheduler worker. Two that overlap share
// one list of modules, and one that was asked for later can finish first, in
// which case `generation` reaches a caller's number while its own reload is
// still running. Both need two reloads within the same second or so, and
// neither is worth a ticket carried through the scheduler.
class reload_status {
  mutable boost::mutex mutex_;
  reload_outcome last_;
  std::vector<std::string> failed_;
  std::vector<std::string> raced_;

  static void add(std::vector<std::string> &list, const std::string &module) {
    for (const std::string &m : list) {
      if (m == module) return;
    }
    list.push_back(module);
  }

 public:
  // A reload was asked for, and will either run now or be queued. Returns
  // the generation that says it has finished.
  unsigned long long request() {
    const boost::mutex::scoped_lock lock(mutex_);
    return ++last_.requested;
  }

  // A reload that was announced will not run after all (it could not be
  // queued). Without this every later caller would wait for one reload more
  // than there will ever be.
  void withdraw() {
    const boost::mutex::scoped_lock lock(mutex_);
    if (last_.requested > last_.generation) --last_.requested;
  }

  // A reload starts. Whatever was reported since the last one - a module
  // that failed at boot - is not this reload's.
  void begin() {
    const boost::mutex::scoped_lock lock(mutex_);
    failed_.clear();
    raced_.clear();
  }

  void module_failed(const std::string &module) {
    const boost::mutex::scoped_lock lock(mutex_);
    add(failed_, module);
  }

  void module_raced(const std::string &module) {
    const boost::mutex::scoped_lock lock(mutex_);
    add(raced_, module);
  }

  // Drop the failed modules that `still_failed` says no about. A reload of
  // everything loads a module it has just removed a second time, from
  // scratch; one that came up then is running on the new settings.
  template <class Predicate>
  void retain_failed(Predicate still_failed) {
    const boost::mutex::scoped_lock lock(mutex_);
    std::vector<std::string> kept;
    for (const std::string &m : failed_) {
      if (still_failed(m)) kept.push_back(m);
    }
    failed_.swap(kept);
  }

  // The reload is over, however it went.
  void finish(const std::string &scope, const bool success, const std::time_t now = std::time(nullptr)) {
    const boost::mutex::scoped_lock lock(mutex_);
    ++last_.generation;
    // A reload nobody announced with request() still counts as one, or a
    // caller would be told to wait for a generation that is already behind.
    if (last_.requested < last_.generation) last_.requested = last_.generation;
    last_.finished = static_cast<long long>(now);
    last_.scope = scope;
    last_.success = success;
    last_.failed = std::move(failed_);
    last_.raced = std::move(raced_);
    failed_.clear();
    raced_.clear();
  }

  reload_outcome get() const {
    const boost::mutex::scoped_lock lock(mutex_);
    return last_;
  }
};

typedef std::shared_ptr<reload_status> reload_status_instance;

}  // namespace core
}  // namespace nsclient
