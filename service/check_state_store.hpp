// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <algorithm>
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/thread/mutex.hpp>
#include <chrono>
#include <client/notification_tracker.hpp>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <deque>
#include <memory>
#include <nscapi/nscapi_diagnostics_helper.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_submit.hpp>
#include <nscapi/protobuf/health.hpp>
#include <set>
#include <str/xtos.hpp>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "failed_check_store.hpp"

namespace nsclient {
namespace core {

// System health: one entry of current state per check that passes through the
// agent, and the worst of them as the overall status.
//
// The failed-check log (failed_check_store.hpp) is history: it never sees an
// OK result, so nothing in it recovers. Here every result counts, OK included,
// and an entry is overwritten by the check's next result.
//
// What is one check:
//
//   - An active check (plugin_manager::execute_query) is its command and its
//     arguments: `check_drive drive=c:` and `drive=d:` are two checks. So are
//     two calls that differ only in a threshold.
//   - A passive result (plugin_manager::send_notification) is its alias, or
//     its command when it has none.
//   - A scheduled check is seen on both paths, and is one check under the
//     schedule's alias. The Scheduler says so in the request header
//     (nscapi::health::check_name_key), and it is the query that counts: the
//     submission is only made for the statuses the schedule reports, so a
//     schedule with `report = critical` would never be seen to recover from
//     it. The submission says it has been counted (counted_key).
//   - A check another check runs (check_multi, an alias) is part of that check
//     and is not counted on its own.
//   - A denied query never ran, and a request for a command's help is not a
//     check: neither counts.
//   - A passive result that names another host as its source is relayed (an
//     NSCA server passing on what it received) and says nothing about this
//     one: it does not count.
//
// The overall status is the worst of all checks, in the order of
// client::notify::severity(): OK, WARNING, UNKNOWN, CRITICAL. An UNKNOWN is
// worse than a WARNING - nobody knows what the check would have said.
//
// A check that has been silent for `remove after` is taken to be removed and
// leaves the state, whatever it last said. That is the only thing that ends a
// check somebody ran once, and it can change the overall status with no check
// running, so prune() is called on a timer.
//
// When the overall status changes a transition is queued, and the core's
// scheduler turns it into an event (make_event) on its own thread: whoever
// listens never holds up the check that caused it.
//
// The rules are free functions over an entry and a time (namespace
// check_state), tested without a clock. The state of one check is
// client::notify::entry, the same one the clients' `notify = changes` keeps.
namespace check_state {

typedef client::notify::status status;

static constexpr std::size_t max_name_length = 256;
static constexpr std::size_t max_message_length = 512;
static constexpr std::size_t max_subject_length = 256;
static constexpr std::size_t max_arguments = 32;
static constexpr std::size_t max_argument_length = 256;
// How many failing checks an event names.
static constexpr std::size_t max_event_checks = 20;

constexpr const char *const degraded_event = "health:degraded";
constexpr const char *const restored_event = "health:restored";

// A point in time on both clocks. How long something has lasted is measured on
// the steady one: setting the clock forward an hour must not remove every
// check. The wall clock is only for telling a reader when.
struct moment {
  std::chrono::seconds steady{0};
  std::int64_t wall = 0;

  static moment now() {
    moment m;
    m.steady = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch());
    m.wall = static_cast<std::int64_t>(std::time(nullptr));
    return m;
  }
  // The tracker's own clock type, fed with steady time.
  client::notify::time_point point() const { return client::notify::time_point(steady); }
  std::int64_t seconds_since(const client::notify::time_point earlier) const {
    const std::int64_t s = std::chrono::duration_cast<std::chrono::seconds>(point() - earlier).count();
    return s > 0 ? s : 0;
  }
  std::int64_t wall_at(const client::notify::time_point earlier) const { return wall - seconds_since(earlier); }
};

// One result, as the store takes it.
struct observation {
  std::string key;
  std::string name;
  std::string command;
  bool passive = false;
  status result = status::unknown;
  std::string message;
  std::string subject;
  std::vector<std::string> arguments;
};

struct counts {
  std::size_t ok = 0;
  std::size_t warning = 0;
  std::size_t critical = 0;
  std::size_t unknown = 0;
  // New checks with fewer than `confirm` results.
  std::size_t pending = 0;

  std::size_t problems() const { return warning + critical + unknown; }
  std::size_t total() const { return ok + problems() + pending; }
};

inline status worst(const counts &c) {
  if (c.critical > 0) return status::critical;
  if (c.unknown > 0) return status::unknown;
  if (c.warning > 0) return status::warning;
  return status::ok;
}

// Which event a change of the overall status is worth.
enum class event { none, degraded, restored };
inline event decide_event(const status from, const status to) {
  if (from == to) return event::none;
  return to == status::ok ? event::restored : event::degraded;
}

inline client::notify::policy make_policy(const long long confirm, const std::chrono::seconds remove_after) {
  client::notify::policy p;
  p.notify = client::notify::mode::changes;
  p.confirm = confirm;
  p.forget_after = remove_after;
  return p;
}

// Take a result into account. The tracker ignores an UNKNOWN among a check's
// first results, since a mail about it would be noise after every restart; a
// status page has to show it.
inline void observe(client::notify::entry &e, const status s, const moment &now, const client::notify::policy &p) {
  if (e.seen_since_start < p.confirm) e.seen_since_start = p.confirm;
  client::notify::observe(e, s, now.point(), p);
}

inline bool is_removed(const client::notify::entry &e, const client::notify::policy &p, const moment &now) {
  return client::notify::is_forgotten(e, p, now.point());
}

inline bool is_failing(const client::notify::entry &e) { return e.current && client::notify::is_problem(e.current.value()); }

// The key of an active check. The arguments are only hashed: they can hold a
// credential, and the key has to tell two checks apart, not say what they are.
inline std::string active_key(const std::string &command, const google::protobuf::RepeatedPtrField<std::string> &arguments) {
  std::uint64_t hash = 14695981039346656037ull;  // FNV-1a
  const auto add = [&hash](const unsigned char c) {
    hash ^= c;
    hash *= 1099511628211ull;
  };
  for (const std::string &argument : arguments) {
    // The length first, so ["ab", "c"] and ["a", "bc"] differ.
    for (std::uint64_t n = argument.size(), i = 0; i < 8; ++i, n >>= 8) add(static_cast<unsigned char>(n & 0xff));
    for (const char c : argument) add(static_cast<unsigned char>(c));
  }
  char text[17];
  std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
  return "active\n" + boost::algorithm::to_lower_copy(command) + "\n" + text;
}
inline std::string named_key(const std::string &name) { return "named\n" + name; }

// Whether a result's source is another host. `source` is what the submission
// names, empty when it names none. A short name and a qualified one are the
// same host; a loopback is this one.
inline bool is_relayed(const std::string &source, const std::string &local_host) {
  using boost::algorithm::iequals;
  if (source.empty() || local_host.empty()) return false;
  if (iequals(source, local_host) || iequals(source, "localhost") || source == "127.0.0.1" || source == "::1") return false;
  const std::string::size_type source_dot = source.find('.');
  const std::string::size_type local_dot = local_host.find('.');
  if ((source_dot == std::string::npos) != (local_dot == std::string::npos)) {
    return !iequals(source.substr(0, source_dot), local_host.substr(0, local_dot));
  }
  return true;
}

inline std::string header_value(const PB::Common::Header &header, const std::string &key) {
  for (const PB::Common::KeyValue &kv : header.metadata()) {
    if (kv.key() == key) return kv.value();
  }
  return std::string();
}

// A call that asks what a command can do. It answers OK with the help text,
// and the web UI makes one for every command it shows.
inline bool is_help_request(const google::protobuf::RepeatedPtrField<std::string> &arguments) {
  if (arguments.empty() || arguments.size() > 2) return false;
  std::string key = arguments.Get(0).substr(0, arguments.Get(0).find('='));
  key.erase(0, (std::min)(key.find_first_not_of('-'), key.size()));
  return key == "help" || key == "help-pb" || key == "help-short" || key == "show-default";
}

// The first line of a check's output, redacted and capped.
inline std::string first_line(const PB::Commands::QueryResponseMessage::Response &response) {
  if (response.lines_size() == 0) return std::string();
  std::string text = response.lines(0).message();
  text = text.substr(0, text.find_first_of("\r\n"));
  text = nscapi::diagnostics::clip(text, failed_check_store::max_line_length);
  return nscapi::diagnostics::clip(failed_check_store::redact_message(text), max_message_length);
}

// The options worth showing: what `record arguments = safe` keeps, whatever
// the failed-check log itself is set to record.
inline std::vector<std::string> shown_arguments(const google::protobuf::RepeatedPtrField<std::string> &arguments) {
  google::protobuf::RepeatedPtrField<std::string> safe(arguments);
  failed_check_store::filter_safe_arguments(&safe);
  std::vector<std::string> out;
  for (const std::string &argument : safe) {
    if (out.size() >= max_arguments) break;
    out.push_back(nscapi::diagnostics::clip(argument, max_argument_length));
  }
  return out;
}

inline observation make_observation(const PB::Commands::QueryResponseMessage::Response &response) {
  observation o;
  o.result = client::notify::to_status(static_cast<int>(response.result()));
  o.message = first_line(response);
  return o;
}

// The checks an answered query is about. `nested` is whether the query was
// made from inside another one. Several commands can be asked for at once and
// answered in another order, so a result is paired with its request by name; a
// single request is paired with its result whatever the module called it.
inline std::vector<observation> from_query(const PB::Commands::QueryRequestMessage &request, const PB::Commands::QueryResponseMessage &response,
                                           const std::string &subject, const bool nested, const bool keep_arguments) {
  std::vector<observation> out;
  const std::string check_name = header_value(request.header(), nscapi::health::check_name_key);
  if (check_name.empty() && (nested || !header_value(request.header(), nscapi::health::nested_key).empty())) return out;

  std::set<std::string> denied;
  for (const PB::Common::KeyValue &kv : response.header().metadata()) {
    if (kv.key() == "nscp.query_denied") denied.insert(boost::algorithm::to_lower_copy(kv.value()));
  }
  const google::protobuf::RepeatedPtrField<std::string> no_arguments;
  std::vector<bool> used(static_cast<std::size_t>(request.payload_size()), false);
  for (const PB::Commands::QueryResponseMessage::Response &payload : response.payload()) {
    if (denied.count(boost::algorithm::to_lower_copy(payload.command())) > 0) continue;
    const google::protobuf::RepeatedPtrField<std::string> *arguments = &no_arguments;
    std::string command = payload.command();
    if (request.payload_size() == 1) {
      arguments = &request.payload(0).arguments();
      if (!request.payload(0).command().empty()) command = request.payload(0).command();
    } else {
      for (int i = 0; i < request.payload_size(); ++i) {
        if (used[static_cast<std::size_t>(i)] || !boost::algorithm::iequals(request.payload(i).command(), payload.command())) continue;
        used[static_cast<std::size_t>(i)] = true;
        arguments = &request.payload(i).arguments();
        break;
      }
    }
    if (command.empty()) command = request.header().command();
    if (command.empty() || is_help_request(*arguments)) continue;

    observation o = make_observation(payload);
    o.command = nscapi::diagnostics::clip(command, max_name_length);
    // One name is one check, so it cannot stand for a batch.
    const bool named = !check_name.empty() && request.payload_size() <= 1;
    o.name = named ? nscapi::diagnostics::clip(check_name, max_name_length) : o.command;
    o.key = named ? named_key(check_name) : active_key(command, *arguments);
    o.subject = nscapi::diagnostics::clip(subject, max_subject_length);
    if (keep_arguments) o.arguments = shown_arguments(*arguments);
    out.push_back(std::move(o));
  }
  return out;
}

// The checks a submission is about. The Scheduler's own submissions were
// counted when the check ran, before the source is looked at: a schedule can
// be told to report under any name.
inline std::vector<observation> from_submission(const PB::Commands::SubmitRequestMessage &request, const std::string &local_host) {
  std::vector<observation> out;
  if (!header_value(request.header(), nscapi::health::counted_key).empty()) return out;
  const std::string check_name = header_value(request.header(), nscapi::health::check_name_key);
  const std::string sender = nscapi::protobuf::functions::header_host(request.header());
  for (const PB::Commands::QueryResponseMessage::Response &payload : request.payload()) {
    const bool named = !check_name.empty() && request.payload_size() == 1;
    if (!named && is_relayed(payload.source().empty() ? sender : payload.source(), local_host)) continue;
    const std::string name = named ? check_name : payload.alias().empty() ? payload.command() : payload.alias();
    if (name.empty()) continue;
    observation o = make_observation(payload);
    o.passive = true;
    o.key = named_key(name);
    o.name = nscapi::diagnostics::clip(name, max_name_length);
    o.command = payload.command().empty() ? o.name : nscapi::diagnostics::clip(payload.command(), max_name_length);
    out.push_back(std::move(o));
  }
  return out;
}

// A change of the overall status, waiting to be told to whoever listens.
struct transition {
  status from = status::ok;
  status to = status::ok;
  // What changed it: "result" (a check reported) or "removed" (one stopped
  // reporting, or was pushed out), and which check that was; or "disabled"
  // (tracking was switched off while a check was failing).
  std::string reason;
  std::string check;
  std::uint64_t revision = 0;
  std::int64_t when = 0;
  // How long the previous status lasted.
  std::int64_t lasted = 0;
  counts tally;
  // The failing checks, worst first, at most max_event_checks.
  std::vector<std::pair<std::string, status> > failing;
};

// The failing checks in one line: "disk (CRITICAL), cpu (WARNING)".
inline std::string describe_failing(const transition &t) {
  std::string out;
  for (const auto &f : t.failing) {
    if (!out.empty()) out += ", ";
    out += f.first + " (" + client::notify::status_name(f.second) + ")";
  }
  if (t.tally.problems() > t.failing.size()) out += " and " + str::xtos(t.tally.problems() - t.failing.size()) + " more";
  return out;
}

inline std::string describe(const transition &t) {
  if (t.to == status::ok) {
    std::string out = "System is restored: no check is failing";
    if (t.reason == "removed" && !t.check.empty()) out += " (" + t.check + " is no longer reporting)";
    if (t.reason == "disabled") out += " (system health was switched off)";
    return out;
  }
  return "System is degraded: " + std::string(client::notify::status_name(t.to)) + ", " + str::xtos(t.tally.problems()) + " of " + str::xtos(t.tally.total()) +
         " checks failing: " + describe_failing(t);
}

inline PB::Commands::EventMessage make_event(const transition &t) {
  PB::Commands::EventMessage message;
  PB::Commands::EventMessage::Request *payload = message.add_payload();
  payload->set_event(decide_event(t.from, t.to) == event::restored ? restored_event : degraded_event);
  const auto add = [payload](const std::string &key, const std::string &value) {
    PB::Common::KeyValue *kv = payload->add_data();
    kv->set_key(key);
    kv->set_value(value);
  };
  add("status", client::notify::status_name(t.to));
  add("previous_status", client::notify::status_name(t.from));
  add("message", describe(t));
  add("reason", t.reason);
  add("check", t.check);
  add("failing", describe_failing(t));
  add("failing_count", str::xtos(t.tally.problems()));
  add("total_count", str::xtos(t.tally.total()));
  add("timestamp", str::xtos(t.when));
  add("previous_duration", str::xtos(t.lasted));
  add("revision", str::xtos(t.revision));
  return message;
}

}  // namespace check_state

// Thread safety: every member can be called from any thread. record() is on the
// path of every check, so what it stores is built by the caller and the lock is
// held for a lookup and a few moves.
class check_state_store {
 public:
  typedef check_state::moment moment;
  typedef check_state::observation observation;
  typedef check_state::transition transition;

  static constexpr std::size_t default_max_entries = 1000;
  static constexpr std::size_t max_max_entries = 10000;
  static constexpr long long default_remove_after = 60 * 60;
  static constexpr long long max_confirm = 1000;
  // Changes nobody has collected yet. They are collected every few seconds, so
  // this only fills in a process that never does (a one-shot `nscp client`).
  static constexpr std::size_t max_pending_transitions = 100;

  struct options {
    bool enabled = true;
    // 0 never removes a check: only max_entries does.
    std::chrono::seconds remove_after{default_remove_after};
    std::size_t max_entries = default_max_entries;
    // Results in a row before a status counts.
    long long confirm = 1;
    // Whether the options that describe a check are kept with it. Not a
    // setting of its own: off when the failed-check log records none.
    bool keep_arguments = true;
    // This host's name, for telling a relayed result.
    std::string local_host;
  };

  // The overall picture without the checks: cheap, for a caller that only
  // reports it onwards (a fleet state report can compare `revision` with the
  // one it last sent).
  struct summary {
    bool enabled = true;
    check_state::status status = check_state::status::ok;
    std::int64_t since = 0;
    std::int64_t duration = 0;
    std::uint64_t revision = 0;
    std::uint64_t dropped = 0;
    check_state::counts tally;
  };

  explicit check_state_store(const moment &now = moment::now()) : overall_since_(now.point()) {}

  // Apply a configuration, at boot and on every reload: what is tracked stays
  // as it is, except that a lowered cap trims it and disabling empties it.
  // Out-of-range values are clamped.
  void configure(const options &value, const moment &now = moment::now()) {
    options clamped = value;
    clamped.max_entries = (std::min)(std::max<std::size_t>(clamped.max_entries, 1), max_max_entries);
    clamped.confirm = (std::min)((std::max)(clamped.confirm, 1ll), max_confirm);
    clamped.remove_after = (std::min)((std::max)(clamped.remove_after, std::chrono::seconds(0)), client::notify::longest_time());
    boost::unique_lock<boost::mutex> lock(mutex_);
    const bool switched = options_.enabled != clamped.enabled;
    options_ = clamped;
    policy_ = check_state::make_policy(options_.confirm, options_.remove_after);
    if (!options_.enabled) {
      if (switched) ++revision_;
      entries_.clear();
      tally_ = check_state::counts();
      // Whoever was told the system is degraded is told that it is over: with
      // nothing tracked, nothing will ever report the recovery. What is
      // already queued stays queued for the same reason.
      refresh_locked("disabled", std::string(), now);
      overall_since_ = now.point();
      return;
    }
    if (switched) ++revision_;
    std::string last;
    while (entries_.size() > options_.max_entries) last = evict_locked(oldest_locked(true));
    refresh_locked("removed", last, now);
  }

  options get_options() const {
    boost::unique_lock<boost::mutex> lock(mutex_);
    return options_;
  }

  // Take one result into account.
  void record(observation o, const moment &now = moment::now()) {
    boost::unique_lock<boost::mutex> lock(mutex_);
    if (!options_.enabled || o.key.empty()) return;
    entry_map::iterator it = entries_.find(o.key);
    if (it == entries_.end()) {
      if (entries_.size() >= options_.max_entries && !make_room_locked(client::notify::is_problem(o.result))) return;
      it = entries_.emplace(o.key, record_type()).first;
      it->second.id = ++last_id_;
      ++slot(tally_, it->second.track);
      ++revision_;
    }
    record_type &r = it->second;
    const boost::optional<check_state::status> before = r.track.current;
    --slot(tally_, r.track);
    check_state::observe(r.track, o.result, now, policy_);
    ++slot(tally_, r.track);
    if (r.track.current != before) ++revision_;

    r.name.swap(o.name);
    r.command.swap(o.command);
    r.subject.swap(o.subject);
    r.arguments.swap(o.arguments);
    r.passive = o.passive;
    r.latest = o.result;
    // The text goes with the status that is shown, not with one still waiting
    // to be confirmed.
    if (!r.track.current || r.track.current.value() == o.result) r.message.swap(o.message);
    refresh_locked("result", r.name, now);
  }

  // Drop the checks that have been silent for too long. Returns how many.
  std::size_t prune(const moment &now = moment::now()) {
    boost::unique_lock<boost::mutex> lock(mutex_);
    std::size_t removed = 0;
    std::string last;
    for (entry_map::iterator it = entries_.begin(); it != entries_.end();) {
      if (!check_state::is_removed(it->second.track, policy_, now)) {
        ++it;
        continue;
      }
      // Named in the event: of several, a failing one is what changed anything.
      if (last.empty() || check_state::is_failing(it->second.track)) last = it->second.name;
      --slot(tally_, it->second.track);
      it = entries_.erase(it);
      ++removed;
    }
    if (removed > 0) ++revision_;
    refresh_locked("removed", last, now);
    return removed;
  }

  // The changes of the overall status since the last call, oldest first.
  std::vector<transition> take_transitions() {
    boost::unique_lock<boost::mutex> lock(mutex_);
    std::vector<transition> out(std::make_move_iterator(pending_.begin()), std::make_move_iterator(pending_.end()));
    pending_.clear();
    return out;
  }

  // Moves when a check changes status, appears or is removed, never because
  // one merely reported again.
  std::uint64_t get_revision() const {
    boost::unique_lock<boost::mutex> lock(mutex_);
    return revision_;
  }

  summary get_summary(const moment &now = moment::now()) const {
    boost::unique_lock<boost::mutex> lock(mutex_);
    return summary_locked(now);
  }

  // The failing checks, or all of them, worst first and then by name, and the
  // overall picture they belong to.
  std::vector<PB::Health::CheckState> list(const bool include_ok, summary &overall, const moment &now = moment::now()) const {
    std::vector<PB::Health::CheckState> out;
    {
      boost::unique_lock<boost::mutex> lock(mutex_);
      overall = summary_locked(now);
      for (const entry_map::value_type &e : entries_) {
        if (include_ok || check_state::is_failing(e.second.track)) out.push_back(render(e.second, now));
      }
    }
    std::sort(out.begin(), out.end(), [](const PB::Health::CheckState &a, const PB::Health::CheckState &b) {
      const int sa = a.confirmed() ? severity(a) : -1, sb = b.confirmed() ? severity(b) : -1;
      if (sa != sb) return sa > sb;
      if (a.name() != b.name()) return a.name() < b.name();
      return a.id() < b.id();
    });
    return out;
  }

 private:
  struct record_type {
    std::uint64_t id = 0;
    client::notify::entry track;
    std::string name;
    std::string command;
    std::string subject;
    std::string message;
    std::vector<std::string> arguments;
    bool passive = false;
    check_state::status latest = check_state::status::unknown;
  };
  typedef std::unordered_map<std::string, record_type> entry_map;

  static int severity(const PB::Health::CheckState &c) { return client::notify::severity(client::notify::to_status(static_cast<int>(c.status()))); }

  static std::size_t &slot(check_state::counts &tally, const client::notify::entry &e) {
    if (!e.current) return tally.pending;
    switch (e.current.value()) {
      case check_state::status::ok:
        return tally.ok;
      case check_state::status::warning:
        return tally.warning;
      case check_state::status::critical:
        return tally.critical;
      default:
        return tally.unknown;
    }
  }

  static PB::Health::CheckState render(const record_type &r, const moment &now) {
    PB::Health::CheckState c;
    const client::notify::entry &t = r.track;
    c.set_id(r.id);
    c.set_name(r.name);
    c.set_command(r.command);
    c.set_kind(r.passive ? PB::Health::CheckState::PASSIVE : PB::Health::CheckState::ACTIVE);
    c.set_confirmed(static_cast<bool>(t.current));
    c.set_status(static_cast<PB::Common::ResultCode>(t.current ? t.current.value() : r.latest));
    c.set_changed(static_cast<bool>(t.previous));
    if (t.previous) c.set_previous(static_cast<PB::Common::ResultCode>(t.previous.value()));
    const client::notify::time_point since = t.current ? t.since : t.candidate_since;
    c.set_since(now.wall_at(since));
    c.set_duration(now.seconds_since(since));
    c.set_last_seen(now.wall_at(t.last_seen));
    c.set_age(now.seconds_since(t.last_seen));
    c.set_message(r.message);
    c.set_subject(r.subject);
    for (const std::string &argument : r.arguments) c.add_arguments(argument);
    return c;
  }

  summary summary_locked(const moment &now) const {
    summary s;
    s.enabled = options_.enabled;
    s.status = overall_;
    s.since = now.wall_at(overall_since_);
    s.duration = now.seconds_since(overall_since_);
    s.revision = revision_;
    s.dropped = dropped_;
    s.tally = tally_;
    return s;
  }

  // The check heard from longest ago: of those that are not failing, or - when
  // there is none and `any` is set - of all of them.
  entry_map::iterator oldest_locked(const bool any) {
    entry_map::iterator healthy = entries_.end(), oldest = entries_.end();
    for (entry_map::iterator it = entries_.begin(); it != entries_.end(); ++it) {
      entry_map::iterator &best = check_state::is_failing(it->second.track) ? oldest : healthy;
      if (best == entries_.end() || it->second.track.last_seen < best->second.track.last_seen) best = it;
    }
    return healthy != entries_.end() || !any ? healthy : oldest;
  }

  std::string evict_locked(const entry_map::iterator it) {
    if (it == entries_.end()) return std::string();
    const std::string name = it->second.name;
    --slot(tally_, it->second.track);
    entries_.erase(it);
    ++dropped_;
    ++revision_;
    return name;
  }

  // A failure is never given up for a check that is fine: whoever invents
  // check names can at most push out other failures with failures.
  bool make_room_locked(const bool for_problem) {
    const entry_map::iterator victim = oldest_locked(for_problem);
    if (victim == entries_.end()) {
      ++dropped_;
      return false;
    }
    evict_locked(victim);
    return true;
  }

  // Work out the overall status again, and queue the change if it moved.
  void refresh_locked(const char *reason, const std::string &check, const moment &now) {
    const check_state::status next = check_state::worst(tally_);
    if (next == overall_) return;
    transition t;
    t.from = overall_;
    t.to = next;
    t.reason = reason;
    t.check = check;
    t.revision = revision_;
    t.when = now.wall;
    t.lasted = now.seconds_since(overall_since_);
    t.tally = tally_;
    for (const entry_map::value_type &e : entries_) {
      if (check_state::is_failing(e.second.track)) t.failing.emplace_back(e.second.name, e.second.track.current.value());
    }
    std::sort(t.failing.begin(), t.failing.end(),
              [](const std::pair<std::string, check_state::status> &a, const std::pair<std::string, check_state::status> &b) {
                const int sa = client::notify::severity(a.second), sb = client::notify::severity(b.second);
                return sa != sb ? sa > sb : a.first < b.first;
              });
    if (t.failing.size() > check_state::max_event_checks) t.failing.resize(check_state::max_event_checks);
    overall_ = next;
    overall_since_ = now.point();
    if (pending_.size() >= max_pending_transitions) pending_.pop_front();
    pending_.push_back(std::move(t));
  }

  mutable boost::mutex mutex_;
  options options_;
  client::notify::policy policy_ = check_state::make_policy(1, std::chrono::seconds(default_remove_after));
  entry_map entries_;
  check_state::counts tally_;
  check_state::status overall_ = check_state::status::ok;
  client::notify::time_point overall_since_;
  std::deque<transition> pending_;
  std::uint64_t revision_ = 0;
  std::uint64_t last_id_ = 0;
  std::uint64_t dropped_ = 0;
};
typedef std::shared_ptr<check_state_store> check_state_store_instance;

}  // namespace core
}  // namespace nsclient
