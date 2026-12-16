// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// The notifications of one target, for a client that sends only changes
// (notify = changes, client/notification_tracker.hpp): the state of each
// alias, the mails it is owed, and the thread that sends them.
//
// Results arrive on whichever thread ran the check and only update state:
// observe() decides what mail the recipient is owed and queues it, and
// returns. Sending happens on the notifier's own thread, so a mail server
// that is slow or down holds up nobody else, and a failed mail is retried
// with a widening backoff (5s, 10s, 20s ... at most 5 minutes) until it goes
// out or stops being owed.
//
// The queue holds at most one mail per alias - the one that brings the
// recipient up to date - so a newer result replaces what an older one queued
// (a recovery that arrives before the problem mail went out cancels both).
// What the recipient was told moves only when a mail went out, which is what
// keeps a mail lost to an outage owed rather than forgotten. The queue is
// bounded all the same: past `max_queued` aliases the oldest mail is dropped,
// with a warning and a count, and is queued again by the next result of its
// alias.
//
// Reminders are due on this thread's clock, not on the next result.
//
// The state is saved to `state_file` (written to a temporary file and renamed
// over it, so a crash leaves the old file or the new one), right after a mail
// went out and otherwise at most every `save_every`. A file that cannot be
// read is logged and ignored: the worst it costs is a problem mailed twice.

#include <atomic>
#include <boost/filesystem.hpp>
#include <chrono>
#include <client/notification_tracker.hpp>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <threads/guarded_thread.hpp>

namespace client {
namespace notify {

// Per target, and kept by the module across reloads so the counters only
// grow for the life of the process.
struct counters {
  std::atomic<long long> queued{0};
  std::atomic<unsigned long long> sent{0};
  std::atomic<unsigned long long> failed{0};
  std::atomic<unsigned long long> dropped{0};
};

// One mail to send.
template <class Payload>
struct message {
  std::string alias;
  kind what = kind::none;
  // The status the mail tells the recipient about.
  status told = status::ok;
  std::string incident;
  // The document fields for it.
  notification::state about;
  // The client's own data for the result the mail is about.
  Payload payload;
};

enum class log_level { debug, warning, error };

// An incident id: random, and only ever compared and put in a Message-ID.
inline std::string random_incident() {
  static std::atomic<unsigned long long> counter(0);
  std::random_device rd;
  std::mt19937_64 gen((static_cast<unsigned long long>(rd()) << 32) ^ rd() ^ static_cast<unsigned long long>(clock_type::now().time_since_epoch().count()) ^
                      (++counter * 0x9e3779b97f4a7c15ULL));
  std::ostringstream ss;
  ss << std::hex << gen() << gen();
  return ss.str();
}

template <class Payload>
class notifier {
 public:
  typedef message<Payload> message_type;
  typedef std::function<bool(const message_type &, std::string &error)> send_function;
  typedef std::function<void(log_level, const std::string &)> log_function;
  typedef std::function<time_point()> clock_function;
  typedef std::function<std::string()> id_function;

  struct options {
    // For the log, and the thread's name.
    std::string name;
    policy rules;
    // Empty keeps the state in memory only.
    std::string state_file;
    std::size_t max_queued = 100;
    std::chrono::seconds first_retry{5};
    std::chrono::seconds max_retry{300};
    std::chrono::seconds save_every{30};
  };

  notifier(options opts, send_function send, log_function log, std::shared_ptr<counters> stats, clock_function clock = &clock_type::now,
           id_function make_id = &random_incident)
      : opts_(std::move(opts)),
        send_(std::move(send)),
        log_(std::move(log)),
        stats_(stats ? std::move(stats) : std::make_shared<counters>()),
        clock_(std::move(clock)),
        make_id_(std::move(make_id)) {}

  notifier(const notifier &) = delete;
  notifier &operator=(const notifier &) = delete;

  ~notifier() { stop(); }

  const options &get_options() const { return opts_; }
  const std::shared_ptr<counters> &stats() const { return stats_; }

  // --- the channel side ------------------------------------------------------

  void observe(const std::string &alias, const status s, Payload payload) { observe(alias, s, std::move(payload), clock_()); }

  void observe(const std::string &alias, const status s, Payload payload, const time_point now) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      entry &e = entries_[alias];
      const bool counted = notify::observe(e, s, now, opts_.rules);
      // The mail shows the latest result in the status it reports, not one
      // that is still being counted.
      if (counted && e.current && e.current.value() == s) payloads_[alias] = std::move(payload);
      dirty_ = true;
      refresh(alias, now);
      wake_ = true;
    }
    wake_cv_.notify_all();
  }

  // --- the sending side ------------------------------------------------------

  // Everything that is due at `now`: forget what went stale, queue the
  // reminders, send what is queued, save. The time the next thing falls due.
  time_point run_once(const time_point now) {
    std::unique_lock<std::mutex> lock(mutex_);
    for (auto it = entries_.begin(); it != entries_.end();) {
      if (is_stale(it->second, now)) {
        log(log_level::debug, "forgetting " + it->first + ": no result for " + std::to_string(stale_after(it->second).count()) + "s");
        erase_item(it->first);
        payloads_.erase(it->first);
        it = entries_.erase(it);
        dirty_ = true;
        continue;
      }
      if (reminder_due(it->second, opts_.rules, now) && find_item(it->first) == queue_.end() && payloads_.count(it->first) != 0)
        push_item(it->first, kind::reminder, it->second.incident, now);
      ++it;
    }

    bool sent_any = false;
    while (!stopping_) {
      auto due = queue_.begin();
      while (due != queue_.end() && (due->sending || due->next_attempt > now)) ++due;
      if (due == queue_.end()) break;
      const auto pit = payloads_.find(due->alias);
      const auto eit = entries_.find(due->alias);
      if (pit == payloads_.end() || eit == entries_.end() || !eit->second.current) {
        // Nothing to say it with (a reminder after a restart, before the
        // first result): wait for one.
        queue_.erase(due);
        continue;
      }
      message_type msg;
      msg.alias = due->alias;
      msg.what = due->what;
      msg.told = eit->second.current.value();
      msg.incident = due->incident;
      msg.about = describe(eit->second, due->what, due->incident, now);
      msg.payload = pit->second;
      const unsigned long long generation = due->generation;
      due->sending = true;

      lock.unlock();
      std::string error;
      bool ok = false;
      try {
        ok = send_(msg, error);
      } catch (const std::exception &e) {
        error = e.what();
      } catch (...) {
        // Anything else is a failure like any other. Let through, it would
        // leave the item marked as sending and end the thread.
        error = "the send threw something that is not an exception";
      }
      lock.lock();

      auto item = find_item(msg.alias);
      const bool current = item != queue_.end() && item->generation == generation;
      // The send is over, whatever it was for: an item left marked as sending
      // would never be picked again.
      if (item != queue_.end()) item->sending = false;
      if (ok) {
        ++stats_->sent;
        sent_any = true;
        const auto e = entries_.find(msg.alias);
        if (e != entries_.end()) sent(e->second, msg.what, msg.told, msg.incident, now);
        if (current) queue_.erase(item);
        dirty_ = true;
        if (e != entries_.end()) refresh(msg.alias, now);
      } else {
        ++stats_->failed;
        // Whatever is queued for the alias now backs off, whether it is the
        // mail that failed or one a result put in its place meanwhile: the
        // server just failed, and trying again at once would only fail again.
        if (item != queue_.end()) {
          ++item->attempts;
          item->next_attempt = now + backoff(item->attempts);
          log(log_level::warning, std::string("could not send the ") + kind_name(msg.what) + " mail for " + msg.alias + " (attempt " +
                                      std::to_string(item->attempts) + ", next in " +
                                      std::to_string(std::chrono::duration_cast<std::chrono::seconds>(item->next_attempt - now).count()) + "s): " + error);
        } else {
          log(log_level::warning, std::string("could not send the ") + kind_name(msg.what) + " mail for " + msg.alias + ": " + error);
        }
      }
      update_queued();
    }

    const bool save = dirty_ && !opts_.state_file.empty() && (sent_any || now - last_save_ >= opts_.save_every);
    time_point next = now + std::chrono::hours(1);
    for (const auto &i : queue_) {
      if (!i.sending) next = (std::min)(next, i.next_attempt);
    }
    for (const auto &kv : entries_) {
      next = (std::min)(next, kv.second.last_seen + stale_after(kv.second) + std::chrono::seconds(1));
      // Only a reminder still to come. One that is already due and was not
      // queued above is waiting for something that wakes us anyway: the mail
      // queued for the alias (its next attempt is counted above) or a result
      // to say it with (observe() wakes the thread). Counting it would make
      // the next pass now, and every pass after it, and spin.
      if (opts_.rules.remind_every.count() > 0 && kv.second.notified) {
        const time_point remind = kv.second.last_sent + opts_.rules.remind_every;
        if (remind > now) next = (std::min)(next, remind);
      }
    }
    if (dirty_ && !opts_.state_file.empty() && !save) next = (std::min)(next, last_save_ + opts_.save_every);
    lock.unlock();
    if (save) save_now(now);
    return (std::max)(next, now);
  }

  // --- the thread --------------------------------------------------------------

  template <typename Report>
  void start(Report report) {
    stop();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = false;
    }
    thread_ = threads::start_guarded_thread("notifications for " + opts_.name, [this]() { this->loop(); }, report);
  }

  // Stops the thread and saves the state. The thread may be in the middle of
  // a mail; that is waited for (it is bounded by the target's timeout).
  void stop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    wake_cv_.notify_all();
    if (thread_) {
      if (thread_->joinable() && thread_->get_id() != boost::this_thread::get_id()) thread_->join();
      thread_.reset();
    }
    bool save = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      save = dirty_ && !opts_.state_file.empty();
    }
    if (save) save_now(clock_());
  }

  bool running() const { return static_cast<bool>(thread_); }

  // --- state -------------------------------------------------------------------

  // Read the saved state, if there is any. Aliases that went stale meanwhile
  // are left out; a file that cannot be read is logged and ignored.
  void load(const time_point now) {
    if (opts_.state_file.empty()) return;
    boost::system::error_code ec;
    if (!boost::filesystem::exists(opts_.state_file, ec)) return;
    std::string text;
    try {
      std::ifstream in(opts_.state_file, std::ios::binary);
      if (!in) throw std::runtime_error("cannot open it");
      std::ostringstream ss;
      ss << in.rdbuf();
      text = ss.str();
      entry_map loaded = deserialize(text, now);
      std::lock_guard<std::mutex> lock(mutex_);
      entries_ = std::move(loaded);
      last_save_ = now;
    } catch (const std::exception &e) {
      log(log_level::warning, "ignoring the saved notification state in " + opts_.state_file + ": " + e.what());
    }
  }

  // Write the state now. False (and logged, once until it works again) when
  // it could not be written.
  bool save_now(const time_point now) {
    std::string text;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      text = serialize(entries_);
      dirty_ = false;
      last_save_ = now;
    }
    const bool saved = write_state(text);
    if (!saved) {
      // Still not on disk, so still to be saved: the next try is paced by
      // `save_every` from last_save_, like any other save. Taken after
      // file_mutex_ is released, so the two are never held together.
      std::lock_guard<std::mutex> lock(mutex_);
      dirty_ = true;
    }
    return saved;
  }

  // For tests and diagnostics.
  boost::optional<entry> find(const std::string &alias) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(alias);
    if (it == entries_.end()) return boost::none;
    return it->second;
  }
  std::size_t queued() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
  }
  // The kind queued for an alias, or none.
  kind queued_for(const std::string &alias) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &i : queue_) {
      if (i.alias == alias) return i.what;
    }
    return kind::none;
  }

 private:
  bool write_state(const std::string &text) {
    std::lock_guard<std::mutex> file_lock(file_mutex_);
    const boost::filesystem::path target(opts_.state_file);
    const boost::filesystem::path temp = target.string() + ".tmp";
    try {
      boost::system::error_code ec;
      if (target.has_parent_path()) boost::filesystem::create_directories(target.parent_path(), ec);
      {
        std::ofstream out(temp.string(), std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("cannot create " + temp.string());
        out << text;
        out.flush();
        if (!out) throw std::runtime_error("cannot write " + temp.string());
      }
      boost::filesystem::rename(temp, target);
      if (save_failed_) log(log_level::warning, "the notification state is saved to " + target.string() + " again");
      save_failed_ = false;
      return true;
    } catch (const std::exception &e) {
      boost::system::error_code ec;
      boost::filesystem::remove(temp, ec);
      if (!save_failed_) log(log_level::warning, "could not save the notification state to " + target.string() + ": " + e.what());
      save_failed_ = true;
      return false;
    }
  }

  struct item {
    std::string alias;
    kind what;
    std::string incident;
    unsigned attempts;
    time_point next_attempt;
    unsigned long long generation;
    // Handed to send_ and not back yet. A result that replaces it clears
    // this, and what it queued goes out once the send in flight is over.
    bool sending;
  };

  void loop() {
    for (;;) {
      const time_point next = run_once(clock_());
      std::unique_lock<std::mutex> lock(mutex_);
      if (stopping_) return;
      // Never longer than a few seconds: the clock a reminder is due on can
      // move under us, and a stale alias is only forgotten by a pass.
      const time_point until = (std::min)(next, clock_() + std::chrono::seconds(5));
      wake_cv_.wait_until(lock, until, [this]() { return stopping_ || wake_; });
      wake_ = false;
      if (stopping_) return;
    }
  }

  std::chrono::seconds backoff(const unsigned attempts) const {
    std::chrono::seconds delay = opts_.first_retry;
    for (unsigned i = 1; i < attempts && delay < opts_.max_retry; ++i) delay *= 2;
    return (std::min)(delay, opts_.max_retry);
  }

  // Caller holds mutex_.
  typename std::deque<item>::iterator find_item(const std::string &alias) {
    for (auto it = queue_.begin(); it != queue_.end(); ++it) {
      if (it->alias == alias) return it;
    }
    return queue_.end();
  }
  void erase_item(const std::string &alias) {
    const auto it = find_item(alias);
    if (it != queue_.end()) queue_.erase(it);
    update_queued();
  }
  void push_item(const std::string &alias, const kind what, const std::string &incident, const time_point now) {
    queue_.push_back(item{alias, what, incident, 0, now, ++generation_, false});
    while (queue_.size() > opts_.max_queued) {
      const item &oldest = queue_.front();
      log(log_level::warning, std::string("dropped the ") + kind_name(oldest.what) + " mail for " + oldest.alias + ": more than " +
                                  std::to_string(opts_.max_queued) + " mails are waiting to be sent");
      ++stats_->dropped;
      queue_.pop_front();
    }
    update_queued();
  }
  // Bring the queued mail for `alias` in line with what the recipient is
  // owed. Caller holds mutex_.
  void refresh(const std::string &alias, const time_point now) {
    const entry &e = entries_[alias];
    const kind k = wanted(e, opts_.rules);
    auto it = find_item(alias);
    if (k == kind::none) {
      // A reminder stays while there is still something to remind of.
      if (it != queue_.end() && !(it->what == kind::reminder && e.notified && e.current && e.current.value() == e.notified.value())) {
        queue_.erase(it);
        update_queued();
      }
      return;
    }
    if (it != queue_.end()) {
      // The same mail is still owed: leave it as it is. A result that only
      // repeats the status must not make a send in flight look replaced, or
      // its failure would not back off and the next attempt would follow at
      // once.
      if (it->what == k && (k == kind::problem || it->incident == e.incident)) return;
      // Replaced in place: a mail that is backing off keeps backing off, so
      // a flood of results cannot turn into a flood of attempts.
      if (k == kind::problem) {
        if (it->what != kind::problem) it->incident = make_id_();
      } else {
        it->incident = e.incident;
      }
      it->what = k;
      it->generation = ++generation_;
      it->sending = false;
      return;
    }
    push_item(alias, k, k == kind::problem ? make_id_() : e.incident, now);
  }
  void update_queued() { stats_->queued = static_cast<long long>(queue_.size()); }
  void log(const log_level level, const std::string &text) const {
    if (!log_) return;
    try {
      log_(level, opts_.name + ": " + text);
    } catch (...) {
    }
  }

  options opts_;
  send_function send_;
  log_function log_;
  std::shared_ptr<counters> stats_;
  clock_function clock_;
  id_function make_id_;

  mutable std::mutex mutex_;
  std::condition_variable wake_cv_;
  bool wake_ = false;
  bool stopping_ = false;
  std::map<std::string, entry> entries_;
  std::map<std::string, Payload> payloads_;
  std::deque<item> queue_;
  unsigned long long generation_ = 0;
  bool dirty_ = false;
  time_point last_save_;

  std::mutex file_mutex_;
  bool save_failed_ = false;
  std::shared_ptr<boost::thread> thread_;
};

}  // namespace notify
}  // namespace client
