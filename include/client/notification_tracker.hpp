// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// Which results a client sends, when it sends only changes.
//
// A client sends every result it is handed (notify = all), which for mail is
// one message per check per interval. With notify = changes it keeps, per
// alias, what the check has been doing and what the recipient was last told,
// and sends:
//
//   problem    the check has been in a problem status for `confirm` results,
//              and no incident is open: an incident starts
//   change     an incident is open and the check is now in another problem
//              status (WARNING to CRITICAL, or back)
//   recovery   an incident is open and the check is OK again: it ends
//   reminder   an incident is open, nothing changed, and `remind every` has
//              passed since the last mail
//   removed    the check has been silent for `forget after` and is no
//              longer tracked, whatever it last said (only with `notify
//              removed`): in the incident's thread when one is open, a mail
//              of its own otherwise
//
// and, about the target rather than one check:
//
//   heartbeat  `heartbeat` has passed since the last heartbeat went out (or,
//              when none has, since the target started with nothing saved):
//              how many checks are tracked, and the incidents open. With
//              changes only, a healthy host and a dead agent both send
//              nothing; a heartbeat that does not arrive is what tells them
//              apart (heartbeat_due(), summarize()).
//
// The rules, in the order they apply to a result:
//
//   - The first `confirm` results after the agent started (or after the
//     alias was first seen) are not counted when they are UNKNOWN: a check
//     that needs a second sample says UNKNOWN once after every restart.
//   - A status counts once it has been seen `confirm` times in a row. A
//     result in the counted status resets a status that was being counted,
//     so a check that flaps faster than that sends nothing.
//   - A problem counts, too, once `confirm` results in a row were problems
//     at or above `minimum status`, whichever problems they were: a check
//     alternating between WARNING and CRITICAL opens an incident, in the
//     status of the result that confirmed it. A result below the minimum
//     (a WARNING with minimum status = critical) breaks that run. Inside an
//     incident a change of severity still needs `confirm` results of the
//     new status, so the same alternation sends no change mails.
//   - The first counted status of an alias is compared with OK: an alias
//     that starts OK sends nothing, one that starts in a problem opens an
//     incident.
//   - A problem below `minimum status` opens no incident. Once one is open,
//     every status change is a change until OK ends it, so a recovery is
//     only ever sent for a problem that was sent.
//   - What the recipient was told moves only when a mail went out
//     (notification_queue.hpp): a mail lost to an outage is still owed.
//   - Nothing depends on how often a check reports: checks run every few
//     seconds or once a week, and the gap between two results says nothing
//     about the next one. An alias that has been silent for longer than
//     `forget after` counts as removed and is forgotten (never, with 0).
//     With `notify removed` every check is mailed about once more first, as
//     `removed`, whatever it last said; without it, one with an incident
//     open is forgotten with a warning in the log. Either way no recovery is
//     sent for it.
//   - Time the agent was not running does not count as silence: what is
//     saved carries the time it was saved, and what is read back has its
//     clocks moved on by the time the agent was down (time_stands_still()).
//
// The decisions are free functions over an `entry` and the time, so they are
// tested without a clock, a thread or a file.

#include <algorithm>
#include <boost/json.hpp>
#include <boost/optional.hpp>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <map>
#include <notification/document.hpp>
#include <stdexcept>
#include <str/format.hpp>
#include <string>
#include <vector>

namespace client {
namespace notify {

typedef std::chrono::system_clock clock_type;
typedef clock_type::time_point time_point;

enum class mode { all, changes };

// Nagios codes, so a PB::Common::ResultCode converts by value.
enum class status { ok = 0, warning = 1, critical = 2, unknown = 3 };

enum class kind { none, problem, reminder, recovery, change, removed, heartbeat };

inline const char *kind_name(const kind k) {
  switch (k) {
    case kind::problem:
      return "problem";
    case kind::reminder:
      return "reminder";
    case kind::recovery:
      return "recovery";
    case kind::change:
      return "change";
    case kind::removed:
      return "removed";
    case kind::heartbeat:
      return "heartbeat";
    default:
      return "none";
  }
}

inline status to_status(const int code) {
  if (code == 0) return status::ok;
  if (code == 1) return status::warning;
  if (code == 2) return status::critical;
  return status::unknown;
}

inline const char *status_name(const status s) {
  switch (s) {
    case status::ok:
      return "OK";
    case status::warning:
      return "WARNING";
    case status::critical:
      return "CRITICAL";
    default:
      return "UNKNOWN";
  }
}

// How bad a status is, for `minimum status`: an UNKNOWN is worse than a
// WARNING (nobody knows what the check would have said) and not as bad as a
// CRITICAL.
inline int severity(const status s) {
  switch (s) {
    case status::ok:
      return 0;
    case status::warning:
      return 1;
    case status::unknown:
      return 2;
    default:
      return 3;
  }
}

inline bool is_problem(const status s) { return s != status::ok; }

inline std::string lower(std::string v) {
  for (char &c : v) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
  return v;
}

inline boost::optional<status> parse_status(const std::string &value) {
  const std::string v = lower(value);
  if (v == "ok") return status::ok;
  if (v == "warning" || v == "warn") return status::warning;
  if (v == "critical" || v == "crit") return status::critical;
  if (v == "unknown") return status::unknown;
  return boost::none;
}

// How long a check may be silent before it counts as removed, when the
// target does not say: two days, so a daily check that misses one run is
// still the same check.
inline std::chrono::seconds default_forget_after() { return std::chrono::hours(48); }

// The longest `remind every`, `forget after` or `heartbeat` taken as written. The clock
// counts in units far smaller than a second, and a time of a few hundred
// years does not fit it: compared with one, every check would count as
// silent for too long. Ten years is as good as never.
inline std::chrono::seconds longest_time() { return std::chrono::hours(24 * 3660); }

struct policy {
  mode notify = mode::all;
  long long confirm = 1;
  std::chrono::seconds remind_every{0};
  status minimum = status::warning;
  // 0 never forgets: only the bound on the checks tracked does.
  std::chrono::seconds forget_after = default_forget_after();
  bool notify_removed = false;
  // How often the target mails a summary of itself; 0 never. Only with
  // notify = changes.
  std::chrono::seconds heartbeat{0};

  bool tracks() const { return notify == mode::changes; }
  bool operator==(const policy &o) const {
    return notify == o.notify && confirm == o.confirm && remind_every == o.remind_every && minimum == o.minimum && forget_after == o.forget_after &&
           notify_removed == o.notify_removed && heartbeat == o.heartbeat;
  }
  bool operator!=(const policy &o) const { return !(*this == o); }
};

// The seven target keys as written, into a policy. A value that does not
// parse keeps that key's default and says so in `problems`: a typo in
// `notify` must not leave a target silent, so it reads as `all`.
inline policy parse_policy(const std::string &notify, const std::string &confirm, const std::string &remind_every, const std::string &minimum,
                           const std::string &forget_after, const std::string &notify_removed, const std::string &heartbeat, std::string &problems) {
  policy p;
  const auto complain = [&problems](const std::string &what) {
    if (!problems.empty()) problems += "; ";
    problems += what;
  };
  const std::string n = lower(notify);
  if (n == "changes")
    p.notify = mode::changes;
  else if (!n.empty() && n != "all")
    complain("notify = " + notify + " is neither all nor changes; using all");
  if (!confirm.empty()) {
    try {
      const long long c = std::stoll(confirm);
      if (c < 1) throw std::out_of_range("confirm");
      p.confirm = c;
    } catch (const std::exception &) {
      complain("confirm = " + confirm + " is not a number of results (1 or more); using 1");
    }
  }
  if (!remind_every.empty()) {
    try {
      p.remind_every = std::chrono::seconds(str::format::stox_as_time_sec<long long>(remind_every, "s"));
      if (p.remind_every > longest_time()) {
        p.remind_every = longest_time();
        complain("remind every = " + remind_every + " is longer than 10 years; using 10 years");
      }
    } catch (const std::exception &) {
      complain("remind every = " + remind_every + " is not a time (4h, 30m, 0); reminders are off");
    }
  }
  if (!minimum.empty()) {
    const boost::optional<status> m = parse_status(minimum);
    if (!m || m.value() == status::ok)
      complain("minimum status = " + minimum + " is not warning, unknown or critical; using warning");
    else
      p.minimum = m.value();
  }
  if (!forget_after.empty()) {
    try {
      const long long seconds = str::format::stox_as_time_sec<long long>(forget_after, "s");
      if (seconds < 0) throw std::out_of_range("forget after");
      p.forget_after = std::chrono::seconds(seconds);
      if (p.forget_after > longest_time()) {
        p.forget_after = longest_time();
        complain("forget after = " + forget_after + " is longer than 10 years; using 10 years (0 never forgets)");
      }
    } catch (const std::exception &) {
      complain("forget after = " + forget_after + " is not a time (48h, 7d, 0); using 48h");
    }
  }
  if (!notify_removed.empty()) {
    const std::string r = lower(notify_removed);
    if (r == "true" || r == "1" || r == "yes" || r == "on")
      p.notify_removed = true;
    else if (r != "false" && r != "0" && r != "no" && r != "off")
      complain("notify removed = " + notify_removed + " is neither true nor false; using false");
  }
  if (!heartbeat.empty()) {
    try {
      const long long seconds = str::format::stox_as_time_sec<long long>(heartbeat, "s");
      if (seconds < 0) throw std::out_of_range("heartbeat");
      p.heartbeat = std::chrono::seconds(seconds);
      if (p.heartbeat > longest_time()) {
        p.heartbeat = longest_time();
        complain("heartbeat = " + heartbeat + " is longer than 10 years; using 10 years");
      }
    } catch (const std::exception &) {
      complain("heartbeat = " + heartbeat + " is not a time (24h, 7d, 0); no heartbeat is sent");
    }
    // A target that mails every result already says it is alive with every
    // mail, and has no notifier to send one from.
    if (p.heartbeat.count() > 0 && !p.tracks()) {
      complain("heartbeat = " + heartbeat + " is ignored: heartbeat needs notify = changes");
      p.heartbeat = std::chrono::seconds(0);
    }
  }
  return p;
}

// The six keys before `heartbeat`, without one.
inline policy parse_policy(const std::string &notify, const std::string &confirm, const std::string &remind_every, const std::string &minimum,
                           const std::string &forget_after, const std::string &notify_removed, std::string &problems) {
  return parse_policy(notify, confirm, remind_every, minimum, forget_after, notify_removed, std::string(), problems);
}

// The first four keys alone, the other two at their defaults.
inline policy parse_policy(const std::string &notify, const std::string &confirm, const std::string &remind_every, const std::string &minimum,
                           std::string &problems) {
  return parse_policy(notify, confirm, remind_every, minimum, std::string(), std::string(), std::string(), problems);
}

// One alias of one target.
struct entry {
  // What the check has been doing. `current` is the counted status, unset
  // until one has been counted.
  boost::optional<status> current;
  boost::optional<status> previous;
  time_point since;
  long long count = 0;
  boost::optional<status> candidate;
  long long candidate_count = 0;
  time_point candidate_since;
  // Results in a row that were a problem at or above `minimum status`,
  // whichever problem each was, and when the first of them arrived: what
  // opens an incident for a check that alternates between WARNING and
  // CRITICAL.
  long long streak = 0;
  time_point streak_since;
  time_point last_seen;
  // Results since this process started tracking the alias. Not saved: it is
  // what "after a restart" means.
  long long seen_since_start = 0;

  // What the recipient was told: engaged while an incident is open.
  boost::optional<status> notified;
  std::string incident;
  time_point last_sent;

  // What the client keeps of the latest result (notifier::options::keep), so
  // a `removed` mail can be sent after a restart that lost the result
  // itself. Only set for a target that mails removals, and bounded by the
  // notifier (kept_bytes, kept_bytes_open).
  std::string kept;
};

// Silent for longer than `forget after`: the check counts as removed.
inline bool is_forgotten(const entry &e, const policy &p, const time_point now) { return p.forget_after.count() > 0 && now - e.last_seen > p.forget_after; }

// Whether a check that is forgotten is owed a `removed` mail: every check is,
// when the target asks for them - one that was OK, one whose problem was
// never mailed, one with an incident open. The state tracks them all, and
// "it stopped reporting" is news whatever it said last.
inline bool removal_owed(const entry &, const policy &p) { return p.notify_removed; }

// The incident a `removed` mail threads on: the open one, or none (a mail of
// its own) when the recipient was never told of a problem.
inline std::string removal_thread(const entry &e) { return e.notified ? e.incident : std::string(); }

// The status a check was last in, for a `removed` mail: the counted one, or
// while none was counted yet the one being counted.
inline boost::optional<status> last_status(const entry &e) { return e.current ? e.current : e.candidate; }

// Take a result into account. False when the result was not counted (an
// UNKNOWN right after a restart).
inline bool qualifies(const status s, const policy &p) { return is_problem(s) && severity(s) >= severity(p.minimum); }

inline bool observe(entry &e, const status s, const time_point now, const policy &p) {
  ++e.seen_since_start;
  e.last_seen = now;
  if (s == status::unknown && e.seen_since_start <= p.confirm) return false;
  if (qualifies(s, p)) {
    if (e.streak++ == 0) e.streak_since = now;
  } else {
    e.streak = 0;
  }
  if (e.current && e.current.value() == s) {
    ++e.count;
    e.candidate.reset();
    e.candidate_count = 0;
    return true;
  }
  if (e.candidate && e.candidate.value() == s) {
    ++e.candidate_count;
  } else {
    e.candidate = s;
    e.candidate_count = 1;
    e.candidate_since = now;
  }
  if (e.candidate_count >= p.confirm) {
    e.previous = e.current;
    e.current = s;
    e.since = e.candidate_since;
    e.count = e.candidate_count;
    e.candidate.reset();
    e.candidate_count = 0;
  } else if (!e.notified && e.streak >= p.confirm && !(e.current && qualifies(e.current.value(), p))) {
    // Not yet a problem worth a mail, but `confirm` results in a row have
    // been: a check alternating between WARNING and CRITICAL is a problem,
    // even though neither status was seen `confirm` times in a row. It
    // counts in the status of this result, the one the mail shows.
    // Only while no incident is open: inside one, a change of status needs
    // `confirm` results of its own, whatever the status it leaves.
    e.previous = e.current;
    e.current = s;
    e.since = e.streak_since;
    e.count = e.streak;
    e.candidate.reset();
    e.candidate_count = 0;
  }
  return true;
}

// The mail the recipient is owed, reminders aside.
inline kind wanted(const entry &e, const policy &p) {
  if (!e.current) return kind::none;
  const status c = e.current.value();
  if (!e.notified) return is_problem(c) && severity(c) >= severity(p.minimum) ? kind::problem : kind::none;
  if (c == status::ok) return kind::recovery;
  if (c != e.notified.value()) return kind::change;
  return kind::none;
}

inline bool reminder_due(const entry &e, const policy &p, const time_point now) {
  if (p.remind_every.count() <= 0 || !e.notified || !e.current) return false;
  if (e.current.value() != e.notified.value()) return false;
  return now - e.last_sent >= p.remind_every;
}

// A mail of kind `k`, telling the recipient the check is in `told`, went out.
inline void sent(entry &e, const kind k, const status told, const std::string &incident, const time_point now) {
  e.last_sent = now;
  if (k == kind::problem) {
    e.notified = told;
    e.incident = incident;
  } else if (k == kind::change) {
    e.notified = told;
  } else if (k == kind::recovery || k == kind::removed) {
    // A removed check is told about once, and that ends its incident.
    e.notified.reset();
    e.incident.clear();
  }
}

inline std::time_t to_time_t(const time_point t) { return clock_type::to_time_t(t); }

// The document fields of a mail of kind `k` about this entry. A `removed`
// mail is about the silence: `previous` is the status the check was last in,
// `duration` how long it has been silent, and there is no `since` or `count`
// (the mail's status, UNKNOWN, did not begin with a result).
inline notification::state describe(const entry &e, const kind k, const std::string &incident, const time_point now) {
  notification::state st;
  st.kind = kind_name(k);
  if (k == kind::removed) {
    const boost::optional<status> last = last_status(e);
    if (last) st.previous = status_name(last.value());
    st.duration = notification::format_duration(std::chrono::duration_cast<std::chrono::seconds>(now - e.last_seen).count());
    st.incident = incident;
    return st;
  }
  if (e.previous) st.previous = status_name(e.previous.value());
  if (e.current) {
    st.since = notification::format_local_time(to_time_t(e.since));
    st.duration = notification::format_duration(std::chrono::duration_cast<std::chrono::seconds>(now - e.since).count());
    st.count = e.count;
  }
  st.incident = incident;
  return st;
}

// --- the heartbeat -------------------------------------------------------------
//
// A summary of the target, mailed every `heartbeat`: it says the agent is
// alive, and what is wrong as far as the recipient was told. It is about no
// check in particular and in no incident's thread. When it is due is counted
// from `from`: when the last heartbeat went out, or when the target first
// started with no saved state (so none is sent at start-up, or by a settings
// reload, which saves and reads the state back).

inline bool heartbeat_due(const policy &p, const time_point from, const time_point now) {
  if (!p.tracks() || p.heartbeat.count() <= 0 || from == time_point()) return false;
  return now - from >= p.heartbeat;
}

// One open incident, as a heartbeat lists it: the status the recipient was
// told, and since when the check has been in it - unset when the check has
// moved on and the mail that says so has not gone out yet.
struct heartbeat_line {
  std::string alias;
  status told = status::ok;
  boost::optional<time_point> since;
};

struct heartbeat_summary {
  // Checks tracked, and of them those with an incident open.
  std::size_t checks = 0;
  std::size_t open = 0;
  // The worst status among the open incidents; OK with none open.
  status worst = status::ok;
  // The open incidents, worst first and then by name, at most the number
  // summarize() was given; `more` is how many were left out.
  std::vector<heartbeat_line> incidents;
  std::size_t more = 0;
};

// How many open incidents a heartbeat lists before it says "and N more".
inline std::size_t heartbeat_lines() { return 20; }

inline heartbeat_summary summarize(const std::map<std::string, entry> &entries, const std::size_t max_lines = heartbeat_lines()) {
  heartbeat_summary s;
  s.checks = entries.size();
  std::vector<heartbeat_line> open;
  for (const auto &kv : entries) {
    const entry &e = kv.second;
    // Only what the recipient was told of: a problem not confirmed yet, or
    // below `minimum status`, was never mailed and is not an incident.
    if (!e.notified) continue;
    heartbeat_line line;
    line.alias = kv.first;
    line.told = e.notified.value();
    if (e.current && e.current.value() == line.told) line.since = e.since;
    if (severity(line.told) > severity(s.worst)) s.worst = line.told;
    open.push_back(line);
  }
  s.open = open.size();
  // Stable: the map already has them by name.
  std::stable_sort(open.begin(), open.end(), [](const heartbeat_line &a, const heartbeat_line &b) { return severity(a.told) > severity(b.told); });
  if (open.size() > max_lines) {
    s.more = open.size() - max_lines;
    open.resize(max_lines);
  }
  s.incidents = std::move(open);
  return s;
}

// "12 checks, 1 problem": what the built-in heartbeat subject says.
inline std::string summary_text(const heartbeat_summary &s) {
  std::string out = std::to_string(s.checks) + (s.checks == 1 ? " check, " : " checks, ");
  if (s.open == 0) return out + "no problems";
  return out + std::to_string(s.open) + (s.open == 1 ? " problem" : " problems");
}

// The document fields of a heartbeat mail: kind, the counts and the open
// incidents. No incident: it threads on nothing.
inline notification::state describe_heartbeat(const heartbeat_summary &s, const std::chrono::seconds every, const time_point now) {
  notification::state st;
  st.kind = kind_name(kind::heartbeat);
  st.checks = static_cast<long long>(s.checks);
  st.problems = static_cast<long long>(s.open);
  st.summary = summary_text(s);
  st.every = notification::format_duration(every.count());
  st.more = static_cast<long long>(s.more);
  for (const heartbeat_line &l : s.incidents) {
    notification::incident_line line;
    line.alias = l.alias;
    line.status = status_name(l.told);
    if (l.since) {
      line.since = notification::format_local_time(to_time_t(l.since.value()));
      line.duration = notification::format_duration(std::chrono::duration_cast<std::chrono::seconds>(now - l.since.value()).count());
    }
    st.open.push_back(line);
  }
  return st;
}

// --- saved state -------------------------------------------------------------
//
// One JSON object per target: {"version": 1, "saved_at": <when>,
// "last_heartbeat": <when>, "aliases": {"<alias>": {...}}}, times as seconds
// since the epoch. last_heartbeat is only there for a target with a heartbeat,
// and is when the next one is counted from. What is saved is
// what survives a restart; seen_since_start is deliberately not in it. A file
// written before saved_at existed, or with the `interval` an older build
// kept, reads the same way: the interval is ignored, and no saved_at shifts
// nothing.

// `text` as valid UTF-8: every byte that does not start a well-formed
// sequence (RFC 3629: no overlong forms, no surrogates, nothing past
// U+10FFFF) becomes '?'. The state file is JSON, which is UTF-8: Boost.JSON
// writes whatever bytes it is given and then refuses to read the file back,
// so one alias cut in the middle of a character, or printed in a legacy code
// page, would cost the state of every check of the target.
inline std::string utf8_safe(const std::string &text) {
  std::string out;
  out.reserve(text.size());
  const std::size_t n = text.size();
  for (std::size_t i = 0; i < n;) {
    const auto b = [&text](const std::size_t at) { return static_cast<unsigned char>(text[at]); };
    const unsigned char c = b(i);
    std::size_t len = 0;
    unsigned char lo = 0x80, hi = 0xBF;
    if (c < 0x80) {
      len = 1;
    } else if (c >= 0xC2 && c <= 0xDF) {
      len = 2;
    } else if (c >= 0xE0 && c <= 0xEF) {
      len = 3;
      if (c == 0xE0) lo = 0xA0;
      if (c == 0xED) hi = 0x9F;
    } else if (c >= 0xF0 && c <= 0xF4) {
      len = 4;
      if (c == 0xF0) lo = 0x90;
      if (c == 0xF4) hi = 0x8F;
    }
    bool ok = len > 0 && i + len <= n;
    for (std::size_t k = 1; ok && k < len; ++k) {
      const unsigned char cc = b(i + k);
      ok = k == 1 ? (cc >= lo && cc <= hi) : (cc >= 0x80 && cc <= 0xBF);
    }
    if (ok) {
      out.append(text, i, len);
      i += len;
    } else {
      out.push_back('?');
      ++i;
    }
  }
  return out;
}

// At most `max` bytes of `text`, not ending in the middle of a character.
inline std::string utf8_prefix(const std::string &text, const std::size_t max) {
  if (text.size() <= max) return text;
  std::size_t end = max;
  // Back off the continuation bytes of a character the cut would split.
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
  return text.substr(0, end);
}

namespace detail {
inline long long seconds_of(const time_point t) { return std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count(); }
inline time_point at_seconds(const long long s) { return time_point(std::chrono::seconds(s)); }
inline void put_status(boost::json::object &o, const char *key, const boost::optional<status> &s) {
  if (s) o[key] = static_cast<int>(s.value());
}
inline boost::optional<status> get_status(const boost::json::object &o, const char *key) {
  const boost::json::value *v = o.if_contains(key);
  if (v == nullptr || !v->is_int64()) return boost::none;
  const std::int64_t code = v->as_int64();
  if (code < 0 || code > 3) throw std::runtime_error(std::string("bad status in ") + key);
  return to_status(static_cast<int>(code));
}
inline long long get_int(const boost::json::object &o, const char *key) {
  const boost::json::value *v = o.if_contains(key);
  if (v == nullptr) return 0;
  return v->to_number<long long>();
}
}  // namespace detail

typedef std::map<std::string, entry> entry_map;

// The time the agent was down, from when the state was saved to `now`: what
// the clocks of a check are moved on by when it is read back, so that being
// down ages nothing. Nothing when it is not known (no saved_at), negative (a
// clock set back), or more than a year (a clock that was wrong, or a file
// from another life): those age the checks as the clock says.
inline std::chrono::seconds time_stands_still(const time_point saved_at, const time_point now) {
  if (saved_at == time_point() || now <= saved_at) return std::chrono::seconds(0);
  const std::chrono::seconds down = std::chrono::duration_cast<std::chrono::seconds>(now - saved_at);
  if (down > std::chrono::hours(24 * 366)) return std::chrono::seconds(0);
  return down;
}

// Move the clocks of a check on by `down`: when it was last heard from, and
// when the recipient was last told (what reminders count from). `since` is
// left alone - the incident really began then.
inline void shift(entry &e, const std::chrono::seconds down) {
  if (down.count() <= 0) return;
  if (e.last_seen != time_point()) e.last_seen += down;
  if (e.last_sent != time_point()) e.last_sent += down;
}

inline std::string serialize(const entry_map &entries, const time_point saved_at = time_point(), const time_point last_heartbeat = time_point()) {
  boost::json::object aliases;
  for (const auto &kv : entries) {
    const entry &e = kv.second;
    boost::json::object o;
    detail::put_status(o, "current", e.current);
    detail::put_status(o, "previous", e.previous);
    o["since"] = detail::seconds_of(e.since);
    o["count"] = e.count;
    detail::put_status(o, "candidate", e.candidate);
    o["candidate_count"] = e.candidate_count;
    o["candidate_since"] = detail::seconds_of(e.candidate_since);
    o["streak"] = e.streak;
    o["streak_since"] = detail::seconds_of(e.streak_since);
    o["last_seen"] = detail::seconds_of(e.last_seen);
    detail::put_status(o, "notified", e.notified);
    o["incident"] = utf8_safe(e.incident);
    o["last_sent"] = detail::seconds_of(e.last_sent);
    if (!e.kept.empty()) o["kept"] = utf8_safe(e.kept);
    aliases[utf8_safe(kv.first)] = std::move(o);
  }
  boost::json::object root;
  root["version"] = 1;
  if (saved_at != time_point()) root["saved_at"] = detail::seconds_of(saved_at);
  if (last_heartbeat != time_point()) root["last_heartbeat"] = detail::seconds_of(last_heartbeat);
  root["aliases"] = std::move(aliases);
  return boost::json::serialize(root);
}

// The saved state, as of `now`: every check's clocks moved on by the time the
// agent was down. Whether a check has been silent too long is for the
// notifier to decide, with the target's `forget after`. Throws
// std::exception on anything that is not a file this wrote. `last_heartbeat`
// is set to the saved one, moved on the same way, or to nothing when none was
// saved (a file from before heartbeats, or a target without one).
inline entry_map deserialize(const std::string &text, const time_point now, time_point &last_heartbeat) {
  const boost::json::value root = boost::json::parse(text);
  const boost::json::object &r = root.as_object();
  if (detail::get_int(r, "version") != 1) throw std::runtime_error("unknown version");
  const std::chrono::seconds down = time_stands_still(detail::at_seconds(detail::get_int(r, "saved_at")), now);
  last_heartbeat = time_point();
  if (const long long beat = detail::get_int(r, "last_heartbeat")) last_heartbeat = detail::at_seconds(beat) + down;
  entry_map out;
  for (const auto &kv : r.at("aliases").as_object()) {
    const boost::json::object &o = kv.value().as_object();
    entry e;
    e.current = detail::get_status(o, "current");
    e.previous = detail::get_status(o, "previous");
    e.since = detail::at_seconds(detail::get_int(o, "since"));
    e.count = detail::get_int(o, "count");
    e.candidate = detail::get_status(o, "candidate");
    e.candidate_count = detail::get_int(o, "candidate_count");
    e.candidate_since = detail::at_seconds(detail::get_int(o, "candidate_since"));
    e.streak = detail::get_int(o, "streak");
    e.streak_since = detail::at_seconds(detail::get_int(o, "streak_since"));
    e.last_seen = detail::at_seconds(detail::get_int(o, "last_seen"));
    e.notified = detail::get_status(o, "notified");
    if (const boost::json::value *inc = o.if_contains("incident")) e.incident = std::string(inc->as_string().c_str());
    e.last_sent = detail::at_seconds(detail::get_int(o, "last_sent"));
    if (const boost::json::value *kept = o.if_contains("kept")) e.kept = std::string(kept->as_string().c_str());
    // An open incident without an id cannot be threaded or closed sensibly.
    if (e.notified && e.incident.empty()) e.notified.reset();
    shift(e, down);
    out[std::string(kv.key())] = e;
  }
  return out;
}

inline entry_map deserialize(const std::string &text, const time_point now) {
  time_point ignored;
  return deserialize(text, now, ignored);
}

}  // namespace notify
}  // namespace client
