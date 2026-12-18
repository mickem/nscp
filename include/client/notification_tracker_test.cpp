// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <chrono>
#include <client/notification_tracker.hpp>
#include <string>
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

// --- forget after, notify removed, and time the agent was down ---------------------
//
// No rule depends on how often a check reports: a check is forgotten once it
// has been silent for `forget after`, and the time the agent was not running
// is not silence.

namespace {
const long long hour = 3600;
}  // namespace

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
