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
// incident open). With the bounds as they are - 5000 checks, keys of 256
// bytes, 1 KiB kept - the state file of a target stays under 8 MiB (7.3 MiB
// measured, NotificationForget.WhatIsKeptIsBounded), and under 5 MiB when no
// incident is open.
//
// Time is the wall clock, which can move: a host that was suspended, or a
// clock stepped forward, would make every alias look silent for the time
// nobody was running. The thread notices that it woke far later than it asked
// to and does not count that time against the aliases (skip()). The time the
// agent was not running at all is not counted either: the state file says
// when it was saved, and load() moves the clocks on by the time since.
//
// Reminders are due on this thread's clock, not on the next result.
//
// The state is saved to `state_file` (written to a temporary file and renamed
// over it, so a crash leaves the old file or the new one), right after a mail
// went out, otherwise at most every `save_every`, and when the thread stops.
// A file that cannot be read is logged and ignored: the worst it costs is a
// problem mailed twice.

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

// The file name a target keeps its state under: `<prefix><name>.json`, with
// the target's name as it is where that is safe - lower case letters, digits,
// '.', '-' and '_', not starting with a '.'. Any other name has its other
// characters replaced by '_' and a hash of the name as written appended, so
// two targets never share a file: `ops team` and `ops_team` differ, and so do
// `Ops` and `ops` on a file system that ignores case.
inline std::string state_file_name(const std::string &prefix, const std::string &target) {
  std::string safe;
  bool as_written = !target.empty() && target[0] != '.';
  for (const char c : target) {
    const auto u = static_cast<unsigned char>(c);
    const bool lower = (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || c == '.' || c == '-' || c == '_';
    const bool upper = u >= 'A' && u <= 'Z';
    if (!lower) as_written = false;
    safe.push_back(lower || upper ? c : '_');
  }
  if (as_written) return prefix + safe + ".json";
  if (!safe.empty() && safe[0] == '.') safe[0] = '_';
  std::ostringstream ss;
  ss << prefix << safe << "~" << std::hex << fnv1a(target) << ".json";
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
  // What a send is timed with: it must not move with the wall clock.
  typedef std::function<std::chrono::steady_clock::time_point()> stopwatch_function;

  struct options {
    // For the log, and the thread's name.
    std::string name;
    policy rules;
    // Empty keeps the state in memory only.
    std::string state_file;
    std::size_t max_queued = 100;
    // The checks tracked at most. A new one past it makes room by
    // forgetting the one heard from longest ago that has no incident open
    // and no mail owed, or failing that the one heard from longest ago.
    std::size_t max_tracked = 5000;
    std::chrono::seconds first_retry{5};
    std::chrono::seconds max_retry{300};
    std::chrono::seconds save_every{30};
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
      dirty_ = true;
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
        dirty_ = true;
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

    bool sent_any = false;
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
        sent_any = true;
        const auto e = entries_.find(msg.alias);
        if (current && msg.what == kind::removed) {
          // Told: forgotten. A result that arrived during the send would have
          // cancelled the mail (and so made it no longer current): that
          // check is alive, and below its incident is closed by the mail
          // that did go out, so its next problem is a new one.
          forget(msg.alias);
          dirty_ = true;
          update_queued();
          continue;
        }
        if (e != entries_.end()) sent(e->second, msg.what, msg.told, msg.incident, at);
        if (current) queue_.erase(item);
        dirty_ = true;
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

    const bool save = dirty_ && !opts_.state_file.empty() && (sent_any || now - last_save_ >= opts_.save_every);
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
    if (dirty_ && !opts_.state_file.empty() && !save) next = (std::min)(next, last_save_ + opts_.save_every);
    // Removals waiting for room: the queue may have emptied in this pass.
    if (removals_waiting_ > 0) next = (std::min)(next, now + std::chrono::seconds(1));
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
      // Saved even when nothing changed, so the file says when the agent
      // stopped: the time until it starts again is not counted as silence.
      save = !opts_.state_file.empty() && (dirty_ || !entries_.empty());
    }
    if (save) save_now(clock_());
  }

  // Stops the thread for good and saves the state one last time: what the
  // owner does when it lets go of the notifier (an unload, a settings
  // reload). From the moment it is called observe() refuses results, so one
  // that raced the close is handed to the notifier that replaces this one
  // rather than kept where nothing will send or save it; and once it has
  // returned the state file is never written again, so whatever still holds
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
  // time the agent was down (time_stands_still()); a file that cannot be
  // read is logged and ignored.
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
      // Kept for removals this target no longer mails.
      if (!opts_.rules.notify_removed) {
        for (auto &kv : loaded) kv.second.kept.clear();
      }
      std::lock_guard<std::mutex> lock(mutex_);
      entries_ = std::move(loaded);
      // A file from a build with a larger bound, or edited by hand.
      make_room(opts_.max_tracked);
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
      // Closed and saved: the file belongs to the notifier that replaced
      // this one.
      if (retired_) return false;
      text = serialize(entries_, now);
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
    if (!entries_.empty()) dirty_ = true;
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
      dirty_ = true;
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
  bool dirty_ = false;
  time_point last_save_;

  std::mutex file_mutex_;
  bool save_failed_ = false;
  std::shared_ptr<boost::thread> thread_;
};

}  // namespace notify
}  // namespace client
