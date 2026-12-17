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
//   - An alias that stops reporting is forgotten, silently, three of its
//     intervals after its last result, and never sooner than a minute. While
//     only one result was ever seen the interval is not known, and the alias
//     is kept for eight days, so a check that runs daily or weekly still
//     finds its first result when the second arrives; one that runs less
//     often than that starts afresh with every result. A schedule removed in
//     a problem status sends no recovery.
//     The same rule decides whether state saved before a restart is still
//     worth anything. The interval follows a longer gap at once and a
//     shorter one only gradually, so an extra run of the check does not
//     shorten it.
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

namespace client {
namespace notify {

typedef std::chrono::system_clock clock_type;
typedef clock_type::time_point time_point;

enum class mode { all, changes };

// Nagios codes, so a PB::Common::ResultCode converts by value.
enum class status { ok = 0, warning = 1, critical = 2, unknown = 3 };

enum class kind { none, problem, reminder, recovery, change };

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

struct policy {
  mode notify = mode::all;
  long long confirm = 1;
  std::chrono::seconds remind_every{0};
  status minimum = status::warning;

  bool tracks() const { return notify == mode::changes; }
  bool operator==(const policy &o) const { return notify == o.notify && confirm == o.confirm && remind_every == o.remind_every && minimum == o.minimum; }
  bool operator!=(const policy &o) const { return !(*this == o); }
};

// The four target keys as written, into a policy. A value that does not
// parse keeps that key's default and says so in `problems`: a typo in
// `notify` must not leave a target silent, so it reads as `all`.
inline policy parse_policy(const std::string &notify, const std::string &confirm, const std::string &remind_every, const std::string &minimum,
                           std::string &problems) {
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
  return p;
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
  std::chrono::seconds interval{0};
  // Results since this process started tracking the alias. Not saved: it is
  // what "after a restart" means.
  long long seen_since_start = 0;

  // What the recipient was told: engaged while an incident is open.
  boost::optional<status> notified;
  std::string incident;
  time_point last_sent;
};

// How long an alias whose interval is not known yet (one result seen) is kept
// waiting for its second: a weekly check, a day late.
inline std::chrono::seconds unknown_interval_grace() { return std::chrono::hours(8 * 24); }

// How long an alias may go without a result before it is forgotten: three of
// its intervals, at least a minute; eight days while only one result was
// seen, so the second result of a daily or weekly check finds the first.
inline std::chrono::seconds stale_after(const entry &e) {
  if (e.interval.count() <= 0) return unknown_interval_grace();
  return (std::max)(std::chrono::seconds(60), e.interval * 3);
}

inline bool is_stale(const entry &e, const time_point now) { return now - e.last_seen > stale_after(e); }

// Take a result into account. False when the result was not counted (an
// UNKNOWN right after a restart).
inline bool qualifies(const status s, const policy &p) { return is_problem(s) && severity(s) >= severity(p.minimum); }

inline bool observe(entry &e, const status s, const time_point now, const policy &p) {
  ++e.seen_since_start;
  if (e.last_seen != time_point() && now > e.last_seen) {
    // A longer gap is taken at once; a shorter one only takes a quarter off
    // per result. One extra run of the check (by hand, seconds after the
    // schedule's) would otherwise make the interval those seconds, and an
    // open incident would be forgotten before the next scheduled result and
    // mailed again as a new problem. A schedule that really was shortened
    // settles on its new interval within a handful of results.
    const std::chrono::seconds gap = std::chrono::duration_cast<std::chrono::seconds>(now - e.last_seen);
    e.interval = e.interval.count() <= 0 ? gap : (std::max)(gap, e.interval - e.interval / 4);
  }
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
  } else if (e.streak >= p.confirm && !(e.current && qualifies(e.current.value(), p))) {
    // Not yet a problem worth a mail, but `confirm` results in a row have
    // been: a check alternating between WARNING and CRITICAL is a problem,
    // even though neither status was seen `confirm` times in a row. It
    // counts in the status of this result, the one the mail shows.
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
  } else if (k == kind::recovery) {
    e.notified.reset();
    e.incident.clear();
  }
}

inline std::time_t to_time_t(const time_point t) { return clock_type::to_time_t(t); }

// The document fields of a mail of kind `k` about this entry.
inline notification::state describe(const entry &e, const kind k, const std::string &incident, const time_point now) {
  notification::state st;
  st.kind = kind_name(k);
  if (e.previous) st.previous = status_name(e.previous.value());
  if (e.current) {
    st.since = notification::format_local_time(to_time_t(e.since));
    st.duration = notification::format_duration(std::chrono::duration_cast<std::chrono::seconds>(now - e.since).count());
    st.count = e.count;
  }
  st.incident = incident;
  return st;
}

// --- saved state -------------------------------------------------------------
//
// One JSON object per target: {"version": 1, "aliases": {"<alias>": {...}}},
// times as seconds since the epoch. What is saved is what survives a
// restart; seen_since_start is deliberately not in it.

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

inline std::string serialize(const entry_map &entries) {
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
    o["interval"] = static_cast<long long>(e.interval.count());
    detail::put_status(o, "notified", e.notified);
    o["incident"] = utf8_safe(e.incident);
    o["last_sent"] = detail::seconds_of(e.last_sent);
    aliases[utf8_safe(kv.first)] = std::move(o);
  }
  boost::json::object root;
  root["version"] = 1;
  root["aliases"] = std::move(aliases);
  return boost::json::serialize(root);
}

// The saved state, without the aliases that went stale while the agent was
// not looking at them. Throws std::exception on anything that is not a file
// this wrote.
inline entry_map deserialize(const std::string &text, const time_point now) {
  const boost::json::value root = boost::json::parse(text);
  const boost::json::object &r = root.as_object();
  if (detail::get_int(r, "version") != 1) throw std::runtime_error("unknown version");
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
    e.interval = std::chrono::seconds(detail::get_int(o, "interval"));
    e.notified = detail::get_status(o, "notified");
    if (const boost::json::value *inc = o.if_contains("incident")) e.incident = std::string(inc->as_string().c_str());
    e.last_sent = detail::at_seconds(detail::get_int(o, "last_sent"));
    // An open incident without an id cannot be threaded or closed sensibly.
    if (e.notified && e.incident.empty()) e.notified.reset();
    if (is_stale(e, now)) continue;
    out[std::string(kv.key())] = e;
  }
  return out;
}

}  // namespace notify
}  // namespace client
