// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <memory>
#include <set>
#include <string>
#include <vector>

// What the real-time thread blocks on between two looks at its files: a change
// to one of them, the stop signal, or the time the filters need to run anyway.
// One implementation per kernel - log_watcher_linux.cpp (inotify) and
// log_watcher_darwin.cpp (kqueue). Windows watches folders rather than files
// and waits in realtime_thread.cpp.
namespace log_watcher {

enum class wait_result {
  // The stop signal fired: leave the loop.
  stopped,
  // Nothing was reported within the timeout.
  timed_out,
  // A watched file was written to, or replaced.
  changed,
  // The wait itself failed. Returned at once, so a caller has to bound it.
  failed
};

struct event {
  // The file that triggered the wake-up, for the log. One of them, when several
  // did.
  std::string file;
  // Files whose name now belongs to another file than the one read so far (log
  // rotation): a remembered offset means nothing in them. Only filled in by a
  // watcher that follows the name, which is the macOS one.
  std::set<std::string> replaced;
};

class watcher {
 public:
  virtual ~watcher() = default;

  // Block until something happens or `timeout_ms` has passed. May return
  // timed_out early. `error` is set for `failed`.
  virtual wait_result wait(int timeout_ms, event &what, std::string &error) = 0;
};

// Start watching `files`. `stop_fd` is borrowed: it is waited on, never read or
// closed. A file that cannot be watched is added to `errors` and otherwise
// ignored, and so is a kernel that gives out no watcher at all: the result
// still waits for the stop signal and the timeout. Never null.
std::unique_ptr<watcher> create(const std::vector<std::string> &files, int stop_fd, std::vector<std::string> &errors);

}  // namespace log_watcher
