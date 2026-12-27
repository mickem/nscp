// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The files of the real-time filters, watched with kqueue(2).
//
// A vnode event is about an open file, not a name, so a log that is rotated
// away takes its watch with it. The name is therefore opened again when its
// file is renamed or deleted, and while there is nothing under it yet the wait
// is shortened to look for it.

#include <fcntl.h>
#include <poll.h>
#include <sys/event.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <error/error.hpp>

#include "log_watcher.hpp"

namespace log_watcher {
namespace {

// How often a name with no file under it is looked for.
constexpr int missing_retry_ms = 1000;

constexpr unsigned int gone_events = NOTE_DELETE | NOTE_RENAME | NOTE_REVOKE;

struct watched_file {
  explicit watched_file(std::string name) : name(std::move(name)) {}
  std::string name;
  int fd = -1;
  dev_t device = 0;
  ino_t inode = 0;
  // Whether device and inode are those of a file that has been read, so that
  // finding another one under the name means it was replaced.
  bool known = false;
  // The kernel refused to watch it (a filesystem without vnode events). Trying
  // again every second would not change that.
  bool unsupported = false;
};

class kqueue_watcher : public watcher {
 public:
  kqueue_watcher(const std::vector<std::string> &files, const int stop_fd, std::vector<std::string> &errors) : queue_(kqueue()), stop_fd_(stop_fd) {
    for (const std::string &file : files) files_.emplace_back(file);
    if (queue_ >= 0) {
      struct kevent stop;
      EV_SET(&stop, stop_fd_, EVFILT_READ, EV_ADD, 0, 0, nullptr);
      if (kevent(queue_, &stop, 1, nullptr, 0, nullptr) != 0) {
        // A queue that cannot report the stop signal would hang the shutdown.
        const int saved_errno = errno;
        close(queue_);
        queue_ = -1;
        errno = saved_errno;
      }
    }
    if (queue_ < 0) {
      errors.push_back("Failed to create kqueue, only time-based processing will run: " + error::lookup::last_error(errno));
      return;
    }
    for (watched_file &file : files_) {
      if (!open_file(file)) {
        errors.push_back("Failed to watch file (it will " +
                         std::string(file.unsupported ? "only be looked at once a minute" : "be watched once it can be opened") + "): " + file.name + ": " +
                         error::lookup::last_error(errno));
      }
    }
  }
  ~kqueue_watcher() override {
    for (watched_file &file : files_) close_file(file);
    if (queue_ >= 0) close(queue_);
  }
  kqueue_watcher(const kqueue_watcher &) = delete;
  kqueue_watcher &operator=(const kqueue_watcher &) = delete;

  wait_result wait(int timeout_ms, event &what, std::string &error) override {
    if (queue_ < 0) return wait_without_queue(timeout_ms, error);

    bool missing = false;
    if (reopen_missing(what, missing)) return wait_result::changed;
    if (missing) timeout_ms = std::min(timeout_ms, missing_retry_ms);

    struct timespec timeout;
    timeout.tv_sec = timeout_ms / 1000;
    timeout.tv_nsec = static_cast<long>(timeout_ms % 1000) * 1000000L;
    // Room for every event there can be, so a busy log never pushes the stop
    // signal out of the list.
    std::vector<struct kevent> events(files_.size() + 1);
    const int count = kevent(queue_, nullptr, 0, events.data(), static_cast<int>(events.size()), &timeout);
    if (count == 0) return wait_result::timed_out;
    if (count < 0) {
      if (errno == EINTR) return wait_result::timed_out;
      error = error::lookup::last_error(errno);
      return wait_result::failed;
    }
    events.resize(count);
    for (const struct kevent &ev : events) {
      if (ev.filter == EVFILT_READ) return wait_result::stopped;
    }
    for (const struct kevent &ev : events) {
      for (watched_file &file : files_) {
        if (file.fd < 0 || static_cast<std::uintptr_t>(file.fd) != ev.ident) continue;
        what.file = file.name;
        if ((ev.fflags & gone_events) != 0) {
          // A deleted file is not coming back, and its inode number may be
          // given to the next one.
          if ((ev.fflags & NOTE_DELETE) != 0) file.device = 0, file.inode = 0;
          close_file(file);
        }
        // One event per descriptor, and closing it may have freed the number
        // for a file further down the list.
        break;
      }
    }
    // After all events are matched: opening can reuse a number just closed.
    reopen_missing(what, missing);
    return wait_result::changed;
  }

 private:
  static void close_file(watched_file &file) {
    // Closing the descriptor removes its event from the queue.
    if (file.fd >= 0) close(file.fd);
    file.fd = -1;
  }

  // Open and watch what is under the name now. False, with the reason in errno,
  // when there is nothing or it cannot be watched. `file.fd` tells.
  bool open_file(watched_file &file) {
    // O_EVTONLY: does not keep the volume from being unmounted.
    const int fd = open(file.name.c_str(), O_EVTONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct kevent change;
    EV_SET(&change, fd, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_WRITE | NOTE_EXTEND | gone_events, 0, nullptr);
    struct stat opened;
    if (fstat(fd, &opened) != 0) return fail(fd);
    if (kevent(queue_, &change, 1, nullptr, 0, nullptr) != 0) {
      file.unsupported = true;
      return fail(fd);
    }
    // Rotated between the open and the watch: nobody will report that, so
    // leave the name for the next attempt.
    struct stat named;
    if (stat(file.name.c_str(), &named) != 0) return fail(fd);
    if (named.st_dev != opened.st_dev || named.st_ino != opened.st_ino) {
      errno = ENOENT;
      return fail(fd);
    }
    file.fd = fd;
    replaced_ = file.known && (file.device != opened.st_dev || file.inode != opened.st_ino);
    file.device = opened.st_dev;
    file.inode = opened.st_ino;
    file.known = true;
    return true;
  }

  static bool fail(const int fd) {
    const int saved_errno = errno;
    close(fd);
    errno = saved_errno;
    return false;
  }

  // Look for the names that have no file. True when one was found: it may have
  // been written to before it was watched, so it has to be read.
  bool reopen_missing(event &what, bool &missing) {
    bool found = false;
    missing = false;
    for (watched_file &file : files_) {
      if (file.fd >= 0 || file.unsupported) continue;
      if (!open_file(file)) {
        missing = missing || !file.unsupported;
        continue;
      }
      found = true;
      what.file = file.name;
      if (replaced_) what.replaced.insert(file.name);
    }
    return found;
  }

  wait_result wait_without_queue(const int timeout_ms, std::string &error) const {
    struct pollfd stop = {stop_fd_, POLLIN, 0};
    const int ready = poll(&stop, 1, timeout_ms);
    if (ready > 0) return wait_result::stopped;
    if (ready == 0 || errno == EINTR) return wait_result::timed_out;
    error = error::lookup::last_error(errno);
    return wait_result::failed;
  }

  std::vector<watched_file> files_;
  int queue_;
  int stop_fd_;
  // Whether the last open_file() found another file than the one before it.
  bool replaced_ = false;
};

}  // namespace

std::unique_ptr<watcher> create(const std::vector<std::string> &files, const int stop_fd, std::vector<std::string> &errors) {
  return std::unique_ptr<watcher>(new kqueue_watcher(files, stop_fd, errors));
}

}  // namespace log_watcher
