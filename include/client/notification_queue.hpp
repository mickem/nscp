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
// with a warning and a count. It is still owed, and is queued again by a
// result of its alias (or its reminder timer) once the queue has room; until
// then it stays out, so a full queue is not churned by the mails it dropped.
//
// A check silent for longer than the target's `forget after` is forgotten by
// this thread. With `notify removed` every such check is first mailed about
// once more (kind `removed`; in its incident's thread when one is open),
// through the same queue and retries, and is only forgotten once that mail
// went out; a result that arrives meanwhile cancels it. The mail is said with
// the check's latest result, or after a restart with what `keep` made of it
// (and `restore` makes back), since the result itself is not saved. A check
// forgotten to make room (max_tracked) sends nothing: the bound is there to
// stop a flood of names, and must not turn it into a flood of mail.
//
// Removals do not push other mails out of a full queue: past `max_queued` a
// removal waits for room, its check still tracked, and is queued by a later
// pass (one warning when they start waiting). Many schedules removed at once
// are mailed over a few passes, one mail each, rather than dropped.
//
// What is kept is at most kept_bytes per check (kept_bytes_open with an
// incident open). With the bounds as they are - 1000 checks, keys of 256
// bytes, 1 KiB kept - the saved state of a target stays under 2 MiB (1.5 MiB
// measured, NotificationForget.WhatIsKeptIsBounded), and under 1 MiB when no
// incident is open.
//
// Time is the wall clock, which can move: a host that was suspended, or a
// clock stepped forward, would make every alias look silent for the time
// nobody was running. The thread notices that it woke far later than it asked
// to and does not count that time against the aliases (skip()). The time the
// agent was not running at all is not counted either: the saved state says
// when it was saved, and load() moves the clocks on by the time since.
//
// Reminders are due on this thread's clock, not on the next result. So is
// the heartbeat (a target's `heartbeat`): when heartbeat_due() says so, a
// summary of the target (summarize()) is sent from this thread, after the
// checks' mails. At most one is waiting at a time; it is not in the queue, so
// it takes no room there and is never dropped, and it is retried with the
// same backoff. When the last one went out is saved with the state.
//
// The notifier keeps no file of its own. Its state is handed to `write_state`
// when it stops - the agent exits, the module is unloaded, the settings are
// reloaded - and asked of `read_state` when the next one starts; nothing is
// written in between. The owner puts it in the core's storage, which is read
// when the agent starts and written when it exits. An agent that crashes
// therefore starts with the state of its last clean stop: a problem that
// began since is mailed again, and one that ended since gets its recovery.
// State that cannot be read is logged and ignored.

#include <atomic>
#include <chrono>
#include <client/notification_tracker.hpp>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <set>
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

// FNV-1a, 64 bit: the same on every platform, unlike std::hash.
inline unsigned long long fnv1a(const std::string &text) {
  unsigned long long hash = 14695981039346656037ULL;
  for (const char c : text) {
    hash ^= static_cast<unsigned char>(c);
    hash *= 1099511628211ULL;
  }
  return hash;
}

template <class Payload>
class notifier {
 public:
  typedef message<Payload> message_type;
  typedef std::function<bool(const message_type &, std::string &error)> send_function;
  typedef std::function<void(log_level, const std::string &)> log_function;
  typedef std::function<time_point()> clock_function;
  typedef std::function<std::string()> id_function;
  // What a send is timed with: it must not move with the wall clock.
  typedef std::function<std::chrono::steady_clock::time_point()> stopwatch_function;

  struct options {
    // For the log, and the thread's name.
    std::string name;
    policy rules;
    // Where the state is kept between two notifiers of a target: what the
    // last one wrote (empty when there is nothing), and where to write it.
    // Either left empty keeps the state in memory only.
    std::function<std::string()> read_state;
    std::function<bool(const std::string &)> write_state;
    std::size_t max_queued = 100;
    // The checks tracked at most. A new one past it makes room by
    // forgetting the one heard from longest ago that has no incident open
    // and no mail owed, or failing that the one heard from longest ago.
    std::size_t max_tracked = 1000;
    std::chrono::seconds first_retry{5};
    std::chrono::seconds max_retry{300};
    // What of a result is saved, so a `removed` mail can still be sent after
    // a restart, and how it is made back into one; only used when the rules
    // say `notify removed`. `keep` is told the most it may return, and what
    // is longer is not kept. Either empty keeps nothing: a check removed
    // across a restart is then forgotten (with a warning, if an incident is
    // open) rather than mailed about. Called with the notifier's lock held:
    // they must not call back into it.
    std::function<std::string(const Payload &, std::size_t)> keep;
    std::function<bool(const std::string &, Payload &)> restore;
    std::size_t kept_bytes = 512;
    std::size_t kept_bytes_open = 1024;
  };

  notifier(options opts, send_function send, log_function log, std::shared_ptr<counters> stats, clock_function clock = &clock_type::now,
           id_function make_id = &random_incident, stopwatch_function stopwatch = &std::chrono::steady_clock::now)
      : opts_(std::move(opts)),
        send_(std::move(send)),
        log_(std::move(log)),
        stats_(stats ? std::move(stats) : std::make_shared<counters>()),
        clock_(std::move(clock)),
        make_id_(std::move(make_id)),
        stopwatch_(std::move(stopwatch)) {}

  notifier(const notifier &) = delete;
  notifier &operator=(const notifier &) = delete;

  ~notifier() { close(); }

  const options &get_options() const { return opts_; }
  const std::shared_ptr<counters> &stats() const { return stats_; }

  // --- the channel side ------------------------------------------------------

  // False when the notifier is closed: the result was not taken, and belongs
  // to whichever notifier replaced this one.
  bool observe(const std::string &alias, const status s, Payload payload) { return observe(alias, s, std::move(payload), clock_()); }

  bool observe(const std::string &name, const status s, Payload payload, const time_point now) {
    const std::string alias = key_of(name);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (closed_) return false;
      if (entries_.find(alias) == entries_.end()) make_room((std::max)(opts_.max_tracked, std::size_t(1)) - 1);
      entry &e = entries_[alias];
      const bool counted = notify::observe(e, s, now, opts_.rules);
      // The mail shows the latest result in the status it reports, not one
      // that is still being counted. Until a status was counted, it is the
      // latest result (or the first, if it was not counted): what a removal
      // of a check that never got that far is said with.
      if ((counted && (!e.current || e.current.value() == s)) || payloads_.count(alias) == 0) {
        if (opts_.keep && opts_.restore && opts_.rules.notify_removed) {
          const std::size_t most = e.notified || wanted(e, opts_.rules) == kind::problem ? opts_.kept_bytes_open : opts_.kept_bytes;
          e.kept = keep(payload, most);
          if (e.kept.size() > most) e.kept.clear();
        }
        payloads_[alias] = std::move(payload);
      }
      refresh(alias, now);
      wake_ = true;
    }
    wake_cv_.notify_all();
    return true;
  }

  // --- the sending side ------------------------------------------------------

  // Everything that is due at `now`: forget the checks silent for longer than
  // `forget after` (or queue their `removed` mail), queue the reminders, send
  // what is queued, save. The time the next thing falls due.
  //
  // `now` is when the pass began and decides what is due in it, so a mail is
  // tried at most once a pass. A send can take as long as the target's
  // timeout, though, and several can be due: what happens after a send (the
  // next attempt of a mail that failed, when the recipient was told) is
  // timed from `at`, which is `now` plus the whole seconds the sends of this
  // pass took.
  time_point run_once(const time_point now) {
    std::unique_lock<std::mutex> lock(mutex_);
    time_point at = now;
    unsigned long long incidents_forgotten = 0;
    std::size_t removals_waiting = 0;
    if (forgotten_for_room_ > 0) {
      // Once a pass, however many there were: a flood of new checks must
      // not turn into a flood of log lines.
      log(log_level::warning, "forgot " + std::to_string(forgotten_for_room_) + " checks (" + std::to_string(incidents_forgotten_for_room_) +
                                  " of them with an incident open) to make room: at most " + std::to_string(opts_.max_tracked) + " are tracked per target");
      forgotten_for_room_ = 0;
      incidents_forgotten_for_room_ = 0;
    }
    for (auto it = entries_.begin(); it != entries_.end();) {
      if (is_forgotten(it->second, opts_.rules, now)) {
        const std::string silent = notification::format_duration(opts_.rules.forget_after.count());
        if (removal_owed(it->second, opts_.rules) && has_payload(it->first)) {
          // Kept until the mail is sent or no longer owed. It takes the place
          // of whatever was queued (a reminder backing off), and its backoff;
          // with nothing queued it waits for room rather than push another
          // mail out.
          auto item = find_item(it->first);
          if (item == queue_.end()) {
            if (queue_.size() < opts_.max_queued)
              push_item(it->first, kind::removed, removal_thread(it->second), now);
            else
              ++removals_waiting;
          } else if (item->what != kind::removed) {
            item->what = kind::removed;
            item->incident = removal_thread(it->second);
            item->generation = ++generation_;
            item->sending = false;
          }
          ++it;
          continue;
        }
        if (it->second.notified) {
          // Either the schedule was removed, or it never reports OK (a
          // `report` that leaves ok out): there is no telling which from
          // here, and the second leaves the recipient with an incident
          // that never ends. Named one by one up to a handful a pass, then
          // counted.
          if (++incidents_forgotten <= 5)
            log(log_level::warning, "forgetting " + it->first + " with its " + status_name(it->second.notified.value()) +
                                        " incident still open: no result for " + silent +
                                        (opts_.rules.notify_removed ? ", and nothing to mail its removal with since the agent restarted"
                                                                    : ", so it counts as removed and no recovery will be mailed") +
                                        ". If its schedule still runs, make sure it reports every status (report = all)");
        } else {
          log(log_level::debug, "forgetting " + it->first + ": no result for " + silent);
        }
        erase_item(it->first);
        payloads_.erase(it->first);
        evicted_.erase(it->first);
        it = entries_.erase(it);
        continue;
      }
      if (reminder_due(it->second, opts_.rules, now) && find_item(it->first) == queue_.end() && payloads_.count(it->first) != 0)
        push_item(it->first, kind::reminder, it->second.incident, now);
      ++it;
    }
    if (incidents_forgotten > 5)
      log(log_level::warning,
          "forgot " + std::to_string(incidents_forgotten - 5) + " more checks with an incident still open: no recovery will be mailed for them either");
    // Said when removals start waiting, not on every pass while they do.
    if (removals_waiting > 0 && removals_waiting_ == 0)
      log(log_level::warning, std::to_string(removals_waiting) + " removal mails wait for room in the queue (at most " + std::to_string(opts_.max_queued) +
                                  " mails are queued); they are sent as it empties");
    removals_waiting_ = removals_waiting;
    if (opts_.rules.tracks() && opts_.rules.heartbeat.count() > 0) {
      // Nothing saved to count from: from now, the start.
      if (last_heartbeat_ == time_point()) last_heartbeat_ = now;
      if (!heartbeat_waiting_ && heartbeat_due(opts_.rules, last_heartbeat_, now)) {
        heartbeat_waiting_ = true;
        heartbeat_attempts_ = 0;
        heartbeat_next_ = now;
        update_queued();
      }
    }

    while (!stopping_) {
      auto due = queue_.begin();
      while (due != queue_.end() && (due->sending || due->next_attempt > now)) ++due;
      if (due == queue_.end()) break;
      const auto pit = payloads_.find(due->alias);
      const auto eit = entries_.find(due->alias);
      if (pit == payloads_.end() || eit == entries_.end() || (!eit->second.current && due->what != kind::removed)) {
        // Nothing to say it with (a reminder after a restart, before the
        // first result): wait for one.
        queue_.erase(due);
        continue;
      }
      message_type msg;
      msg.alias = due->alias;
      msg.what = due->what;
      // A removed check's status is not known any more.
      msg.told = due->what == kind::removed ? status::unknown : eit->second.current.value();
      msg.incident = due->incident;
      msg.about = describe(eit->second, due->what, due->incident, at);
      msg.payload = pit->second;
      const unsigned long long generation = due->generation;
      due->sending = true;

      lock.unlock();
      std::string error;
      bool ok = false;
      const std::chrono::steady_clock::time_point began = stopwatch_();
      try {
        ok = send_(msg, error);
      } catch (const std::exception &e) {
        error = e.what();
      } catch (...) {
        // Anything else is a failure like any other. Let through, it would
        // leave the item marked as sending and end the thread.
        error = "the send threw something that is not an exception";
      }
      const std::chrono::seconds took = std::chrono::duration_cast<std::chrono::seconds>(stopwatch_() - began);
      if (took.count() > 0) at += took;
      lock.lock();

      auto item = find_item(msg.alias);
      const bool current = item != queue_.end() && item->generation == generation;
      // The send is over, whatever it was for: an item left marked as sending
      // would never be picked again.
      if (item != queue_.end()) item->sending = false;
      if (ok) {
        ++stats_->sent;
        const auto e = entries_.find(msg.alias);
        if (current && msg.what == kind::removed) {
          // Told: forgotten. A result that arrived during the send would have
          // cancelled the mail (and so made it no longer current): that
          // check is alive, and below its incident is closed by the mail
          // that did go out, so its next problem is a new one.
          forget(msg.alias);
          update_queued();
          continue;
        }
        if (e != entries_.end()) sent(e->second, msg.what, msg.told, msg.incident, at);
        if (current) queue_.erase(item);
        if (e != entries_.end()) refresh(msg.alias, at);
      } else {
        ++stats_->failed;
        // Whatever is queued for the alias now backs off, whether it is the
        // mail that failed or one a result put in its place meanwhile: the
        // server just failed, and trying again at once would only fail again.
        if (item != queue_.end()) {
          ++item->attempts;
          // From when the attempt ended, not from when the pass began: a
          // server that hangs until the timeout would otherwise have used
          // the delay up before it started.
          item->next_attempt = at + backoff(item->attempts);
          log(log_level::warning, std::string("could not send the ") + kind_name(msg.what) + " mail for " + msg.alias + " (attempt " +
                                      std::to_string(item->attempts) + ", next in " +
                                      std::to_string(std::chrono::duration_cast<std::chrono::seconds>(item->next_attempt - at).count()) + "s): " + error);
        } else {
          log(log_level::warning, std::string("could not send the ") + kind_name(msg.what) + " mail for " + msg.alias + ": " + error);
        }
      }
      update_queued();
    }
    if (heartbeat_waiting_ && !stopping_ && heartbeat_next_ <= now) send_heartbeat(lock, at);

    time_point next = now + std::chrono::hours(1);
    for (const auto &i : queue_) {
      if (!i.sending) next = (std::min)(next, i.next_attempt);
    }
    for (const auto &kv : entries_) {
      // Only an expiry still to come: one that is past is a removal mail
      // waiting in the queue, whose next attempt is counted above.
      if (opts_.rules.forget_after.count() > 0) {
        const time_point expires = kv.second.last_seen + opts_.rules.forget_after + std::chrono::seconds(1);
        if (expires > now) next = (std::min)(next, expires);
      }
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
    // Removals waiting for room: the queue may have emptied in this pass.
    if (removals_waiting_ > 0) next = (std::min)(next, now + std::chrono::seconds(1));
    if (heartbeat_waiting_) {
      next = (std::min)(next, heartbeat_next_);
    } else if (opts_.rules.tracks() && opts_.rules.heartbeat.count() > 0 && last_heartbeat_ != time_point()) {
      const time_point beat = last_heartbeat_ + opts_.rules.heartbeat;
      if (beat > now) next = (std::min)(next, beat);
    }
    return (std::max)(next, now);
  }

  // --- the thread --------------------------------------------------------------

  template <typename Report>
  void start(Report report) {
    stop();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (closed_) return;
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
      // The one time the state is written, even when it is empty (so that
      // what was read is replaced). It says when, so the time until the
      // agent starts again is not counted as silence.
      save = static_cast<bool>(opts_.write_state);
    }
    if (save) save_now(clock_());
  }

  // Stops the thread for good and saves the state one last time: what the
  // owner does when it lets go of the notifier (an unload, a settings
  // reload). From the moment it is called observe() refuses results, so one
  // that raced the close is handed to the notifier that replaces this one
  // rather than kept where nothing will send or save it; and once it has
  // returned the state is never written again, so whatever still holds
  // this notifier cannot write over its successor's state. The destructor
  // closes, and is a no-op on a notifier that was closed already.
  void close() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (closed_) return;
      closed_ = true;
    }
    stop();
    std::lock_guard<std::mutex> lock(mutex_);
    retired_ = true;
  }

  bool running() const { return static_cast<bool>(thread_); }

  // `gap` passed without this process running (a suspended host) or without
  // having passed at all (a clock stepped forward): it is not counted
  // against the aliases, which would otherwise all be stale at once and have
  // their open incidents forgotten. The thread calls this when it wakes much
  // later than it asked to.
  void skip(const std::chrono::seconds gap) {
    std::lock_guard<std::mutex> lock(mutex_);
    skip_locked(gap);
  }

  // --- state -------------------------------------------------------------------

  // Read the saved state, if there is any, with its clocks moved on by the
  // time the agent was down (time_stands_still()); state that cannot be
  // read is logged and ignored.
  void load(const time_point now) {
    if (!opts_.read_state) return;
    try {
      const std::string text = opts_.read_state();
      if (text.empty()) return;
      time_point last_heartbeat;
      entry_map loaded = deserialize(text, now, last_heartbeat);
      // Kept for removals this target no longer mails.
      if (!opts_.rules.notify_removed) {
        for (auto &kv : loaded) kv.second.kept.clear();
      }
      std::lock_guard<std::mutex> lock(mutex_);
      entries_ = std::move(loaded);
      last_heartbeat_ = last_heartbeat;
      // State from a build with a larger bound.
      make_room(opts_.max_tracked);
    } catch (const std::exception &e) {
      log(log_level::warning, std::string("ignoring the saved notification state: ") + e.what());
    }
  }

  // Hand the state to `write_state` now: what stop() does. False (and
  // logged) when it was not taken.
  bool save_now(const time_point now) {
    if (!opts_.write_state) return false;
    std::string text;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      // Closed and saved: the state belongs to the notifier that replaced
      // this one.
      if (retired_) return false;
      // Only a target with a heartbeat saves when the last one went out: one
      // that turns it on starts counting afresh rather than from a time long
      // gone.
      text = serialize(entries_, now, opts_.rules.heartbeat.count() > 0 ? last_heartbeat_ : time_point());
    }
    std::string error = "it was not taken";
    try {
      if (opts_.write_state(text)) return true;
    } catch (const std::exception &e) {
      error = e.what();
    } catch (...) {
      error = "unknown error";
    }
    log(log_level::warning, "could not save the notification state: " + error);
    return false;
  }

  // For tests and diagnostics.
  boost::optional<entry> find(const std::string &alias) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(alias);
    if (it == entries_.end()) return boost::none;
    return it->second;
  }
  // What a check is tracked (and saved) under: the alias as given, or for
  // one longer than max_key_length its start and a hash of the whole, so a
  // peer cannot make the state as large as it likes with long names.
  static std::string key_of(const std::string &alias) {
    if (alias.size() <= max_key_length()) return alias;
    std::ostringstream ss;
    // Not cut in the middle of a character: the key is saved as JSON.
    ss << utf8_prefix(alias, max_key_length() - 17) << "~" << std::hex << fnv1a(alias);
    return ss.str();
  }
  static std::size_t max_key_length() { return 256; }
  // When the next heartbeat is counted from: when the last one went out, or
  // the start. Nothing before the first pass of a target with a heartbeat.
  time_point last_heartbeat() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_heartbeat_;
  }
  std::size_t tracked() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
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
      const time_point before = clock_();
      // `next` can already be behind us when the pass spent a while sending.
      const time_point until = (std::max)(before, (std::min)(next, before + std::chrono::seconds(5)));
      wake_cv_.wait_until(lock, until, [this]() { return stopping_ || wake_; });
      wake_ = false;
      if (stopping_) return;
      // Woken far later than asked for: the host was suspended, or the clock
      // was stepped forward. Nobody was reporting meanwhile, so that time
      // says nothing about an alias having gone silent.
      const time_point woke = clock_();
      if (woke - until > overslept_after()) skip_locked(std::chrono::duration_cast<std::chrono::seconds>(woke - until));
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
  // How much later than asked the thread may wake before the time is taken
  // as not having been lived through. A wait is at most a few seconds.
  static std::chrono::seconds overslept_after() { return std::chrono::seconds(30); }
  // Caller holds mutex_.
  void skip_locked(const std::chrono::seconds gap) {
    if (gap.count() <= 0) return;
    log(log_level::warning, "the clock moved " + std::to_string(gap.count()) + "s ahead of this agent (a suspended host, or a clock that was set); " +
                                "not counting it against the checks");
    for (auto &kv : entries_) shift(kv.second, gap);
    if (last_heartbeat_ != time_point()) last_heartbeat_ += gap;
  }
  // Send the heartbeat that is waiting: the summary as it is now. The last
  // heartbeat moves only when it went out; a failure backs off like any
  // other mail. Caller holds mutex_, through `lock`.
  void send_heartbeat(std::unique_lock<std::mutex> &lock, time_point &at) {
    message_type msg;
    msg.what = kind::heartbeat;
    const heartbeat_summary summary = summarize(entries_);
    msg.told = summary.worst;
    msg.about = describe_heartbeat(summary, opts_.rules.heartbeat, at);
    lock.unlock();
    std::string error;
    bool ok = false;
    const std::chrono::steady_clock::time_point began = stopwatch_();
    try {
      ok = send_(msg, error);
    } catch (const std::exception &e) {
      error = e.what();
    } catch (...) {
      error = "the send threw something that is not an exception";
    }
    const std::chrono::seconds took = std::chrono::duration_cast<std::chrono::seconds>(stopwatch_() - began);
    if (took.count() > 0) at += took;
    lock.lock();
    if (ok) {
      ++stats_->sent;
      last_heartbeat_ = at;
      heartbeat_waiting_ = false;
    } else {
      ++stats_->failed;
      heartbeat_next_ = at + backoff(++heartbeat_attempts_);
      log(log_level::warning, "could not send the heartbeat mail (attempt " + std::to_string(heartbeat_attempts_) + ", next in " +
                                  std::to_string(std::chrono::duration_cast<std::chrono::seconds>(heartbeat_next_ - at).count()) + "s): " + error);
    }
    update_queued();
  }
  // Whether there is a result to say a mail about `alias` with, restoring
  // one from what was kept when there is not. Caller holds mutex_.
  bool has_payload(const std::string &alias) {
    if (payloads_.count(alias) != 0) return true;
    const auto e = entries_.find(alias);
    if (e == entries_.end() || e->second.kept.empty() || !opts_.restore) return false;
    Payload p;
    try {
      if (!opts_.restore(e->second.kept, p)) return false;
    } catch (const std::exception &ex) {
      log(log_level::warning, "could not restore the result kept for " + alias + ": " + ex.what());
      return false;
    }
    payloads_[alias] = std::move(p);
    return true;
  }
  // What a result keeps. Caller holds mutex_.
  std::string keep(const Payload &p, const std::size_t most) const {
    try {
      return opts_.keep(p, most);
    } catch (const std::exception &) {
      return std::string();
    }
  }
  // Forget everything about `alias`. Caller holds mutex_.
  void forget(const std::string &alias) {
    erase_item(alias);
    payloads_.erase(alias);
    evicted_.erase(alias);
    entries_.erase(alias);
  }
  // Forget checks until at most `keep` are left. Caller holds mutex_.
  void make_room(const std::size_t keep) {
    if (entries_.size() <= keep) return;
    std::set<std::string> queued;
    for (const auto &i : queue_) queued.insert(i.alias);
    while (!entries_.empty() && entries_.size() > keep) {
      auto victim = entries_.end();
      bool victim_owed = true;
      for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        const bool owed = it->second.notified || queued.count(it->first) != 0;
        if (victim == entries_.end() || (victim_owed && !owed) || (owed == victim_owed && it->second.last_seen < victim->second.last_seen)) {
          victim = it;
          victim_owed = owed;
        }
      }
      ++forgotten_for_room_;
      if (victim->second.notified) ++incidents_forgotten_for_room_;
      forget(victim->first);
    }
  }
  void erase_item(const std::string &alias) {
    const auto it = find_item(alias);
    if (it != queue_.end()) queue_.erase(it);
    update_queued();
  }
  void push_item(const std::string &alias, const kind what, const std::string &incident, const time_point now) {
    // A mail that was dropped for want of room stays out until there is
    // room. Queued again at once - by the next result of its alias, or the
    // next pass for a reminder - it would push out the next oldest, which
    // would come back the same way: the queue would turn over for as long as
    // it is full, with a warning and a count for every turn.
    if (queue_.size() >= opts_.max_queued && evicted_.count(alias) != 0) return;
    evicted_.erase(alias);
    queue_.push_back(item{alias, what, incident, 0, now, ++generation_, false});
    while (queue_.size() > opts_.max_queued) {
      const item &oldest = queue_.front();
      log(log_level::warning, std::string("dropped the ") + kind_name(oldest.what) + " mail for " + oldest.alias + ": more than " +
                                  std::to_string(opts_.max_queued) + " mails are waiting to be sent");
      ++stats_->dropped;
      evicted_.insert(oldest.alias);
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
  void update_queued() { stats_->queued = static_cast<long long>(queue_.size()) + (heartbeat_waiting_ ? 1 : 0); }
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
  stopwatch_function stopwatch_;

  mutable std::mutex mutex_;
  std::condition_variable wake_cv_;
  bool wake_ = false;
  bool stopping_ = false;
  // close() was called: no results are taken and the thread does not start.
  bool closed_ = false;
  // close() has saved for the last time: nothing is written any more.
  bool retired_ = false;
  std::map<std::string, entry> entries_;
  std::map<std::string, Payload> payloads_;
  std::deque<item> queue_;
  // The aliases whose mail was dropped from a full queue and is not back.
  std::set<std::string> evicted_;
  // Checks forgotten to make room since the last pass said so.
  unsigned long long forgotten_for_room_ = 0;
  unsigned long long incidents_forgotten_for_room_ = 0;
  // Removal mails that waited for room in the queue on the last pass.
  std::size_t removals_waiting_ = 0;
  unsigned long long generation_ = 0;
  // The heartbeat: when the next one is counted from, and the one waiting to
  // go out, if any.
  time_point last_heartbeat_;
  bool heartbeat_waiting_ = false;
  unsigned heartbeat_attempts_ = 0;
  time_point heartbeat_next_;

  std::shared_ptr<boost::thread> thread_;
};

}  // namespace notify
}  // namespace client
