// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <chrono>
#include <client/notification_queue.hpp>
#include <client/notification_tracker.hpp>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace nf = client::notify;
using nf::kind;
using nf::status;

namespace {

const nf::time_point t0 = nf::time_point(std::chrono::seconds(1800000000));
nf::time_point at(const long long seconds) { return t0 + std::chrono::seconds(seconds); }

nf::policy changes(const long long confirm = 1, const long long remind = 0, const status minimum = status::warning) {
  nf::policy p;
  p.notify = nf::mode::changes;
  p.confirm = confirm;
  p.remind_every = std::chrono::seconds(remind);
  p.minimum = minimum;
  return p;
}

// Feed `statuses` one a minute, starting at `start`, and collect what was
// wanted after each, treating every wanted mail as sent at once - which is
// what the queue does when the mail server is there.
std::vector<kind> run(nf::entry &e, const nf::policy &p, const std::vector<status> &statuses, long long start = 0) {
  std::vector<kind> out;
  long long t = start;
  for (const status s : statuses) {
    nf::observe(e, s, at(t), p);
    const kind k = nf::wanted(e, p);
    out.push_back(k);
    if (k != kind::none) nf::sent(e, k, e.current.value(), k == kind::problem ? "inc" + std::to_string(t) : e.incident, at(t));
    t += 60;
  }
  return out;
}

}  // namespace

// --- the rules -----------------------------------------------------------------

TEST(NotificationTracker, AFirstResultThatIsOkSendsNothing) {
  nf::entry e;
  EXPECT_EQ(run(e, changes(), {status::ok, status::ok, status::ok}), (std::vector<kind>{kind::none, kind::none, kind::none}));
}

TEST(NotificationTracker, AFirstResultThatIsAProblemSendsAProblemOnceConfirmed) {
  nf::entry e;
  EXPECT_EQ(run(e, changes(2), {status::critical, status::critical, status::critical, status::critical}),
            (std::vector<kind>{kind::none, kind::problem, kind::none, kind::none}));
  EXPECT_EQ(e.count, 4);
  EXPECT_EQ(e.since, at(0)) << "the state began with the first result in it, not when it was confirmed";
}

TEST(NotificationTracker, OneProblemMailThenARecovery) {
  nf::entry e;
  EXPECT_EQ(run(e, changes(), {status::ok, status::critical, status::critical, status::critical, status::ok, status::ok}),
            (std::vector<kind>{kind::none, kind::problem, kind::none, kind::none, kind::recovery, kind::none}));
  EXPECT_FALSE(e.notified);
  EXPECT_TRUE(e.incident.empty());
}

TEST(NotificationTracker, FlappingFasterThanConfirmSendsNothing) {
  nf::entry e;
  const std::vector<kind> out = run(e, changes(2), {status::ok, status::ok, status::critical, status::ok, status::critical, status::ok, status::critical});
  for (const kind k : out) EXPECT_EQ(k, kind::none);
  EXPECT_EQ(e.current.value(), status::ok);
}

TEST(NotificationTracker, WarningToCriticalIsAChange) {
  nf::entry e;
  EXPECT_EQ(run(e, changes(), {status::warning, status::critical, status::warning, status::ok}),
            (std::vector<kind>{kind::problem, kind::change, kind::change, kind::recovery}));
}

TEST(NotificationTracker, AChangeIsConfirmedLikeAnyOtherStatus) {
  nf::entry e;
  EXPECT_EQ(run(e, changes(2), {status::warning, status::warning, status::critical, status::warning, status::critical, status::critical}),
            (std::vector<kind>{kind::none, kind::problem, kind::none, kind::none, kind::none, kind::change}));
}

TEST(NotificationTracker, AProblemThatAlternatesBetweenWarningAndCriticalIsConfirmed) {
  nf::entry e;
  // Two problem results in a row open the incident, whichever problems they
  // are; it is reported in the status of the result that confirmed it.
  EXPECT_EQ(run(e, changes(2), {status::warning, status::critical, status::warning, status::critical, status::warning}),
            (std::vector<kind>{kind::none, kind::problem, kind::none, kind::none, kind::none}));
  EXPECT_EQ(e.notified.value(), status::critical);
  EXPECT_EQ(e.since, at(0)) << "in a problem since the first problem result";
  // Once open, a change of severity still needs its own confirmation, so the
  // alternation sends nothing more; a recovery needs two OKs in a row.
  EXPECT_EQ(run(e, changes(2), {status::ok, status::critical, status::ok, status::ok}, 600),
            (std::vector<kind>{kind::none, kind::none, kind::none, kind::recovery}));

  nf::entry f;
  EXPECT_EQ(run(f, changes(3), {status::ok, status::ok, status::ok, status::warning, status::critical, status::warning}),
            (std::vector<kind>{kind::none, kind::none, kind::none, kind::none, kind::none, kind::problem}));
  EXPECT_EQ(f.notified.value(), status::warning);
  EXPECT_EQ(f.previous.value(), status::ok);
  EXPECT_EQ(f.since, at(180));
  EXPECT_EQ(f.count, 3) << "three results in a problem";
}

TEST(NotificationTracker, InsideAnIncidentAnAlternationIsNotAChangeEvenFromBelowTheMinimum) {
  // minimum status = unknown: an incident opened on UNKNOWN that changed to
  // WARNING sits below the minimum. UNKNOWN then CRITICAL is two qualifying
  // results in a row, but neither status was seen twice: no change mail.
  const nf::policy p = changes(2, 0, status::unknown);
  nf::entry e;
  e.seen_since_start = 10;  // not just after a restart
  EXPECT_EQ(run(e, p, {status::unknown, status::unknown, status::warning, status::warning}),
            (std::vector<kind>{kind::none, kind::problem, kind::none, kind::change}));
  const std::vector<kind> out = run(e, p, {status::unknown, status::critical, status::unknown, status::critical}, 600);
  for (const kind k : out) EXPECT_EQ(k, kind::none);
  EXPECT_EQ(e.current.value(), status::warning);
  // Two in a row of the new status are a change, as anywhere else.
  EXPECT_EQ(run(e, p, {status::warning, status::critical, status::critical}, 1200), (std::vector<kind>{kind::none, kind::none, kind::change}));
}

TEST(NotificationTracker, AnAlternationThatDipsBelowTheMinimumIsNotConfirmed) {
  // minimum status = critical: a WARNING is not a problem worth a mail, so
  // CRITICAL, WARNING, CRITICAL is not two qualifying results in a row.
  nf::entry e;
  const std::vector<kind> out =
      run(e, changes(2, 0, status::critical), {status::warning, status::critical, status::warning, status::critical, status::warning});
  for (const kind k : out) EXPECT_EQ(k, kind::none);
  EXPECT_EQ(run(e, changes(2, 0, status::critical), {status::critical, status::critical}, 600), (std::vector<kind>{kind::none, kind::problem}));
}

TEST(NotificationTracker, MinimumStatusFiltersProblemsAndARecoveryNeedsANotifiedProblem) {
  nf::entry e;
  // A warning is below the minimum: no incident, and so no recovery either.
  EXPECT_EQ(run(e, changes(1, 0, status::critical), {status::warning, status::warning, status::ok}), (std::vector<kind>{kind::none, kind::none, kind::none}));
  // A critical opens one; its recovery is sent.
  EXPECT_EQ(run(e, changes(1, 0, status::critical), {status::critical, status::ok}, 600), (std::vector<kind>{kind::problem, kind::recovery}));
}

TEST(NotificationTracker, OnceAnIncidentIsOpenABelowMinimumStatusIsAChangeNotARecovery) {
  nf::entry e;
  EXPECT_EQ(run(e, changes(1, 0, status::critical), {status::critical, status::warning, status::ok}),
            (std::vector<kind>{kind::problem, kind::change, kind::recovery}));
}

TEST(NotificationTracker, UnknownCountsAsWorseThanWarningForTheMinimum) {
  nf::entry e;
  e.seen_since_start = 10;  // not just after a restart
  EXPECT_EQ(run(e, changes(1, 0, status::unknown), {status::warning, status::unknown}), (std::vector<kind>{kind::none, kind::problem}));
}

TEST(NotificationTracker, AnUnknownRightAfterARestartIsNotCounted) {
  nf::entry e;
  // confirm = 1: the first result after the start is ignored when UNKNOWN,
  // the second counts.
  EXPECT_EQ(run(e, changes(), {status::unknown, status::unknown}), (std::vector<kind>{kind::none, kind::problem}));

  // confirm = 2: two of them are ignored, then two more confirm it.
  nf::entry f;
  EXPECT_EQ(run(f, changes(2), {status::unknown, status::unknown, status::ok, status::ok}),
            (std::vector<kind>{kind::none, kind::none, kind::none, kind::none}));
  EXPECT_EQ(f.current.value(), status::ok);

  // The same entry after a restart: seen_since_start is not saved.
  nf::entry g;
  run(g, changes(), {status::critical});
  ASSERT_TRUE(g.notified);
  g.seen_since_start = 0;
  EXPECT_FALSE(nf::observe(g, status::unknown, at(600), changes()));
  EXPECT_EQ(nf::wanted(g, changes()), kind::none) << "the open incident is untouched";
}

TEST(NotificationTracker, AnUnknownLaterOnIsAProblemLikeAnyOther) {
  nf::entry e;
  EXPECT_EQ(run(e, changes(), {status::ok, status::unknown}), (std::vector<kind>{kind::none, kind::problem}));
}

TEST(NotificationTracker, PreviousIsTheStatusBeforeTheCurrentOneBegan) {
  nf::entry e;
  run(e, changes(), {status::ok, status::warning, status::critical});
  EXPECT_EQ(e.previous.value(), status::warning);
  const notification::state st = nf::describe(e, kind::change, e.incident, at(120 + 3600 + 300));
  EXPECT_EQ(st.kind, "change");
  EXPECT_EQ(st.previous, "WARNING");
  EXPECT_EQ(st.duration, "1h 5m");
  EXPECT_EQ(st.count, 1);
  EXPECT_EQ(st.since, notification::format_local_time(nf::to_time_t(at(120))));
}

TEST(NotificationTracker, AReminderIsDueOnlyWhileTheIncidentIsUnchanged) {
  const nf::policy p = changes(1, 3600);
  nf::entry e;
  run(e, p, {status::critical});
  EXPECT_FALSE(nf::reminder_due(e, p, at(3599)));
  EXPECT_TRUE(nf::reminder_due(e, p, at(3600)));
  nf::sent(e, kind::reminder, status::critical, e.incident, at(3600));
  EXPECT_FALSE(nf::reminder_due(e, p, at(7199)));
  EXPECT_TRUE(nf::reminder_due(e, p, at(7200)));
  EXPECT_FALSE(nf::reminder_due(e, changes(1, 0), at(100000))) << "remind every = 0 never reminds";
  nf::observe(e, status::ok, at(7300), p);
  EXPECT_FALSE(nf::reminder_due(e, p, at(20000))) << "a recovery is owed, not a reminder";
}

TEST(NotificationTracker, ACheckIsForgottenAfterForgetAfterWhateverItsRhythm) {
  nf::policy p = changes();
  p.forget_after = std::chrono::hours(48);
  nf::entry e;
  nf::observe(e, status::critical, at(0), p);
  EXPECT_FALSE(nf::is_forgotten(e, p, at(48 * 3600)));
  EXPECT_TRUE(nf::is_forgotten(e, p, at(48 * 3600 + 1)));
  // A check that reports every second is given the same 48 hours.
  nf::entry fast;
  for (long long t = 0; t <= 10; ++t) nf::observe(fast, status::ok, at(t), p);
  EXPECT_FALSE(nf::is_forgotten(fast, p, at(10 + 3600)));
  EXPECT_FALSE(nf::is_forgotten(fast, p, at(10 + 48 * 3600)));
  EXPECT_TRUE(nf::is_forgotten(fast, p, at(10 + 48 * 3600 + 1)));
  // 0 never forgets.
  p.forget_after = std::chrono::seconds(0);
  EXPECT_FALSE(nf::is_forgotten(e, p, at(365LL * 24 * 3600)));
}

TEST(NotificationTracker, ARemovalIsOwedForEveryCheckWhenAskedFor) {
  nf::policy p = changes();
  p.notify_removed = true;
  nf::entry ok;
  run(ok, p, {status::ok});
  EXPECT_TRUE(nf::removal_owed(ok, p)) << "an OK check is tracked like any other";
  nf::entry pending;
  nf::observe(pending, status::critical, at(0), changes(2));
  EXPECT_TRUE(nf::removal_owed(pending, p)) << "a problem that was never mailed";
  nf::entry open;
  run(open, p, {status::critical});
  EXPECT_TRUE(nf::removal_owed(open, p));
  EXPECT_EQ(nf::removal_thread(open), open.incident) << "an open incident's removal is in its thread";
  EXPECT_EQ(nf::removal_thread(ok), "") << "any other is a mail of its own";
  p.notify_removed = false;
  EXPECT_FALSE(nf::removal_owed(open, p));
  EXPECT_FALSE(nf::removal_owed(ok, p));
  // Sent: the incident is over.
  nf::sent(open, kind::removed, status::unknown, open.incident, at(100));
  EXPECT_FALSE(open.notified);
  EXPECT_TRUE(open.incident.empty());
}

TEST(NotificationTracker, ARemovedMailIsAboutTheSilence) {
  nf::entry e;
  run(e, changes(), {status::warning, status::critical});
  const notification::state st = nf::describe(e, kind::removed, e.incident, at(60 + 48 * 3600));
  EXPECT_EQ(st.kind, "removed");
  EXPECT_EQ(st.previous, "CRITICAL") << "the status it was last in";
  EXPECT_EQ(st.duration, "2d") << "silent since its last result";
  EXPECT_TRUE(st.since.empty());
  EXPECT_EQ(st.count, 0);
  EXPECT_EQ(st.incident, e.incident);
}

// --- the settings -----------------------------------------------------------------

TEST(NotificationTracker, PolicyDefaultsToAll) {
  std::string problems;
  const nf::policy p = nf::parse_policy("", "", "", "", problems);
  EXPECT_FALSE(p.tracks());
  EXPECT_EQ(p.confirm, 1);
  EXPECT_EQ(p.remind_every.count(), 0);
  EXPECT_EQ(p.minimum, status::warning);
  EXPECT_TRUE(problems.empty());
}

TEST(NotificationTracker, PolicyReadsTheFourKeys) {
  std::string problems;
  const nf::policy p = nf::parse_policy("Changes", "2", "4h", "critical", problems);
  EXPECT_TRUE(p.tracks());
  EXPECT_EQ(p.confirm, 2);
  EXPECT_EQ(p.remind_every, std::chrono::hours(4));
  EXPECT_EQ(p.minimum, status::critical);
  EXPECT_TRUE(problems.empty()) << problems;
  EXPECT_EQ(nf::parse_policy("changes", "1", "30m", "unknown", problems).remind_every, std::chrono::minutes(30));
}

TEST(NotificationTracker, AValueThatDoesNotParseKeepsTheDefaultAndSaysSo) {
  std::string problems;
  const nf::policy p = nf::parse_policy("chagnes", "0", "soon", "ok", problems);
  EXPECT_FALSE(p.tracks()) << "a typo must not leave the target silent";
  EXPECT_EQ(p.confirm, 1);
  EXPECT_EQ(p.remind_every.count(), 0);
  EXPECT_EQ(p.minimum, status::warning);
  EXPECT_NE(problems.find("notify = chagnes"), std::string::npos) << problems;
  EXPECT_NE(problems.find("confirm = 0"), std::string::npos) << problems;
  EXPECT_NE(problems.find("remind every = soon"), std::string::npos) << problems;
  EXPECT_NE(problems.find("minimum status = ok"), std::string::npos) << problems;
}

TEST(NotificationTracker, ATimeTooLongForTheClockIsTenYearsAndSaysSo) {
  std::string problems;
  const nf::policy p = nf::parse_policy("changes", "1", "999999d", "warning", "999999d", "", problems);
  EXPECT_EQ(p.remind_every, nf::longest_time());
  EXPECT_EQ(p.forget_after, nf::longest_time());
  EXPECT_NE(problems.find("remind every = 999999d"), std::string::npos) << problems;
  EXPECT_NE(problems.find("forget after = 999999d"), std::string::npos) << problems;
  // Neither is reached by a check heard from a moment ago.
  nf::entry e;
  run(e, p, {status::critical});
  EXPECT_FALSE(nf::is_forgotten(e, p, at(3600)));
  EXPECT_FALSE(nf::reminder_due(e, p, at(3600)));
  // Ten years itself is taken as written.
  problems.clear();
  EXPECT_EQ(nf::parse_policy("changes", "1", "3660d", "warning", "3660d", "", problems).forget_after, nf::longest_time());
  EXPECT_TRUE(problems.empty()) << problems;
}

// --- saved state ---------------------------------------------------------------------

TEST(NotificationTracker, StateSurvivesARoundTrip) {
  nf::entry_map m;
  nf::entry &e = m["disk"];
  run(e, changes(1, 60), {status::ok, status::warning, status::critical});
  e.candidate = status::ok;
  e.candidate_count = 1;
  e.candidate_since = at(150);
  e.streak = 2;
  e.streak_since = at(60);
  e.kept = "what to mail a removal with";

  const nf::entry_map back = nf::deserialize(nf::serialize(m), at(200));
  ASSERT_EQ(back.count("disk"), 1u);
  const nf::entry &b = back.at("disk");
  EXPECT_EQ(b.current.value(), status::critical);
  EXPECT_EQ(b.previous.value(), status::warning);
  EXPECT_EQ(b.since, e.since);
  EXPECT_EQ(b.count, e.count);
  EXPECT_EQ(b.candidate.value(), status::ok);
  EXPECT_EQ(b.candidate_count, 1);
  EXPECT_EQ(b.candidate_since, at(150));
  EXPECT_EQ(b.streak, 2);
  EXPECT_EQ(b.streak_since, at(60));
  EXPECT_EQ(b.last_seen, e.last_seen);
  EXPECT_EQ(b.notified.value(), status::critical);
  EXPECT_EQ(b.incident, e.incident);
  EXPECT_EQ(b.last_sent, e.last_sent);
  EXPECT_EQ(b.kept, e.kept);
  EXPECT_EQ(b.seen_since_start, 0) << "a restart is a restart";

  // What was kept is saved whatever the check's status: the notifier only
  // keeps anything for a target that mails removals, and bounds it.
  m["disk"].notified.reset();
  EXPECT_EQ(nf::deserialize(nf::serialize(m), at(200)).at("disk").kept, e.kept);
}

TEST(NotificationTracker, SilentStateIsReadBackForTheNotifierToDecide) {
  // Reading does not drop a check that was silent before the agent stopped:
  // whether it is forgotten (or mailed about as removed) is the target's
  // `forget after`, which the notifier applies on its next pass.
  nf::entry_map m;
  run(m["fresh"], changes(), {status::critical, status::critical});
  run(m["old"], changes(), {status::critical, status::critical});
  m["old"].last_seen = at(-100000);
  const nf::entry_map back = nf::deserialize(nf::serialize(m), at(200));
  EXPECT_EQ(back.count("fresh"), 1u);
  EXPECT_EQ(back.count("old"), 1u);
  EXPECT_EQ(back.at("old").last_seen, at(-100000));
}

TEST(NotificationTracker, StateThatIsNotOursIsRefused) {
  EXPECT_ANY_THROW(nf::deserialize("", at(0)));
  EXPECT_ANY_THROW(nf::deserialize("{\"version\":1,\"aliases\":{\"x\":", at(0)));
  EXPECT_ANY_THROW(nf::deserialize("[1,2,3]", at(0)));
  EXPECT_ANY_THROW(nf::deserialize("{\"version\":7,\"aliases\":{}}", at(0)));
  EXPECT_ANY_THROW(nf::deserialize("{\"version\":1,\"aliases\":{\"x\":{\"current\":9}}}", at(0)));
  EXPECT_ANY_THROW(nf::deserialize("{\"version\":1,\"aliases\":{\"x\":{\"incident\":5}}}", at(0)));
}

// --- the queue ---------------------------------------------------------------------

namespace {

struct fake_server {
  bool up = true;
  std::vector<nf::message<std::string>> sent;
  int attempts = 0;
  // Called on every attempt, before it is answered: what happens while a
  // mail is in flight.
  std::function<void()> during_send;
};

struct queue_fixture {
  fake_server server;
  std::vector<std::string> logged;
  std::vector<std::string> warnings;
  std::shared_ptr<nf::counters> stats = std::make_shared<nf::counters>();
  int ids = 0;
  // What the notifier's own clock says: when it saves on stop.
  nf::time_point now = t0;
  std::unique_ptr<nf::notifier<std::string>> q;

  explicit queue_fixture(const nf::policy &p, const std::string &file = std::string(), const std::size_t max_queued = 100, const std::size_t max_tracked = 1000,
                         const bool keeps = false) {
    nf::notifier<std::string>::options o;
    o.name = "default";
    o.rules = p;
    // The owner's storage, played by a file so a test can look at it, damage
    // it, or stand in the way of it.
    if (!file.empty()) {
      o.read_state = [file]() {
        std::ifstream in(file, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      };
      o.write_state = [file](const std::string &text) {
        boost::system::error_code ec;
        boost::filesystem::create_directories(boost::filesystem::path(file).parent_path(), ec);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
        out.flush();
        return static_cast<bool>(out);
      };
    }
    o.max_queued = max_queued;
    o.max_tracked = max_tracked;
    if (keeps) {
      o.keep = [](const std::string &payload, std::size_t) { return payload; };
      o.restore = [](const std::string &kept, std::string &payload) {
        payload = "kept: " + kept;
        return true;
      };
    }
    q.reset(new nf::notifier<std::string>(
        o,
        [this](const nf::message<std::string> &m, std::string &error) {
          ++server.attempts;
          if (server.during_send) server.during_send();
          if (!server.up) {
            error = "connection refused";
            return false;
          }
          server.sent.push_back(m);
          return true;
        },
        [this](nf::log_level level, const std::string &text) {
          logged.push_back(text);
          if (level != nf::log_level::debug) warnings.push_back(text);
        },
        stats, [this]() { return now; }, [this]() { return "incident-" + std::to_string(++ids); }));
  }
  std::vector<std::string> kinds() const {
    std::vector<std::string> out;
    for (const auto &m : server.sent) out.push_back(std::string(nf::kind_name(m.what)) + ":" + m.alias);
    return out;
  }
};

}  // namespace

TEST(NotificationQueue, AFailingCheckSendsOneProblemMailOverSeveralRuns) {
  queue_fixture f(changes());
  for (int i = 0; i < 5; ++i) {
    f.q->observe("disk", status::critical, "run " + std::to_string(i), at(i * 60));
    f.q->run_once(at(i * 60));
  }
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
  EXPECT_EQ(f.server.sent[0].payload, "run 0");
  EXPECT_EQ(f.server.sent[0].incident, "incident-1");
  EXPECT_EQ(f.server.sent[0].about.kind, "problem");
  EXPECT_EQ(f.server.sent[0].told, status::critical);
  EXPECT_EQ(f.stats->sent, 1u);
  EXPECT_EQ(f.stats->queued, 0);
}

TEST(NotificationQueue, AMailThatFailsIsRetriedWithBackoffAndOnlyThenCounts) {
  queue_fixture f(changes());
  f.server.up = false;
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->run_once(at(0));
  EXPECT_EQ(f.server.attempts, 1);
  EXPECT_FALSE(f.q->find("disk").value().notified) << "nothing was told yet";

  // The next result does not send it again; the backoff decides.
  f.q->observe("disk", status::critical, "r", at(2));
  f.q->run_once(at(2));
  EXPECT_EQ(f.server.attempts, 1);
  f.q->run_once(at(5));
  EXPECT_EQ(f.server.attempts, 2);
  f.q->run_once(at(14));
  EXPECT_EQ(f.server.attempts, 2) << "the second retry is 10s after the second attempt";
  f.server.up = true;
  f.q->run_once(at(15));
  EXPECT_EQ(f.server.attempts, 3);
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
  EXPECT_EQ(f.q->find("disk").value().notified.value(), status::critical);
  EXPECT_EQ(f.stats->failed, 2u);
  EXPECT_EQ(f.stats->sent, 1u);

  // ... and is not owed again.
  f.q->observe("disk", status::critical, "r", at(60));
  f.q->run_once(at(60));
  EXPECT_EQ(f.server.attempts, 3);
}

TEST(NotificationQueue, TheBackoffIsCappedAtFiveMinutes) {
  queue_fixture f(changes());
  f.server.up = false;
  f.q->observe("disk", status::critical, "r", at(0));
  long long t = 0;
  for (int i = 0; i < 12; ++i) {
    const nf::time_point next = f.q->run_once(at(t));
    t = std::chrono::duration_cast<std::chrono::seconds>(next - t0).count();
  }
  const nf::time_point next = f.q->run_once(at(t));
  EXPECT_EQ(next - at(t), std::chrono::seconds(300));
}

TEST(NotificationQueue, ResultsArrivingDuringAFailedSendDoNotCutTheBackoffShort) {
  queue_fixture f(changes());
  f.server.up = false;
  // The check keeps reporting while the mail is in flight: the lock is not
  // held over a send. Bounded, so a regression fails rather than hangs.
  f.server.during_send = [&f]() {
    if (f.server.attempts < 10) f.q->observe("disk", status::critical, "r", at(0));
  };
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->run_once(at(0));
  EXPECT_EQ(f.server.attempts, 1);
  EXPECT_EQ(f.q->queued_for("disk"), kind::problem);
  EXPECT_EQ(f.q->run_once(at(1)), at(5)) << "the mail is backing off, not being sent again";
  EXPECT_EQ(f.server.attempts, 1);
  EXPECT_EQ(f.q->run_once(at(5)), at(15));
  EXPECT_EQ(f.server.attempts, 2);

  // A result that changes the mail while it is in flight puts another in its
  // place; that one backs off too.
  f.server.during_send = [&f]() {
    if (f.server.attempts >= 10) return;
    f.q->observe("disk", status::ok, "r", at(15));
    f.q->observe("disk", status::critical, "r", at(15));
  };
  EXPECT_GT(f.q->run_once(at(15)), at(15));
  EXPECT_EQ(f.server.attempts, 3);
  EXPECT_EQ(f.q->queued_for("disk"), kind::problem);

  f.server.during_send = nullptr;
  f.server.up = true;
  f.q->run_once(at(20));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
  EXPECT_EQ(f.q->queued(), 0u);
}

TEST(NotificationQueue, AnOverdueReminderThatIsBackingOffDoesNotSpin) {
  queue_fixture f(changes(1, 300));
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->run_once(at(0));
  ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
  f.server.up = false;
  EXPECT_EQ(f.q->run_once(at(300)), at(305));
  EXPECT_EQ(f.q->queued_for("disk"), kind::reminder);
  EXPECT_EQ(f.q->run_once(at(301)), at(305)) << "the reminder is overdue, but its next attempt is what is due";

  // The same for a change that takes its place and backs off in turn.
  f.q->observe("disk", status::warning, "r", at(310));
  EXPECT_EQ(f.q->queued_for("disk"), kind::change);
  EXPECT_EQ(f.q->run_once(at(311)), at(321));
  EXPECT_EQ(f.q->run_once(at(312)), at(321));
}

TEST(NotificationQueue, AnOverdueReminderWithNothingToSayItWithDoesNotSpin) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-notify-%%%%-%%%%");
  const std::string file = (dir / "state.json").string();
  {
    queue_fixture f(changes(1, 300), file);
    f.q->observe("disk", status::critical, "r", at(0));
    f.q->run_once(at(0));
    ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
    // Stopped at 400 and started again at once: no time to stand still.
    f.now = at(400);
  }
  {
    // After a restart the incident is open and the reminder overdue, but
    // there is no result to put in it until the check reports again.
    queue_fixture f(changes(1, 300), file);
    f.q->load(at(400));
    ASSERT_TRUE(f.q->find("disk"));
    EXPECT_GT(f.q->run_once(at(400)), at(400));
    EXPECT_GT(f.q->run_once(at(401)), at(401));
    EXPECT_TRUE(f.server.sent.empty());
    f.q->observe("disk", status::critical, "r", at(410));
    f.q->run_once(at(410));
    EXPECT_EQ(f.kinds(), (std::vector<std::string>{"reminder:disk"}));
  }
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

TEST(NotificationQueue, AnExtraRunOfTheCheckDoesNotMailTheProblemAgain) {
  queue_fixture f(changes());
  for (long long t = 0; t <= 600; t += 300) {
    f.q->observe("disk", status::critical, "r", at(t));
    f.q->run_once(at(t));
  }
  f.q->observe("disk", status::critical, "by hand", at(602));
  for (long long t = 602; t < 900; t += 30) f.q->run_once(at(t));
  ASSERT_TRUE(f.q->find("disk")) << "forgotten between two scheduled results";
  f.q->observe("disk", status::critical, "r", at(900));
  f.q->run_once(at(900));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
}

namespace {
// Results at `times` (seconds), with a pass of the thread every ten minutes in
// between, as the notifier's own thread would run them.
void feed_slowly(queue_fixture &f, const std::string &alias, const std::vector<std::pair<long long, status>> &results) {
  long long t = 0;
  for (const auto &r : results) {
    for (; t < r.first; t += 600) f.q->run_once(at(t));
    f.q->observe(alias, r.second, "r", at(r.first));
    f.q->run_once(at(r.first));
    t = r.first + 1;
  }
}
}  // namespace

TEST(NotificationQueue, ADailyCheckIsNotForgottenBetweenItsRuns) {
  // A backup checked once a day, a couple of minutes late each time (the
  // schedule's randomness, the time the check takes). With confirm = 2 the
  // second result confirms the problem, and two more confirm the recovery.
  const long long day = 24 * 3600;
  queue_fixture f(changes(2));
  feed_slowly(f, "backup", {{0, status::critical}, {day + 120, status::critical}, {2 * day + 240, status::ok}, {3 * day + 360, status::ok}});
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:backup", "recovery:backup"}));
}

TEST(NotificationQueue, AWeeklyCheckIsNotForgottenBetweenItsRuns) {
  // Kept for as long as `forget after` says, which a weekly check needs set
  // to more than a week.
  const long long week = 7 * 24 * 3600;
  nf::policy p = changes();
  p.forget_after = std::chrono::hours(200);
  queue_fixture f(p);
  feed_slowly(f, "certs", {{0, status::critical}, {week + 3600, status::critical}, {2 * week + 7200, status::ok}});
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:certs", "recovery:certs"}));
}

TEST(NotificationQueue, ARecoveryBeforeTheProblemWentOutCancelsBoth) {
  queue_fixture f(changes());
  f.server.up = false;
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->run_once(at(0));
  f.q->observe("disk", status::ok, "r", at(60));
  EXPECT_EQ(f.q->queued(), 0u) << "the recipient was never told, so there is nothing to recover from";
  f.server.up = true;
  f.q->run_once(at(600));
  EXPECT_TRUE(f.server.sent.empty());
}

TEST(NotificationQueue, AProblemThatGetsWorseBeforeItIsSentGoesOutAsItIsNow) {
  queue_fixture f(changes());
  f.server.up = false;
  f.q->observe("disk", status::warning, "warn", at(0));
  f.q->run_once(at(0));
  f.q->observe("disk", status::critical, "crit", at(60));
  f.server.up = true;
  f.q->run_once(at(60));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
  EXPECT_EQ(f.server.sent[0].told, status::critical);
  EXPECT_EQ(f.server.sent[0].payload, "crit");
  EXPECT_EQ(f.server.sent[0].incident, "incident-1") << "the same incident, so a retried mail keeps its Message-ID";
}

TEST(NotificationQueue, TheMailShowsTheCountedStatusNotOneBeingCounted) {
  queue_fixture f(changes(2, 600));
  f.q->observe("disk", status::critical, "crit 1", at(0));
  f.q->observe("disk", status::critical, "crit 2", at(60));
  f.q->run_once(at(60));
  // Not yet counted, so the reminder is still about the CRITICAL.
  f.q->observe("disk", status::ok, "ok 1", at(600));
  f.q->run_once(at(660));
  ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "reminder:disk"}));
  EXPECT_EQ(f.server.sent[1].payload, "crit 2");
  EXPECT_EQ(f.server.sent[1].told, status::critical);
}

TEST(NotificationQueue, RemindersComeFromTheTimerAndThreadTheIncident) {
  queue_fixture f(changes(1, 300));
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->run_once(at(0));
  EXPECT_EQ(f.q->run_once(at(1)), at(300)) << "the next pass is when the reminder falls due";
  for (long long t = 60; t < 300; t += 60) f.q->observe("disk", status::critical, "r", at(t));
  f.q->run_once(at(299));
  EXPECT_EQ(f.server.sent.size(), 1u);
  f.q->run_once(at(300));
  f.q->observe("disk", status::ok, "r", at(320));
  f.q->run_once(at(320));
  ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "reminder:disk", "recovery:disk"}));
  for (const auto &m : f.server.sent) EXPECT_EQ(m.incident, "incident-1");
  EXPECT_EQ(f.server.sent[2].about.previous, "CRITICAL");
}

TEST(NotificationQueue, AScheduleRemovedInAProblemIsDroppedSilently) {
  nf::policy p = changes(1, 60);
  p.forget_after = std::chrono::seconds(60);
  queue_fixture f(p);
  f.q->observe("gone", status::critical, "r", at(0));
  f.q->observe("gone", status::critical, "r", at(10));
  f.q->run_once(at(10));
  f.q->run_once(at(70));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:gone", "reminder:gone"}));
  // Silent for longer than forget after: then it is forgotten.
  f.q->run_once(at(71));
  f.q->run_once(at(200));
  EXPECT_FALSE(f.q->find("gone"));
  f.q->run_once(at(5000));
  EXPECT_EQ(f.server.sent.size(), 2u) << "no reminder and no phantom recovery";
}

TEST(NotificationQueue, AnIncidentForgottenWithoutARecoveryIsAWarning) {
  // A schedule with `report = critical,warning` never delivers the OK: the
  // incident goes silent instead of recovering. That cannot be told from a
  // schedule that was removed, but it is worth more than a debug line.
  nf::policy p = changes();
  p.forget_after = std::chrono::seconds(600);
  queue_fixture f(p);
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->observe("disk", status::critical, "r", at(60));
  f.q->run_once(at(60));
  f.q->observe("quiet", status::ok, "r", at(0));
  f.q->observe("quiet", status::ok, "r", at(60));
  ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
  f.q->run_once(at(1000));
  ASSERT_FALSE(f.q->find("disk"));
  ASSERT_FALSE(f.q->find("quiet"));
  ASSERT_EQ(f.warnings.size(), 1u) << "only the open incident is worth a warning";
  EXPECT_NE(f.warnings[0].find("disk"), std::string::npos) << f.warnings[0];
  EXPECT_NE(f.warnings[0].find("no recovery"), std::string::npos) << f.warnings[0];
  EXPECT_NE(f.warnings[0].find("report"), std::string::npos) << f.warnings[0];
}

TEST(NotificationQueue, ManyIncidentsForgottenAtOnceAreNotALineEach) {
  nf::policy p = changes();
  p.forget_after = std::chrono::seconds(600);
  queue_fixture f(p);
  for (int i = 0; i < 20; ++i) {
    f.q->observe("c" + std::to_string(i), status::critical, "r", at(0));
    f.q->observe("c" + std::to_string(i), status::critical, "r", at(60));
  }
  f.q->run_once(at(60));
  ASSERT_EQ(f.kinds().size(), 20u);
  f.q->run_once(at(1000));
  EXPECT_EQ(f.q->tracked(), 0u);
  ASSERT_EQ(f.warnings.size(), 6u) << "five by name, then one for the rest";
  EXPECT_NE(f.warnings.back().find("15 more"), std::string::npos) << f.warnings.back();
}

TEST(NotificationQueue, TheChecksTrackedAreBoundedToo) {
  // A peer that can submit to the channel and varies the alias (or the
  // source, which is part of the key) makes a new check of every result.
  queue_fixture f(changes());
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->run_once(at(0));
  ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
  for (int i = 0; i < 6000; ++i) f.q->observe("flood-" + std::to_string(i), status::ok, "r", at(1 + i / 100));
  EXPECT_LE(f.q->tracked(), 1000u);
  EXPECT_TRUE(f.q->find("disk")) << "the check with an open incident is kept";
  EXPECT_TRUE(f.q->find("flood-5999")) << "the newest is tracked";
  EXPECT_FALSE(f.q->find("flood-0")) << "the oldest without an incident made room";
  const std::size_t before = f.warnings.size();
  f.q->run_once(at(100));
  ASSERT_EQ(f.warnings.size(), before + 1) << "one warning for the pass, not one per check forgotten";
  EXPECT_NE(f.warnings.back().find("5001"), std::string::npos) << f.warnings.back();
  f.q->run_once(at(101));
  EXPECT_EQ(f.warnings.size(), before + 1);

  // A key is bounded in length, and two long ones stay apart.
  const std::string a(100000, 'a');
  const std::string b = a + "b";
  f.q->observe(a, status::critical, "r", at(200));
  f.q->observe(b, status::ok, "r", at(200));
  const std::string ka = nf::notifier<std::string>::key_of(a);
  const std::string kb = nf::notifier<std::string>::key_of(b);
  EXPECT_LE(ka.size(), 256u);
  EXPECT_NE(ka, kb);
  EXPECT_EQ(f.q->find(ka).value().current.value(), status::critical);
  EXPECT_EQ(f.q->find(kb).value().current.value(), status::ok);
  EXPECT_EQ(nf::notifier<std::string>::key_of("disk@web01"), "disk@web01") << "a key of a sensible length is kept as it is";
}

TEST(NotificationQueue, TheMostAreKeptWhenEveryCheckHasAnIncidentOpen) {
  queue_fixture f(changes(), std::string(), 100, 3);
  for (const char *alias : {"a", "b", "c"}) f.q->observe(alias, status::critical, "r", at(0));
  f.q->run_once(at(0));
  ASSERT_EQ(f.kinds().size(), 3u);
  f.q->observe("a", status::critical, "r", at(10));
  f.q->observe("d", status::critical, "r", at(20));
  EXPECT_EQ(f.q->tracked(), 3u);
  EXPECT_FALSE(f.q->find("b")) << "the open incident heard from longest ago made room";
  EXPECT_TRUE(f.q->find("a"));
  EXPECT_TRUE(f.q->find("d"));
}

TEST(NotificationQueue, SavedStateBeyondTheBoundIsNotLoaded) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-notify-%%%%-%%%%");
  const std::string file = (dir / "state.json").string();
  {
    queue_fixture f(changes(), file);
    for (int i = 0; i < 5; ++i) f.q->observe("c" + std::to_string(i), status::ok, "r", at(i));
    f.q->observe("open", status::critical, "r", at(0));
    f.q->run_once(at(5));
  }
  queue_fixture g(changes(), file, 100, 3);
  g.q->load(at(10));
  EXPECT_EQ(g.q->tracked(), 3u);
  EXPECT_TRUE(g.q->find("open"));
  EXPECT_TRUE(g.q->find("c4"));
  EXPECT_TRUE(g.q->find("c3"));
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

TEST(NotificationQueue, TheQueueIsBoundedAndDropsTheOldest) {
  queue_fixture f(changes(), std::string(), 2);
  f.server.up = false;
  f.q->observe("a", status::critical, "r", at(0));
  f.q->observe("b", status::critical, "r", at(0));
  f.q->observe("c", status::critical, "r", at(0));
  EXPECT_EQ(f.q->queued(), 2u);
  EXPECT_EQ(f.q->queued_for("a"), kind::none);
  EXPECT_EQ(f.stats->dropped, 1u);
  EXPECT_EQ(f.stats->queued, 2);
  ASSERT_FALSE(f.logged.empty());
  EXPECT_NE(f.logged.back().find("dropped the problem mail for a"), std::string::npos) << f.logged.back();

  // A dropped mail is still owed: the next result of its alias queues it again.
  f.server.up = true;
  f.q->run_once(at(1));
  f.q->observe("a", status::critical, "r", at(60));
  f.q->run_once(at(60));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:b", "problem:c", "problem:a"}));
}

TEST(NotificationQueue, AFullQueueIsNotChurnedByTheMailsItDropped) {
  queue_fixture f(changes(), std::string(), 2);
  f.server.up = false;
  for (const char *alias : {"a", "b", "c"}) f.q->observe(alias, status::critical, "r", at(0));
  ASSERT_EQ(f.stats->dropped, 1u);
  ASSERT_EQ(f.q->queued_for("a"), kind::none);
  const std::size_t warnings = f.logged.size();

  // The dropped alias keeps reporting while the queue is full: it stays out
  // rather than pushing out the next oldest, which would come back the same
  // way with its own next result.
  for (int i = 1; i <= 5; ++i) {
    for (const char *alias : {"a", "b", "c"}) f.q->observe(alias, status::critical, "r", at(i * 60));
  }
  EXPECT_EQ(f.stats->dropped, 1u);
  EXPECT_EQ(f.q->queued_for("a"), kind::none);
  EXPECT_EQ(f.q->queued_for("b"), kind::problem);
  EXPECT_EQ(f.q->queued_for("c"), kind::problem);
  EXPECT_EQ(f.logged.size(), warnings) << "one warning for the mail that was dropped, not one a result";

  // Once there is room the next result queues it again.
  f.server.up = true;
  f.q->run_once(at(300));
  f.q->observe("a", status::critical, "r", at(360));
  f.q->run_once(at(360));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:b", "problem:c", "problem:a"}));
  EXPECT_EQ(f.stats->dropped, 1u);
}

TEST(NotificationQueue, ADroppedReminderIsNotPushedBackOnEveryPass) {
  queue_fixture f(changes(1, 60), std::string(), 1);
  f.q->observe("a", status::critical, "r", at(0));
  f.q->run_once(at(0));
  ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:a"}));
  f.server.up = false;
  // The reminder for a is queued by the timer, then pushed out by b.
  f.q->run_once(at(60));
  ASSERT_EQ(f.q->queued_for("a"), kind::reminder);
  f.q->observe("b", status::critical, "r", at(61));
  ASSERT_EQ(f.q->queued_for("a"), kind::none);
  ASSERT_EQ(f.stats->dropped, 1u);
  for (int t = 62; t < 70; ++t) f.q->run_once(at(t));
  EXPECT_EQ(f.q->queued_for("b"), kind::problem) << "the overdue reminder does not push it out in turn";
  EXPECT_EQ(f.stats->dropped, 1u);
}

TEST(NotificationQueue, TheBackoffCountsFromWhenTheSendEnded) {
  // A server that takes the whole timeout to fail: the send lasts 30s.
  std::chrono::steady_clock::time_point watch;
  int attempts = 0;
  nf::notifier<std::string>::options o;
  o.name = "default";
  o.rules = changes();
  nf::notifier<std::string> q(
      o,
      [&](const nf::message<std::string> &, std::string &error) {
        ++attempts;
        watch += std::chrono::seconds(30);
        error = "timed out";
        return false;
      },
      nf::notifier<std::string>::log_function(), std::make_shared<nf::counters>(), []() { return t0; }, []() { return std::string("incident"); },
      [&watch]() { return watch; });
  q.observe("disk", status::critical, "r", at(0));
  // The pass began at 0 and the send ended at 30: the retry is 5s after
  // that, not 5s after the pass began, which would be 25s ago.
  EXPECT_EQ(q.run_once(at(0)), at(35));
  EXPECT_EQ(q.run_once(at(30)), at(35));
  EXPECT_EQ(attempts, 1);
  EXPECT_EQ(q.run_once(at(35)), at(75)) << "30s for the attempt, then 10s";
  EXPECT_EQ(attempts, 2);
}

TEST(NotificationQueue, AMailIsStampedWithWhenItWentOutNotWhenThePassBegan) {
  std::chrono::steady_clock::time_point watch;
  nf::notifier<std::string>::options o;
  o.name = "default";
  o.rules = changes(1, 300);
  nf::notifier<std::string> q(
      o,
      [&](const nf::message<std::string> &, std::string &) {
        watch += std::chrono::seconds(20);
        return true;
      },
      nf::notifier<std::string>::log_function(), std::make_shared<nf::counters>(), []() { return t0; }, []() { return std::string("incident"); },
      [&watch]() { return watch; });
  q.observe("disk", status::critical, "r", at(0));
  q.run_once(at(0));
  EXPECT_EQ(q.find("disk").value().last_sent, at(20));
}

TEST(NotificationQueue, TimeNobodyWasRunningIsNotCountedAgainstTheChecks) {
  nf::policy p = changes();
  p.forget_after = std::chrono::seconds(900);
  queue_fixture f(p);
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->observe("disk", status::critical, "r", at(300));
  f.q->run_once(at(300));
  ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));

  // The host slept for an hour (or the clock was set an hour ahead). Left
  // alone, the alias is silent for longer than forget after and its incident
  // forgotten.
  f.q->skip(std::chrono::seconds(3600));
  f.q->run_once(at(3900));
  ASSERT_TRUE(f.q->find("disk")) << "still known: nobody was there to report";
  EXPECT_TRUE(f.q->find("disk").value().notified);

  // The next result carries on the incident rather than opening another,
  // and the recovery is mailed in its thread.
  f.q->observe("disk", status::critical, "r", at(3905));
  f.q->run_once(at(3905));
  f.q->observe("disk", status::ok, "r", at(4205));
  f.q->run_once(at(4205));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "recovery:disk"}));
  EXPECT_EQ(f.server.sent[1].incident, f.server.sent[0].incident);

  // A check that really stopped reporting is still forgotten.
  f.q->run_once(at(4205 + 3 * 3600));
  EXPECT_FALSE(f.q->find("disk"));
}

TEST(NotificationQueue, StateIsSavedWhenItStopsAndReadBackAndCorruptStateIsIgnored) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-notify-%%%%-%%%%");
  const std::string file = (dir / "sub" / "smtp-default.json").string();
  {
    queue_fixture f(changes(), file);
    f.q->observe("disk", status::critical, "r", at(0));
    f.q->observe("disk", status::critical, "r", at(60));
    f.q->run_once(at(60));
    ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
    EXPECT_FALSE(boost::filesystem::exists(file)) << "nothing is written while it runs";
    f.q->stop();
    EXPECT_TRUE(boost::filesystem::exists(file)) << "saved when it stops";
  }
  {
    queue_fixture f(changes(), file);
    f.q->load(at(120));
    ASSERT_TRUE(f.q->find("disk"));
    EXPECT_EQ(f.q->find("disk").value().incident, "incident-1");
    // Still open: the recovery is owed and threads onto it.
    f.q->observe("disk", status::ok, "r", at(120));
    f.q->run_once(at(120));
    ASSERT_EQ(f.kinds(), (std::vector<std::string>{"recovery:disk"}));
    EXPECT_EQ(f.server.sent[0].incident, "incident-1");
  }
  {
    // The agent was down for a day: that is not silence, and the check is
    // still known as it was when it stopped (OK, nothing open).
    queue_fixture f(changes(), file);
    f.q->load(at(100000));
    ASSERT_TRUE(f.q->find("disk"));
    EXPECT_EQ(f.q->find("disk").value().current.value(), status::ok);
    EXPECT_FALSE(f.q->find("disk").value().notified);
  }
  {
    std::ofstream(file, std::ios::trunc) << "{\"version\":1,\"alia";
    queue_fixture f(changes(), file);
    f.q->load(at(120));
    EXPECT_FALSE(f.q->find("disk"));
    ASSERT_EQ(f.logged.size(), 1u);
    EXPECT_NE(f.logged[0].find("ignoring the saved notification state"), std::string::npos) << f.logged[0];
    // ... and is replaced when this one stops.
    f.q->observe("disk", status::critical, "r", at(130));
    f.q->run_once(at(130));
    f.q->close();
    queue_fixture g(changes(), file);
    g.q->load(at(140));
    EXPECT_TRUE(g.q->find("disk"));
  }
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

TEST(NotificationQueue, StateThatCannotBeSavedIsLogged) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-notify-%%%%-%%%%");
  boost::filesystem::create_directories(dir);
  // A directory where the file should be: it cannot be written.
  boost::filesystem::create_directories(dir / "state.json");
  queue_fixture f(changes(), (dir / "state.json").string());
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->run_once(at(0));
  f.q->observe("disk", status::ok, "r", at(100));
  f.q->run_once(at(100));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "recovery:disk"})) << "mail goes out whether or not the state can be saved";
  f.q->close();
  int complaints = 0;
  for (const auto &l : f.logged) complaints += l.find("could not save") != std::string::npos ? 1 : 0;
  EXPECT_EQ(complaints, 1);
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

TEST(NotificationQueue, TheThreadSendsAndStopsAndStartsAgain) {
  std::mutex m;
  std::vector<std::string> sent;
  nf::notifier<std::string>::options o;
  o.name = "default";
  o.rules = changes();
  auto stats = std::make_shared<nf::counters>();
  nf::notifier<std::string> q(
      o,
      [&](const nf::message<std::string> &msg, std::string &) {
        std::lock_guard<std::mutex> lock(m);
        sent.push_back(nf::kind_name(msg.what));
        return true;
      },
      nf::notifier<std::string>::log_function(), stats);
  std::vector<std::string> reports;
  const auto report = [&reports](const std::string &text) { reports.push_back(text); };
  const auto wait_for = [&](const std::size_t n) {
    for (int i = 0; i < 500; ++i) {
      {
        std::lock_guard<std::mutex> lock(m);
        if (sent.size() >= n) return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
  };

  q.start(report);
  EXPECT_TRUE(q.running());
  q.observe("disk", status::critical, "r");
  EXPECT_TRUE(wait_for(1));
  q.stop();
  EXPECT_FALSE(q.running());

  // Results while stopped are tracked; the mail waits for the thread.
  q.observe("disk", status::ok, "r");
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  {
    std::lock_guard<std::mutex> lock(m);
    EXPECT_EQ(sent.size(), 1u);
  }
  q.start(report);
  EXPECT_TRUE(wait_for(2));
  {
    std::lock_guard<std::mutex> lock(m);
    EXPECT_EQ(sent, (std::vector<std::string>{"problem", "recovery"}));
  }
  EXPECT_TRUE(reports.empty());
  // The destructor stops it.
}

TEST(NotificationQueue, AClosedNotifierRefusesResultsAndNeverWritesItsStateAgain) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-notify-%%%%-%%%%");
  const std::string file = (dir / "state.json").string();
  const auto read = [&file]() {
    std::ifstream in(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  {
    queue_fixture f(changes(), file);
    f.q->observe("disk", status::critical, "r", at(0));
    // What a settings reload does to the notifier a result is still holding.
    f.q->close();
    ASSERT_NE(read().find("\"disk\""), std::string::npos) << "saved when it was closed";
    // The result that raced the reload is refused, so the caller hands it to
    // the notifier that replaced this one instead of losing it here.
    EXPECT_FALSE(f.q->observe("late", status::critical, "r", at(1)));
    EXPECT_FALSE(f.q->find("late"));
    // The notifier that replaced it has saved its own state since.
    std::ofstream(file, std::ios::binary | std::ios::trunc) << "the next notifier's state";
    f.q->run_once(at(60));
    EXPECT_FALSE(f.q->save_now(at(61)));
    f.q->start([](const std::string &) {});
    EXPECT_FALSE(f.q->running()) << "a closed notifier does not start again";
    // ... and the old one is let go of.
  }
  EXPECT_EQ(read(), "the next notifier's state") << "a stopped notifier wrote over its successor's state";
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

TEST(NotificationQueue, ASendThatThrowsCountsAsAFailure) {
  nf::notifier<std::string>::options o;
  o.name = "default";
  o.rules = changes();
  auto stats = std::make_shared<nf::counters>();
  std::vector<std::string> logged;
  nf::notifier<std::string> q(
      o, [](const nf::message<std::string> &, std::string &) -> bool { throw std::runtime_error("boom"); },
      [&logged](nf::log_level, const std::string &t) { logged.push_back(t); }, stats);
  q.observe("disk", status::critical, "r", at(0));
  q.run_once(at(0));
  EXPECT_EQ(stats->failed, 1u);
  ASSERT_FALSE(logged.empty());
  EXPECT_NE(logged.back().find("boom"), std::string::npos);
}

TEST(NotificationQueue, ASendThatThrowsSomethingElseCountsAsAFailureToo) {
  nf::notifier<std::string>::options o;
  o.name = "default";
  o.rules = changes();
  auto stats = std::make_shared<nf::counters>();
  std::vector<std::string> logged;
  int calls = 0;
  nf::notifier<std::string> q(
      o,
      [&calls](const nf::message<std::string> &, std::string &) -> bool {
        ++calls;
        throw 42;
      },
      [&logged](nf::log_level, const std::string &t) { logged.push_back(t); }, stats);
  q.observe("disk", status::critical, "r", at(0));
  q.run_once(at(0));
  EXPECT_EQ(stats->failed, 1u);
  EXPECT_EQ(q.queued_for("disk"), kind::problem);
  ASSERT_FALSE(logged.empty());
  EXPECT_NE(logged.back().find("could not send the problem mail for disk"), std::string::npos) << logged.back();
  q.run_once(at(4));
  EXPECT_EQ(calls, 1);
  q.run_once(at(5));
  EXPECT_EQ(calls, 2) << "retried like any failure, not left marked as sending";
}

TEST(NotificationQueue, AStateThatBecameEmptyReplacesWhatWasSaved) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-notify-%%%%-%%%%");
  const std::string file = (dir / "state.json").string();
  nf::policy p = changes();
  p.forget_after = std::chrono::hours(1);
  {
    queue_fixture f(p, file);
    f.q->observe("disk", status::ok, "r", at(0));
  }
  {
    queue_fixture f(p, file);
    f.q->load(at(10));
    ASSERT_TRUE(f.q->find("disk"));
    f.q->run_once(at(10 + 2 * 3600));
    ASSERT_FALSE(f.q->find("disk")) << "silent for longer than forget after";
  }
  queue_fixture g(p, file);
  g.q->load(at(10 + 2 * 3600));
  EXPECT_FALSE(g.q->find("disk")) << "the forgotten check must not come back from what was saved before";
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

// --- forget after, notify removed, and time the agent was down ---------------------
//
// No rule depends on how often a check reports: a check is forgotten once it
// has been silent for `forget after`, and the time the agent was not running
// is not silence.

namespace {
const long long hour = 3600;
const long long day = 24 * hour;

nf::policy forgetting(nf::policy p, const long long forget_after, const bool notify_removed = false) {
  p.forget_after = std::chrono::seconds(forget_after);
  p.notify_removed = notify_removed;
  return p;
}

// A pass of the notifier's thread every ten minutes from `from` to `to`, both
// included.
void passes(queue_fixture &f, const long long from, const long long to) {
  for (long long t = from; t <= to; t += 600) f.q->run_once(at(t));
}

std::string temp_state_file(boost::filesystem::path &dir) {
  dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-notify-%%%%-%%%%");
  return (dir / "state.json").string();
}
}  // namespace

TEST(NotificationForget, SlowCheckSurvives) {
  queue_fixture f(forgetting(changes(), 48 * hour));
  feed_slowly(f, "backup", {{0, status::critical}, {day, status::critical}, {2 * day, status::ok}});
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:backup", "recovery:backup"}));
}

TEST(NotificationForget, WeeklyCheck) {
  const long long week = 7 * day;
  queue_fixture f(forgetting(changes(), 200 * hour));
  feed_slowly(f, "certs", {{0, status::critical}, {week, status::ok}});
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:certs", "recovery:certs"}));
}

TEST(NotificationForget, CheckRemovedIncidentOpen) {
  queue_fixture f(forgetting(changes(1, 4 * hour), 48 * hour, false));
  f.q->observe("disk", status::critical, "r", at(0));
  passes(f, 0, 48 * hour);
  ASSERT_TRUE(f.q->find("disk")) << "silent for exactly forget after: still tracked";
  std::vector<std::string> expected{"problem:disk"};
  for (int i = 0; i < 12; ++i) expected.push_back("reminder:disk");
  EXPECT_EQ(f.kinds(), expected) << "reminders every 4h until it is forgotten";
  f.q->run_once(at(48 * hour + 1));
  EXPECT_FALSE(f.q->find("disk"));
  ASSERT_EQ(f.warnings.size(), 1u);
  EXPECT_NE(f.warnings[0].find("disk"), std::string::npos) << f.warnings[0];
  EXPECT_NE(f.warnings[0].find("report = all"), std::string::npos) << f.warnings[0];
  passes(f, 49 * hour, 60 * hour);
  EXPECT_EQ(f.kinds(), expected) << "no mail about the removal";
}

TEST(NotificationForget, CheckRemovedMailWanted) {
  queue_fixture f(forgetting(changes(), 48 * hour, true));
  f.q->observe("disk", status::critical, "last words", at(0));
  passes(f, 0, 48 * hour);
  ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
  ASSERT_TRUE(f.q->find("disk"));
  f.q->run_once(at(48 * hour + 1));
  ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "removed:disk"}));
  const nf::message<std::string> &removed = f.server.sent[1];
  EXPECT_EQ(removed.told, status::unknown);
  EXPECT_EQ(removed.incident, f.server.sent[0].incident) << "in the incident's thread";
  EXPECT_EQ(removed.about.kind, "removed");
  EXPECT_EQ(removed.about.incident, f.server.sent[0].incident);
  EXPECT_EQ(removed.about.previous, "CRITICAL") << "the status it was last in";
  EXPECT_EQ(removed.about.duration, "2d") << "how long it has been silent";
  EXPECT_EQ(removed.payload, "last words");
  EXPECT_FALSE(f.q->find("disk")) << "gone once the mail is sent";
  passes(f, 49 * hour, 60 * hour);
  EXPECT_EQ(f.server.sent.size(), 2u);
}

TEST(NotificationForget, RemovalMailFailsThenSucceeds) {
  queue_fixture f(forgetting(changes(), 48 * hour, true));
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->run_once(at(0));
  f.server.up = false;
  f.q->run_once(at(48 * hour + 1));
  EXPECT_EQ(f.server.attempts, 2);
  EXPECT_TRUE(f.q->find("disk")) << "kept while the mail is owed";
  EXPECT_EQ(f.q->queued_for("disk"), kind::removed);
  f.q->run_once(at(48 * hour + 3));
  EXPECT_EQ(f.server.attempts, 2) << "backing off";
  f.server.up = true;
  f.q->run_once(at(48 * hour + 6));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "removed:disk"}));
  EXPECT_FALSE(f.q->find("disk"));
  passes(f, 49 * hour, 60 * hour);
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "removed:disk"})) << "exactly one";
}

TEST(NotificationForget, ResultArrivesWhileRemovalIsOwed) {
  queue_fixture f(forgetting(changes(), 48 * hour, true));
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->run_once(at(0));
  const std::string incident = f.q->find("disk").value().incident;
  f.server.up = false;
  passes(f, 600, 48 * hour + 600);
  ASSERT_EQ(f.q->queued_for("disk"), kind::removed);
  f.q->observe("disk", status::critical, "back", at(49 * hour));
  EXPECT_EQ(f.q->queued_for("disk"), kind::none) << "the removal is cancelled";
  f.server.up = true;
  passes(f, 49 * hour, 50 * hour);
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"})) << "no removed mail, and no second problem mail";
  ASSERT_TRUE(f.q->find("disk"));
  EXPECT_EQ(f.q->find("disk").value().incident, incident) << "the incident continues";
  f.q->observe("disk", status::ok, "ok", at(50 * hour));
  f.q->run_once(at(50 * hour));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "recovery:disk"}));
  EXPECT_EQ(f.server.sent[1].incident, incident);
}

namespace {
// One standalone `removed` mail for `alias`, the last thing heard being
// `last`, after which the check is gone.
void expect_one_standalone_removal(queue_fixture &f, const std::string &alias, const std::string &last) {
  ASSERT_EQ(f.kinds(), (std::vector<std::string>{"removed:" + alias}));
  const nf::message<std::string> &m = f.server.sent[0];
  EXPECT_EQ(m.told, status::unknown);
  EXPECT_EQ(m.incident, "") << "no incident to thread on: a mail of its own";
  EXPECT_EQ(m.about.kind, "removed");
  EXPECT_EQ(m.about.incident, "");
  EXPECT_EQ(m.about.previous, last);
  EXPECT_EQ(m.about.duration, "2d");
  EXPECT_FALSE(f.q->find(alias)) << "gone once the mail is sent";
}
}  // namespace

TEST(NotificationForget, CheckRemovedWhileOk) {
  queue_fixture f(forgetting(changes(), 48 * hour, true));
  f.q->observe("disk", status::ok, "fine", at(0));
  passes(f, 0, 48 * hour);
  EXPECT_TRUE(f.server.sent.empty());
  f.q->run_once(at(48 * hour + 1));
  ASSERT_NO_FATAL_FAILURE(expect_one_standalone_removal(f, "disk", "OK"));
  EXPECT_EQ(f.server.sent[0].payload, "fine");
  EXPECT_TRUE(f.warnings.empty());
}

TEST(NotificationForget, CheckRemovedWhileOkMailNotWanted) {
  queue_fixture f(forgetting(changes(), 48 * hour, false));
  f.q->observe("disk", status::ok, "r", at(0));
  passes(f, 0, 48 * hour + 600);
  EXPECT_FALSE(f.q->find("disk"));
  EXPECT_TRUE(f.server.sent.empty());
  EXPECT_TRUE(f.warnings.empty());
}

TEST(NotificationForget, ProblemNeverMailed) {
  queue_fixture f(forgetting(changes(2), 48 * hour, true));
  f.q->observe("disk", status::critical, "broken", at(0));
  passes(f, 0, 48 * hour);
  EXPECT_TRUE(f.server.sent.empty()) << "one CRITICAL is not confirmed with confirm = 2";
  f.q->run_once(at(48 * hour + 1));
  ASSERT_NO_FATAL_FAILURE(expect_one_standalone_removal(f, "disk", "CRITICAL"));
  EXPECT_EQ(f.server.sent[0].payload, "broken") << "said with the result that was not counted yet";
}

TEST(NotificationForget, BelowTheMinimum) {
  queue_fixture f(forgetting(changes(1, 0, status::critical), 48 * hour, true));
  f.q->observe("disk", status::warning, "meh", at(0));
  passes(f, 0, 48 * hour);
  EXPECT_TRUE(f.server.sent.empty());
  f.q->run_once(at(48 * hour + 1));
  ASSERT_NO_FATAL_FAILURE(expect_one_standalone_removal(f, "disk", "WARNING"));
}

TEST(NotificationForget, RemovedOkCheckAfterARestart) {
  boost::filesystem::path dir;
  const std::string file = temp_state_file(dir);
  const nf::policy p = forgetting(changes(), 48 * hour, true);
  {
    queue_fixture f(p, file, 100, 1000, true);
    f.q->observe("disk", status::ok, "fine", at(0));
    f.now = at(hour);
    f.q->save_now(at(hour));
  }
  {
    queue_fixture f(p, file, 100, 1000, true);
    f.now = at(73 * hour);
    f.q->load(at(73 * hour));
    passes(f, 73 * hour, 120 * hour);
    EXPECT_TRUE(f.server.sent.empty());
    f.q->run_once(at(120 * hour + 1));
    ASSERT_NO_FATAL_FAILURE(expect_one_standalone_removal(f, "disk", "OK"));
    EXPECT_EQ(f.server.sent[0].payload, "kept: fine") << "built from what was kept";
  }
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

TEST(NotificationForget, EvictedByTheBound) {
  // The bound on the checks tracked is what keeps a flood of names from
  // growing memory: it must not turn the flood into mail.
  queue_fixture f(forgetting(changes(), 48 * hour, true), std::string(), 100, 3);
  for (int i = 0; i < 10; ++i) f.q->observe("c" + std::to_string(i), status::ok, "r", at(i));
  EXPECT_EQ(f.q->tracked(), 3u);
  passes(f, 0, 48 * hour);
  EXPECT_TRUE(f.server.sent.empty()) << "the checks that made room sent nothing";
  f.q->run_once(at(48 * hour + 600));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"removed:c7", "removed:c8", "removed:c9"}));
  EXPECT_EQ(f.q->tracked(), 0u);
}

TEST(NotificationForget, ManyRemovedAtOnce) {
  // One configuration change removes 200 schedules: 200 mails, through a
  // queue of 100. A removal waits for room rather than pushing out what is
  // queued (a problem mail would be the first to go), so nothing is
  // dropped: they go out over the next passes, and each check is forgotten
  // as its mail is sent.
  queue_fixture f(forgetting(changes(), 48 * hour, true));
  for (int i = 0; i < 200; ++i) f.q->observe("c" + std::to_string(i), status::ok, "r", at(0));
  f.q->run_once(at(48 * hour + 1));
  EXPECT_EQ(f.server.sent.size(), 100u);
  EXPECT_EQ(f.q->tracked(), 100u) << "the others still owe their mail";
  ASSERT_EQ(f.warnings.size(), 1u) << "said once, not per check";
  EXPECT_NE(f.warnings[0].find("100 removal mails wait"), std::string::npos) << f.warnings[0];
  f.q->run_once(at(48 * hour + 2));
  EXPECT_EQ(f.server.sent.size(), 200u);
  EXPECT_EQ(f.q->tracked(), 0u) << "nothing lingers";
  EXPECT_EQ(f.stats->dropped, 0u) << "nothing dropped";
  EXPECT_EQ(f.warnings.size(), 1u);

  // With the server down the queue fills with removals and waits; a problem
  // mail that arrives meanwhile still gets in, at the cost of a removal,
  // which is counted as dropped and queued again once there is room.
  queue_fixture g(forgetting(changes(), 48 * hour, true));
  g.server.up = false;
  for (int i = 0; i < 150; ++i) g.q->observe("c" + std::to_string(i), status::ok, "r", at(0));
  g.q->run_once(at(48 * hour + 1));
  EXPECT_EQ(g.q->queued(), 100u);
  g.q->observe("disk", status::critical, "r", at(48 * hour + 2));
  EXPECT_EQ(g.q->queued_for("disk"), kind::problem);
  EXPECT_EQ(g.stats->dropped, 1u);
  g.server.up = true;
  for (long long t = 48 * hour + 3; t < 48 * hour + 3600; t += 60) g.q->run_once(at(t));
  EXPECT_EQ(g.server.sent.size(), 151u) << "150 removals and the problem, each once";
  EXPECT_EQ(g.q->tracked(), 1u) << "only the check that is still reporting";
}

TEST(NotificationForget, WhatIsKeptIsBounded) {
  // Kept only when the target mails removals, and at most kept_bytes for a
  // check, or kept_bytes_open for one with an incident open.
  {
    queue_fixture f(forgetting(changes(), 48 * hour, false), std::string(), 100, 1000, true);
    f.q->observe("disk", status::critical, "r", at(0));
    EXPECT_TRUE(f.q->find("disk").value().kept.empty()) << "nothing to mail a removal for";
  }
  queue_fixture f(forgetting(changes(), 48 * hour, true), std::string(), 100, 1000, true);
  f.q->observe("ok", status::ok, std::string(400, 'o'), at(0));
  EXPECT_EQ(f.q->find("ok").value().kept.size(), 400u);
  f.q->observe("big", status::ok, std::string(600, 'o'), at(0));
  EXPECT_TRUE(f.q->find("big").value().kept.empty()) << "over 512 bytes: not kept";
  f.q->observe("open", status::critical, std::string(1000, 'x'), at(0));
  EXPECT_EQ(f.q->find("open").value().kept.size(), 1000u) << "an incident may keep up to 1 KiB";
  f.q->observe("huge", status::critical, std::string(1100, 'x'), at(0));
  EXPECT_TRUE(f.q->find("huge").value().kept.empty());

  // The worst a state file can be: every check at the bound, with the
  // longest key and the most kept.
  nf::entry_map m;
  for (int i = 0; i < 1000; ++i) {
    std::string key = std::to_string(i);
    key += std::string(256 - key.size(), 'k');
    nf::entry &e = m[key];
    run(e, changes(), {status::warning, status::critical});
    e.candidate = status::ok;
    e.kept = std::string(1024, 'x');
  }
  const std::size_t size = nf::serialize(m, at(1000)).size();
  std::cout << "worst-case state file: " << size << " bytes" << std::endl;
  EXPECT_LE(size, 2u * 1024u * 1024u) << size;
  // ... and with no incident open, so 512 bytes kept.
  for (auto &kv : m) {
    kv.second.notified.reset();
    kv.second.incident.clear();
    kv.second.kept = std::string(512, 'x');
  }
  const std::size_t quiet = nf::serialize(m, at(1000)).size();
  std::cout << "worst-case state file, no incident: " << quiet << " bytes" << std::endl;
  EXPECT_LE(quiet, 1024u * 1024u) << quiet;
}

TEST(NotificationForget, AgentDown) {
  boost::filesystem::path dir;
  const std::string file = temp_state_file(dir);
  const nf::policy p = forgetting(changes(1, 4 * hour), 48 * hour);
  {
    queue_fixture f(p, file);
    f.q->observe("disk", status::critical, "r", at(0));
    f.q->run_once(at(0));
    ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
    // Saved and stopped an hour later.
    f.now = at(hour);
    f.q->save_now(at(hour));
  }
  {
    queue_fixture f(p, file);
    f.now = at(73 * hour);
    f.q->load(at(73 * hour));
    ASSERT_TRUE(f.q->find("disk")) << "72 hours down ages nothing";
    const nf::entry e = f.q->find("disk").value();
    EXPECT_EQ(e.notified.value(), status::critical) << "the incident is still open";
    EXPECT_EQ(e.since, at(0)) << "it really began then";
    EXPECT_FALSE(nf::reminder_due(e, p, at(76 * hour - 1)));
    EXPECT_TRUE(nf::reminder_due(e, p, at(76 * hour))) << "the next reminder is 3h after the load, not overdue";
    f.q->observe("disk", status::critical, "r", at(75 * hour));
    f.q->run_once(at(75 * hour));
    f.q->run_once(at(76 * hour - 1));
    EXPECT_TRUE(f.server.sent.empty());
    f.q->run_once(at(76 * hour));
    EXPECT_EQ(f.kinds(), (std::vector<std::string>{"reminder:disk"}));
    EXPECT_EQ(f.server.sent[0].incident, "incident-1");
  }
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

TEST(NotificationForget, AgentDownCheckThenRemoved) {
  boost::filesystem::path dir;
  const std::string file = temp_state_file(dir);
  const nf::policy p = forgetting(changes(), 48 * hour);
  {
    queue_fixture f(p, file);
    f.q->observe("disk", status::critical, "r", at(0));
    f.q->run_once(at(0));
    f.now = at(hour);
    f.q->save_now(at(hour));
  }
  {
    queue_fixture f(p, file);
    f.now = at(73 * hour);
    f.q->load(at(73 * hour));
    passes(f, 73 * hour, 120 * hour);
    EXPECT_TRUE(f.q->find("disk")) << "47 hours after the load it has been silent for 48";
    f.q->run_once(at(120 * hour + 1));
    EXPECT_FALSE(f.q->find("disk"));
  }
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

TEST(NotificationForget, NoPeriodAssumed) {
  queue_fixture f(forgetting(changes(), 48 * hour));
  for (long long t = 0; t <= 2 * day; t += 60) f.q->observe("fast", status::critical, "r", at(t));
  for (long long t = 0; t <= 2 * day; t += day) f.q->observe("slow", status::critical, "r", at(t));
  f.q->run_once(at(2 * day));
  f.q->run_once(at(2 * day + 48 * hour));
  EXPECT_TRUE(f.q->find("fast"));
  EXPECT_TRUE(f.q->find("slow"));
  f.q->run_once(at(2 * day + 48 * hour + 1));
  EXPECT_FALSE(f.q->find("fast"));
  EXPECT_FALSE(f.q->find("slow"));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:fast", "problem:slow"}));
}

TEST(NotificationForget, ForgetAfterZero) {
  queue_fixture f(forgetting(changes(), 0, true));
  f.q->observe("disk", status::critical, "r", at(0));
  for (long long t = 0; t <= 30 * day; t += hour) f.q->run_once(at(t));
  EXPECT_TRUE(f.q->find("disk"));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
}

TEST(NotificationForget, OldStateFile) {
  // Written before saved_at existed, with the interval it no longer keeps.
  const std::string old =
      "{\"version\":1,\"aliases\":{\"disk\":{\"current\":2,\"since\":1800000000,\"count\":3,\"last_seen\":1800000600,\"interval\":300,"
      "\"notified\":2,\"incident\":\"abc\",\"last_sent\":1800000000}}}";
  const nf::entry_map m = nf::deserialize(old, at(100000));
  ASSERT_EQ(m.count("disk"), 1u);
  EXPECT_EQ(m.at("disk").last_seen, at(600)) << "no saved_at: shifted by nothing";
  EXPECT_EQ(m.at("disk").last_sent, at(0));
  EXPECT_EQ(m.at("disk").incident, "abc");
  // A saved_at ahead of now (a clock set back) shifts by nothing either.
  const std::string ahead = "{\"version\":1,\"saved_at\":1900000000,\"aliases\":{\"disk\":{\"current\":2,\"since\":1800000000,\"last_seen\":1800000600}}}";
  EXPECT_EQ(nf::deserialize(ahead, at(100000)).at("disk").last_seen, at(600));
}

TEST(NotificationForget, BadValue) {
  std::string problems;
  const nf::policy p = nf::parse_policy("changes", "1", "0", "warning", "banana", "", problems);
  EXPECT_EQ(p.forget_after, std::chrono::hours(48)) << "the default is kept";
  EXPECT_NE(problems.find("forget after = banana"), std::string::npos) << problems;
  EXPECT_FALSE(p.notify_removed);
}

// --- around the spec ---------------------------------------------------------------

TEST(NotificationForget, ThePolicyReadsForgetAfterAndNotifyRemoved) {
  std::string problems;
  const nf::policy d = nf::parse_policy("changes", "", "", "", "", "", problems);
  EXPECT_EQ(d.forget_after, std::chrono::hours(48));
  EXPECT_FALSE(d.notify_removed);
  const nf::policy p = nf::parse_policy("changes", "", "", "", "200h", "true", problems);
  EXPECT_EQ(p.forget_after, std::chrono::hours(200));
  EXPECT_TRUE(p.notify_removed);
  EXPECT_EQ(nf::parse_policy("changes", "", "", "", "0", "false", problems).forget_after.count(), 0);
  EXPECT_EQ(nf::parse_policy("changes", "", "", "", "5s", "", problems).forget_after, std::chrono::seconds(5));
  EXPECT_TRUE(problems.empty()) << problems;
  nf::parse_policy("changes", "", "", "", "", "maybe", problems);
  EXPECT_NE(problems.find("notify removed = maybe"), std::string::npos) << problems;
  EXPECT_NE(p, d);
}

TEST(NotificationForget, TimeStandsStillWhileTheAgentIsDown) {
  nf::entry_map m;
  nf::entry &e = m["disk"];
  run(e, changes(), {status::critical});
  ASSERT_TRUE(e.notified);
  // Saved at 100s, read back an hour later.
  const nf::entry b = nf::deserialize(nf::serialize(m, at(100)), at(100 + hour)).at("disk");
  EXPECT_EQ(b.last_seen, e.last_seen + std::chrono::hours(1));
  EXPECT_EQ(b.last_sent, e.last_sent + std::chrono::hours(1));
  EXPECT_EQ(b.since, e.since) << "since is when it really began";
  // Read back at the moment it was saved: nothing moves.
  EXPECT_EQ(nf::deserialize(nf::serialize(m, at(100)), at(100)).at("disk").last_seen, e.last_seen);
}

TEST(NotificationForget, ARemovalAfterARestartIsMailedWithWhatWasKept) {
  // The result a mail is said with is not saved, but what the client keeps
  // of it is, for an open incident: a check removed by the restart (or the
  // settings reload) that dropped it can still be mailed about.
  boost::filesystem::path dir;
  const std::string file = temp_state_file(dir);
  const nf::policy p = forgetting(changes(), 48 * hour, true);
  {
    queue_fixture f(p, file, 100, 1000, true);
    f.q->observe("disk", status::critical, "last words", at(0));
    f.q->run_once(at(0));
  }
  {
    queue_fixture f(p, file, 100, 1000, true);
    f.q->load(at(hour));
    passes(f, hour, 50 * hour);
    ASSERT_EQ(f.kinds(), (std::vector<std::string>{"removed:disk"}));
    EXPECT_EQ(f.server.sent[0].payload, "kept: last words");
    EXPECT_EQ(f.server.sent[0].incident, "incident-1");
    EXPECT_FALSE(f.q->find("disk"));
  }
  {
    // Without a way to keep it, the removal cannot be mailed: it is logged.
    queue_fixture f(p, file);
    f.q->observe("disk", status::critical, "r", at(0));
    f.q->run_once(at(0));
  }
  {
    queue_fixture f(p, file);
    f.q->load(at(hour));
    passes(f, hour, 50 * hour);
    EXPECT_TRUE(f.server.sent.empty());
    EXPECT_FALSE(f.q->find("disk"));
    ASSERT_EQ(f.warnings.size(), 1u);
    EXPECT_NE(f.warnings[0].find("disk"), std::string::npos) << f.warnings[0];
  }
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

TEST(NotificationForget, AnOwedRemovalThatIsBackingOffDoesNotSpin) {
  queue_fixture f(forgetting(changes(1, 4 * hour), 48 * hour, true));
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->run_once(at(0));
  f.server.up = false;
  // A reminder is backing off when the check is forgotten: the removal takes
  // its place, and its backoff.
  f.q->run_once(at(48 * hour));
  ASSERT_EQ(f.q->queued_for("disk"), kind::reminder);
  EXPECT_EQ(f.q->run_once(at(48 * hour + 1)), at(48 * hour + 5));
  EXPECT_EQ(f.q->queued_for("disk"), kind::removed);
  EXPECT_EQ(f.q->run_once(at(48 * hour + 2)), at(48 * hour + 5)) << "the removal is past due, its next attempt is what is due";
  f.server.up = true;
  f.q->run_once(at(48 * hour + 5));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "removed:disk"})) << "the reminder that never went out is not sent after it";
  EXPECT_FALSE(f.q->find("disk"));
}

TEST(NotificationForget, AResultDuringTheRemovalMailMakesItANewIncident) {
  // The mail went out, so the recipient was told the check is gone; the
  // result that arrived while it did means it is not. It stays tracked, and
  // a problem it is still in is a new incident.
  queue_fixture f(forgetting(changes(), 48 * hour, true));
  f.q->observe("disk", status::critical, "r", at(0));
  f.q->run_once(at(0));
  f.server.during_send = [&f]() { f.q->observe("disk", status::critical, "back", at(48 * hour + 1)); };
  f.q->run_once(at(48 * hour + 1));
  f.server.during_send = nullptr;
  ASSERT_TRUE(f.q->find("disk"));
  f.q->run_once(at(48 * hour + 2));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "removed:disk", "problem:disk"}));
  EXPECT_NE(f.server.sent[2].incident, f.server.sent[0].incident);
}

TEST(NotificationTracker, AStateFileIsValidUtf8WhateverTheChecksAreCalled) {
  // Boost.JSON writes any bytes and reads back only UTF-8: one bad alias
  // used to make the whole file unreadable, and the state of every check
  // of the target was lost at the next start.
  nf::entry_map m;
  run(m["caf\xC3\xA9"], changes(), {status::critical});
  run(m["latin1 caf\xE9"], changes(), {status::critical});
  run(m["cut \xE2\x82"], changes(), {status::critical});
  m["latin1 caf\xE9"].kept = "output \xFF";
  nf::entry_map back;
  ASSERT_NO_THROW(back = nf::deserialize(nf::serialize(m), at(100)));
  EXPECT_EQ(back.size(), 3u);
  EXPECT_EQ(back.count("caf\xC3\xA9"), 1u) << "valid UTF-8 is kept as it is";
  EXPECT_EQ(back.count("latin1 caf?"), 1u);
  EXPECT_EQ(back.count("cut ??"), 1u);
  EXPECT_EQ(back.at("latin1 caf?").kept, "output ?");

  EXPECT_EQ(nf::utf8_safe("\xF0\x9F\x98\x80 \xED\xA0\x80 \xC0\xAF"), "\xF0\x9F\x98\x80 ??? ??") << "no surrogates, no overlong forms";
  EXPECT_EQ(nf::utf8_prefix("a\xC3\xA9", 2), "a");
  EXPECT_EQ(nf::utf8_prefix("a\xC3\xA9", 3), "a\xC3\xA9");

  // A long alias is cut on a character, so its key is saved as it is and
  // found again after a restart.
  std::string alias;
  for (int i = 0; i < 200; ++i) alias += "\xC3\xA9";
  const std::string key = nf::notifier<std::string>::key_of(alias);
  EXPECT_EQ(nf::utf8_safe(key), key);
}

// --- the heartbeat -------------------------------------------------------------------
//
// A target that mails changes only sends nothing while all is well, and
// nothing when the agent is dead: `heartbeat` mails a summary every so often,
// so a missing one can be noticed.

namespace {

nf::policy beating(const long long heartbeat, nf::policy p = changes()) {
  p.heartbeat = std::chrono::seconds(heartbeat);
  return p;
}

// An entry with an incident open in `told`, its current status since `since`.
nf::entry open_incident(const status told, const long long since) {
  nf::entry e;
  e.current = told;
  e.since = at(since);
  e.count = 1;
  e.last_seen = at(since);
  e.notified = told;
  e.incident = "inc";
  e.last_sent = at(since);
  return e;
}

nf::entry fine(const long long since) {
  nf::entry e;
  e.current = status::ok;
  e.since = at(since);
  e.count = 1;
  e.last_seen = at(since);
  return e;
}

}  // namespace

TEST(NotificationHeartbeat, ThePolicyDefaultsToNoHeartbeat) {
  std::string problems;
  EXPECT_EQ(nf::parse_policy("changes", "", "", "", "", "", "", problems).heartbeat.count(), 0);
  EXPECT_EQ(nf::parse_policy("changes", "", "", "", "", "", problems).heartbeat.count(), 0) << "the six keys alone";
  EXPECT_EQ(nf::parse_policy("changes", "", "", "", "", "", "0", problems).heartbeat.count(), 0);
  EXPECT_TRUE(problems.empty()) << problems;
  EXPECT_EQ(nf::policy().heartbeat.count(), 0);
}

TEST(NotificationHeartbeat, ThePolicyReadsTheHeartbeatAsATime) {
  std::string problems;
  const nf::policy p = nf::parse_policy("changes", "", "", "", "", "", "24h", problems);
  EXPECT_EQ(p.heartbeat, std::chrono::hours(24));
  EXPECT_TRUE(problems.empty()) << problems;
  EXPECT_NE(p, changes()) << "a policy with a heartbeat is another policy";
  EXPECT_EQ(nf::parse_policy("changes", "", "", "", "", "", "30m", problems).heartbeat, std::chrono::minutes(30));
}

TEST(NotificationHeartbeat, AHeartbeatNeedsNotifyChanges) {
  for (const char *notify : {"all", ""}) {
    std::string problems;
    const nf::policy p = nf::parse_policy(notify, "", "", "", "", "", "1h", problems);
    EXPECT_EQ(p.heartbeat.count(), 0) << "ignored on a target that mails every result";
    EXPECT_NE(problems.find("heartbeat needs notify = changes"), std::string::npos) << problems;
  }
  // Nothing to say about a heartbeat that is off.
  std::string problems;
  nf::parse_policy("all", "", "", "", "", "", "0", problems);
  EXPECT_TRUE(problems.empty()) << problems;
}

TEST(NotificationHeartbeat, AHeartbeatThatIsNotATimeIsOffAndSaysSo) {
  std::string problems;
  const nf::policy p = nf::parse_policy("changes", "", "", "", "", "", "daily", problems);
  EXPECT_EQ(p.heartbeat.count(), 0);
  EXPECT_NE(problems.find("heartbeat = daily is not a time"), std::string::npos) << problems;
  problems.clear();
  EXPECT_EQ(nf::parse_policy("changes", "", "", "", "", "", "-5m", problems).heartbeat.count(), 0);
  EXPECT_NE(problems.find("heartbeat = -5m"), std::string::npos) << problems;
}

TEST(NotificationHeartbeat, AHeartbeatTooLongForTheClockIsTenYearsAndSaysSo) {
  std::string problems;
  EXPECT_EQ(nf::parse_policy("changes", "", "", "", "", "", "999999d", problems).heartbeat, nf::longest_time());
  EXPECT_NE(problems.find("heartbeat = 999999d is longer than 10 years"), std::string::npos) << problems;
  problems.clear();
  EXPECT_EQ(nf::parse_policy("changes", "", "", "", "", "", "3660d", problems).heartbeat, nf::longest_time());
  EXPECT_TRUE(problems.empty()) << problems;
}

TEST(NotificationHeartbeat, AHeartbeatIsDueOnceItsTimeHasPassed) {
  const nf::policy p = beating(3600);
  EXPECT_FALSE(nf::heartbeat_due(p, at(0), at(0)));
  EXPECT_FALSE(nf::heartbeat_due(p, at(0), at(3599)));
  EXPECT_TRUE(nf::heartbeat_due(p, at(0), at(3600)));
  EXPECT_TRUE(nf::heartbeat_due(p, at(0), at(90000)));
  EXPECT_FALSE(nf::heartbeat_due(p, nf::time_point(), at(90000))) << "nothing to count from yet";
  EXPECT_FALSE(nf::heartbeat_due(beating(0), at(0), at(90000))) << "off";
  nf::policy all = beating(3600);
  all.notify = nf::mode::all;
  EXPECT_FALSE(nf::heartbeat_due(all, at(0), at(90000))) << "only for a target that mails changes";
}

TEST(NotificationHeartbeat, TheSummaryCountsTheChecksAndTheIncidentsTheRecipientWasToldOf) {
  nf::entry_map m;
  m["cpu"] = fine(0);
  m["disk"] = open_incident(status::warning, 100);
  m["mem"] = open_incident(status::critical, 200);
  // A problem the recipient was not told of: not confirmed yet, or below the
  // minimum. Tracked, but no incident.
  m["swap"] = fine(0);
  m["swap"].current = status::critical;
  // Not counted yet at all.
  m["new"].candidate = status::warning;
  m["new"].candidate_count = 1;

  const nf::heartbeat_summary s = nf::summarize(m);
  EXPECT_EQ(s.checks, 5u);
  EXPECT_EQ(s.open, 2u);
  EXPECT_EQ(s.worst, status::critical);
  ASSERT_EQ(s.incidents.size(), 2u);
  EXPECT_EQ(s.incidents[0].alias, "mem") << "the worst first";
  EXPECT_EQ(s.incidents[0].told, status::critical);
  EXPECT_EQ(s.incidents[0].since.value(), at(200));
  EXPECT_EQ(s.incidents[1].alias, "disk");
  EXPECT_EQ(s.incidents[1].told, status::warning);
  EXPECT_EQ(s.more, 0u);
  EXPECT_EQ(nf::summary_text(s), "5 checks, 2 problems");
}

TEST(NotificationHeartbeat, NothingOpenIsOk) {
  const nf::heartbeat_summary none = nf::summarize(nf::entry_map());
  EXPECT_EQ(none.checks, 0u);
  EXPECT_EQ(none.open, 0u);
  EXPECT_EQ(none.worst, status::ok);
  EXPECT_EQ(nf::summary_text(none), "0 checks, no problems");

  nf::entry_map m;
  m["cpu"] = fine(0);
  EXPECT_EQ(nf::summarize(m).worst, status::ok);
  EXPECT_EQ(nf::summary_text(nf::summarize(m)), "1 check, no problems");
  m["disk"] = open_incident(status::warning, 0);
  EXPECT_EQ(nf::summary_text(nf::summarize(m)), "2 checks, 1 problem");
}

TEST(NotificationHeartbeat, AnUnknownIsWorseThanAWarningForTheMailsStatus) {
  nf::entry_map m;
  m["a"] = open_incident(status::warning, 0);
  m["b"] = open_incident(status::unknown, 0);
  EXPECT_EQ(nf::summarize(m).worst, status::unknown);
  m["c"] = open_incident(status::critical, 0);
  EXPECT_EQ(nf::summarize(m).worst, status::critical);
}

TEST(NotificationHeartbeat, TheListOfIncidentsIsCapped) {
  nf::entry_map m;
  for (int i = 0; i < 25; ++i) m["check" + std::to_string(100 + i)] = open_incident(i == 24 ? status::critical : status::warning, i);
  const nf::heartbeat_summary s = nf::summarize(m, 20);
  EXPECT_EQ(s.open, 25u);
  ASSERT_EQ(s.incidents.size(), 20u);
  EXPECT_EQ(s.more, 5u);
  EXPECT_EQ(s.incidents[0].alias, "check124") << "the worst is listed whatever its name";
  EXPECT_EQ(s.incidents[1].alias, "check100") << "then by name";
  EXPECT_EQ(nf::summarize(m).incidents.size(), nf::heartbeat_lines()) << "the default cap";
}

TEST(NotificationHeartbeat, TheMailIsAboutTheTargetAndInNoThread) {
  nf::entry_map m;
  m["cpu"] = fine(0);
  m["mem"] = open_incident(status::critical, 0);
  // Recovered, the recovery not sent yet: still open as the recipient knows
  // it, but the time its current status began says nothing about that.
  m["disk"] = open_incident(status::warning, 0);
  m["disk"].current = status::ok;
  m["disk"].since = at(500);

  const notification::state st = nf::describe_heartbeat(nf::summarize(m), std::chrono::hours(24), at(3600));
  EXPECT_EQ(st.kind, "heartbeat");
  EXPECT_EQ(notification::kind_title(st.kind), "Heartbeat");
  EXPECT_TRUE(st.incident.empty()) << "no thread";
  EXPECT_EQ(st.checks, 3);
  EXPECT_EQ(st.problems, 2);
  EXPECT_EQ(st.summary, "3 checks, 2 problems");
  EXPECT_EQ(st.every, "1d");
  EXPECT_EQ(st.more, 0);
  ASSERT_EQ(st.open.size(), 2u);
  EXPECT_EQ(st.open[0].alias, "mem");
  EXPECT_EQ(st.open[0].status, "CRITICAL");
  EXPECT_EQ(st.open[0].since, notification::format_local_time(nf::to_time_t(at(0))));
  EXPECT_EQ(st.open[0].duration, "1h");
  EXPECT_EQ(st.open[1].alias, "disk");
  EXPECT_EQ(st.open[1].status, "WARNING") << "what the recipient was told";
  EXPECT_TRUE(st.open[1].since.empty());
  EXPECT_TRUE(st.open[1].duration.empty());
  EXPECT_EQ(nf::kind_name(kind::heartbeat), std::string("heartbeat"));
}

TEST(NotificationHeartbeat, TheLastHeartbeatIsSavedAndMovedOnByTheTimeTheAgentWasDown) {
  nf::entry_map m;
  m["cpu"] = fine(0);
  nf::time_point last;
  nf::deserialize(nf::serialize(m, at(100), at(40)), at(160), last);
  EXPECT_EQ(last, at(100)) << "at(40), moved on by the 60s the agent was down";

  // Without a heartbeat nothing is written, so the state is what it was
  // before there were heartbeats, and reads back as none.
  EXPECT_EQ(nf::serialize(m, at(100)), nf::serialize(m, at(100), nf::time_point()));
  EXPECT_EQ(nf::serialize(m, at(100)).find("heartbeat"), std::string::npos);
  last = at(1);
  const nf::entry_map back = nf::deserialize(nf::serialize(m, at(100)), at(160), last);
  EXPECT_EQ(last, nf::time_point());
  EXPECT_EQ(back.count("cpu"), 1u);
}

TEST(NotificationHeartbeat, NoHeartbeatAtStartThenOneEveryPeriod) {
  queue_fixture f(beating(60));
  f.q->run_once(at(0));
  f.q->observe("disk", status::critical, "r", at(1));
  f.q->run_once(at(1));
  f.q->observe("cpu", status::ok, "r", at(2));
  f.q->run_once(at(59));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"})) << "not at start";

  const nf::time_point next = f.q->run_once(at(59));
  EXPECT_EQ(next, at(60)) << "the thread wakes for it";
  f.q->run_once(at(60));
  ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "heartbeat:"}));
  const nf::message<std::string> &beat = f.server.sent[1];
  EXPECT_EQ(beat.told, status::critical) << "the worst open incident";
  EXPECT_TRUE(beat.incident.empty());
  EXPECT_EQ(beat.about.kind, "heartbeat");
  EXPECT_EQ(beat.about.summary, "2 checks, 1 problem");
  ASSERT_EQ(beat.about.open.size(), 1u);
  EXPECT_EQ(beat.about.open[0].alias, "disk");
  EXPECT_EQ(f.stats->sent, 2u);

  f.q->run_once(at(119));
  EXPECT_EQ(f.server.sent.size(), 2u);
  f.q->run_once(at(120));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "heartbeat:", "heartbeat:"}));
}

TEST(NotificationHeartbeat, NoHeartbeatWithoutTheSetting) {
  queue_fixture f(changes());
  f.q->observe("disk", status::critical, "r", at(0));
  for (long long t = 0; t < 7 * 86400; t += 3600) f.q->run_once(at(t));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk"}));
}

TEST(NotificationHeartbeat, AFailedHeartbeatIsRetriedWithBackoffAndOnlyThenCounts) {
  queue_fixture f(beating(60));
  f.q->run_once(at(0));
  f.server.up = false;
  f.q->run_once(at(60));
  EXPECT_EQ(f.server.attempts, 1);
  EXPECT_EQ(f.stats->failed, 1u);
  EXPECT_EQ(f.stats->queued, 1) << "waiting to be retried";
  EXPECT_EQ(f.q->queued(), 0u) << "but not in the queue of the checks' mails";
  ASSERT_FALSE(f.warnings.empty());
  EXPECT_NE(f.warnings.back().find("could not send the heartbeat mail (attempt 1, next in 5s): connection refused"), std::string::npos) << f.warnings.back();

  f.q->run_once(at(64));
  EXPECT_EQ(f.server.attempts, 1) << "the backoff decides";
  f.q->run_once(at(65));
  EXPECT_EQ(f.server.attempts, 2);
  EXPECT_NE(f.warnings.back().find("attempt 2, next in 10s"), std::string::npos) << f.warnings.back();
  f.server.up = true;
  f.q->run_once(at(74));
  EXPECT_EQ(f.server.attempts, 2);
  f.q->run_once(at(75));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"heartbeat:"}));
  EXPECT_EQ(f.stats->sent, 1u);
  EXPECT_EQ(f.stats->failed, 2u);
  EXPECT_EQ(f.stats->queued, 0);
  EXPECT_EQ(f.q->last_heartbeat(), at(75)) << "moved only when it went out";

  // One heartbeat however long it was owed, and the next counts from when it
  // went out.
  f.q->run_once(at(134));
  EXPECT_EQ(f.server.sent.size(), 1u);
  f.q->run_once(at(135));
  EXPECT_EQ(f.server.sent.size(), 2u);
}

TEST(NotificationHeartbeat, AHeartbeatTakesNoPlaceInTheQueueAndIsNeverDropped) {
  queue_fixture f(beating(60), std::string(), 1);
  f.q->run_once(at(0));
  f.server.up = false;
  f.q->observe("a", status::critical, "r", at(1));
  f.q->run_once(at(60));
  EXPECT_EQ(f.q->queued(), 1u);
  EXPECT_EQ(f.stats->queued, 2) << "the check's mail and the heartbeat";
  // The queue is full; a new problem pushes out the oldest check's mail, not
  // the heartbeat.
  f.q->observe("b", status::critical, "r", at(61));
  EXPECT_EQ(f.stats->dropped, 1u);
  EXPECT_EQ(f.q->queued_for("a"), kind::none);
  EXPECT_EQ(f.q->queued_for("b"), kind::problem);
  f.server.up = true;
  f.q->run_once(at(400));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"problem:b", "heartbeat:"}));
}

TEST(NotificationHeartbeat, TheHeartbeatSurvivesARestartAndTheTimeDownDoesNotCount) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-notify-%%%%-%%%%");
  const std::string file = (dir / "state.json").string();
  {
    queue_fixture f(beating(60), file);
    f.q->load(at(0));
    f.q->run_once(at(0));
    f.q->observe("disk", status::critical, "r", at(10));
    f.q->run_once(at(10));
    f.q->run_once(at(60));
    ASSERT_EQ(f.kinds(), (std::vector<std::string>{"problem:disk", "heartbeat:"}));
    f.now = at(90);
    f.q->stop();
  }
  {
    // Down for 1000s: the last heartbeat was 30s before the agent stopped,
    // so the next one is due 30s after it is back - not at once, and not as
    // if no heartbeat had ever been sent.
    queue_fixture f(beating(60), file);
    f.q->load(at(1090));
    EXPECT_EQ(f.q->last_heartbeat(), at(1060));
    f.q->run_once(at(1090));
    f.q->run_once(at(1119));
    EXPECT_TRUE(f.server.sent.empty()) << "no heartbeat at start-up";
    f.q->run_once(at(1120));
    ASSERT_EQ(f.kinds(), (std::vector<std::string>{"heartbeat:"}));
    EXPECT_EQ(f.server.sent[0].about.summary, "1 check, 1 problem") << "the incident survived the restart too";
    f.now = at(1130);
    f.q->stop();
  }
  {
    // A settings reload is a stop and a start a moment later.
    queue_fixture f(beating(60), file);
    f.q->load(at(1131));
    f.q->run_once(at(1131));
    f.q->run_once(at(1179));
    EXPECT_TRUE(f.server.sent.empty()) << "no heartbeat after a reload";
    f.q->run_once(at(1181));
    EXPECT_EQ(f.kinds(), (std::vector<std::string>{"heartbeat:"}));
  }
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

TEST(NotificationHeartbeat, StateWithoutAHeartbeatLoadsAndTheHeartbeatCountsFromTheStart) {
  const boost::filesystem::path dir = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-notify-%%%%-%%%%");
  const std::string file = (dir / "state.json").string();
  {
    // Saved by a build without heartbeats, or by a target that had none.
    queue_fixture f(changes(), file);
    f.q->observe("disk", status::critical, "r", at(0));
    f.q->run_once(at(0));
    f.now = at(100);
    f.q->stop();
  }
  {
    std::ifstream in(file, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(text.find("heartbeat"), std::string::npos) << text;
  }
  {
    queue_fixture f(beating(60), file);
    f.q->load(at(5000));
    ASSERT_TRUE(f.q->find("disk"));
    EXPECT_TRUE(f.q->find("disk").value().notified);
    f.q->run_once(at(5000));
    f.q->run_once(at(5059));
    EXPECT_TRUE(f.server.sent.empty()) << "turning the heartbeat on does not send one at once";
    f.q->run_once(at(5060));
    ASSERT_EQ(f.kinds(), (std::vector<std::string>{"heartbeat:"}));
    EXPECT_EQ(f.server.sent[0].told, status::critical);
  }
  boost::system::error_code ec;
  boost::filesystem::remove_all(dir, ec);
}

TEST(NotificationHeartbeat, AClockThatJumpedIsNotCountedTowardsTheHeartbeat) {
  queue_fixture f(beating(600));
  f.q->run_once(at(0));
  f.q->skip(std::chrono::seconds(3600));
  f.q->run_once(at(3600));
  EXPECT_TRUE(f.server.sent.empty());
  f.q->run_once(at(4200));
  EXPECT_EQ(f.kinds(), (std::vector<std::string>{"heartbeat:"}));
}
