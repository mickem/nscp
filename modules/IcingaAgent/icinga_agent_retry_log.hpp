// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <algorithm>
#include <chrono>
#include <string>

namespace icinga_agent {

// How loudly to report the failed connection attempts to one parent.
//
// The agent retries a parent that is down every `reconnect seconds`, which
// keeps recovery fast, but logging every attempt fills the log with the same
// line (360 an hour per parent). So the first failure is an error, the
// retries after it are debug lines, and a warning reminds that the parent is
// still down: 5 minutes in, then with the gap doubling (15, 35 and 75 minutes
// in) up to one an hour. Once the parent answers again, one line says how
// long it was down.
class retry_log {
 public:
  using clock = std::chrono::steady_clock;
  enum class level { error, reminder, quiet };

  static constexpr std::chrono::minutes first_reminder{5};
  static constexpr std::chrono::minutes max_reminder{60};

  level failed(clock::time_point now) {
    ++attempts_;
    if (attempts_ == 1) {
      since_ = now;
      interval_ = first_reminder;
      next_reminder_ = now + interval_;
      return level::error;
    }
    if (now < next_reminder_) return level::quiet;
    interval_ = std::min<clock::duration>(interval_ * 2, max_reminder);
    next_reminder_ = now + interval_;
    return level::reminder;
  }

  // Whether a failure has been reported since the last success.
  bool failing() const { return attempts_ > 0; }
  int attempts() const { return attempts_; }
  clock::duration down_for(clock::time_point now) const { return failing() ? now - since_ : clock::duration::zero(); }

  void succeeded() { attempts_ = 0; }

  // "45s", "2m 10s", "3h 5m": how long a parent has been down, for the log.
  static std::string format(clock::duration d) {
    const auto total = std::chrono::duration_cast<std::chrono::seconds>(d).count();
    const auto h = total / 3600, m = (total % 3600) / 60, s = total % 60;
    if (h > 0) return std::to_string(h) + "h " + std::to_string(m) + "m";
    if (m > 0) return std::to_string(m) + "m " + std::to_string(s) + "s";
    return std::to_string(s) + "s";
  }

 private:
  int attempts_ = 0;
  clock::time_point since_{};
  clock::time_point next_reminder_{};
  clock::duration interval_{first_reminder};
};

}  // namespace icinga_agent
