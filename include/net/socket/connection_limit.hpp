// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <atomic>
#include <memory>

namespace socket_helpers {
namespace server {

// How many connections a listener holds open at once, against a ceiling.
//
// Each connection is bounded by its own timeout, but nothing bounded how many
// there were: a peer inside allowed hosts could open connections faster than
// the timeout closed them, each holding a read buffer (up to about 1 MiB for
// NRPE v3/v4) until it expired, and a few slow checks were enough to keep the
// thread pool busy for every other poller.
//
// try_acquire() hands back a ticket that a connection keeps for as long as it
// lives; dropping the last copy gives the place back, wherever that happens.
// The count lives behind its own shared_ptr so a ticket released after the
// listener has gone away still has something to decrement.
class connection_limit {
 public:
  typedef std::shared_ptr<void> ticket;

  // 0 means no ceiling: every connection is admitted, and still counted.
  explicit connection_limit(const unsigned int limit = 0) : limit_(limit), open_(std::make_shared<std::atomic<unsigned int>>(0)) {}

  void set_limit(const unsigned int limit) { limit_ = limit; }
  unsigned int limit() const { return limit_; }
  unsigned int open() const { return open_->load(); }

  // A ticket for one more connection, or an empty one when the listener is
  // already at its ceiling (nothing is counted then).
  ticket try_acquire() {
    const unsigned int now = open_->fetch_add(1) + 1;
    if (limit_ != 0 && now > limit_) {
      open_->fetch_sub(1);
      return ticket();
    }
    std::shared_ptr<std::atomic<unsigned int>> count = open_;
    // The ticket points at the counter, not at null: a shared_ptr tests true
    // only when it holds a non-null pointer, and an admitted ticket must test
    // true. The deleter's copy of `count` keeps that pointer valid.
    return ticket(static_cast<void *>(count.get()), [count](void *) { count->fetch_sub(1); });
  }

 private:
  unsigned int limit_;
  std::shared_ptr<std::atomic<unsigned int>> open_;
};

}  // namespace server
}  // namespace socket_helpers
