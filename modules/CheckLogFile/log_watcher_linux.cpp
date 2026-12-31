// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The files of the real-time filters, watched with inotify(7).

#include <poll.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <error/error.hpp>

#include "log_watcher.hpp"

namespace log_watcher {
namespace {

class inotify_watcher : public watcher {
 public:
  inotify_watcher(const std::vector<std::string> &files, const int stop_fd, std::vector<std::string> &errors)
      : files_(files), wds_(files.size(), -1), fd_(inotify_init1(IN_CLOEXEC)), stop_fd_(stop_fd) {
    if (fd_ < 0) {
      // Most likely fs.inotify.max_user_instances exhausted. poll() ignores a
      // negative descriptor, so the stop signal and the timeout still work.
      errors.push_back("Failed to create inotify instance, only time-based processing will run: " + error::lookup::last_error(errno));
      return;
    }
    for (std::size_t i = 0; i < files_.size(); i++) {
      wds_[i] = inotify_add_watch(fd_, files_[i].c_str(), IN_MODIFY);
      if (wds_[i] < 0) {
        errors.push_back("Failed to watch file (it will only be looked at once a minute): " + files_[i] + ": " + error::lookup::last_error(errno));
      }
    }
  }
  // Closing the instance removes its watches.
  ~inotify_watcher() override {
    if (fd_ >= 0) close(fd_);
  }
  inotify_watcher(const inotify_watcher &) = delete;
  inotify_watcher &operator=(const inotify_watcher &) = delete;

  wait_result wait(const int timeout_ms, event &what, std::string &error) override {
    struct pollfd pollfds[2] = {{fd_, POLLIN, 0}, {stop_fd_, POLLIN, 0}};
    const int ready = poll(pollfds, 2, timeout_ms);
    if (ready == 0) return wait_result::timed_out;
    if (ready < 0) {
      if (errno == EINTR) return wait_result::timed_out;
      error = error::lookup::last_error(errno);
      return wait_result::failed;
    }
    if (pollfds[1].revents != 0) return wait_result::stopped;

    alignas(struct inotify_event) char buffer[1024 * (sizeof(struct inotify_event) + 16)];
    const ssize_t length = read(fd_, buffer, sizeof(buffer));
    if (length < 0) {
      if (errno == EINTR) return wait_result::timed_out;
      error = error::lookup::last_error(errno);
      return wait_result::failed;
    }
    // All bounds arithmetic in size_t: event->len is a uint32_t, and folding it
    // into an int could wrap negative and pass the check.
    const std::size_t bytes_read = static_cast<std::size_t>(length);
    for (std::size_t j = 0; bytes_read - j >= sizeof(struct inotify_event);) {
      const auto *ev = reinterpret_cast<const struct inotify_event *>(&buffer[j]);
      if (bytes_read - j - sizeof(struct inotify_event) < ev->len) break;
      // The watches are on regular files, so events carry len == 0 and no name:
      // map the watch descriptor back to its file instead. A negative wd
      // (IN_Q_OVERFLOW) names no watch, and must not match a slot whose
      // inotify_add_watch failed and was stored as -1.
      if (ev->wd >= 0 && (ev->mask & IN_Q_OVERFLOW) == 0) {
        const auto it = std::find(wds_.begin(), wds_.end(), ev->wd);
        if (it != wds_.end()) what.file = files_[it - wds_.begin()];
      }
      j += sizeof(struct inotify_event) + ev->len;
    }
    return wait_result::changed;
  }

 private:
  std::vector<std::string> files_;
  std::vector<int> wds_;
  int fd_;
  int stop_fd_;
};

}  // namespace

std::unique_ptr<watcher> create(const std::vector<std::string> &files, const int stop_fd, std::vector<std::string> &errors) {
  return std::unique_ptr<watcher>(new inotify_watcher(files, stop_fd, errors));
}

}  // namespace log_watcher
