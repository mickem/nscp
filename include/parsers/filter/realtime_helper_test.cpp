// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <boost/date_time/gregorian/gregorian.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <list>
#include <map>
#include <memory>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/settings/filter.hpp>
#include <nscapi/test_helpers.hpp>
#include <parsers/filter/realtime_helper.hpp>
#include <string>

// Provide the NSCAPI singleton so linked code can resolve the symbol.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

// ============================================================================
// Minimal stub types to instantiate realtime_filter_helper<>
// ============================================================================

struct stub_filter_type {
  // Minimal stand-in for the filter on a real container. The earlier
  // timer/accessor tests do not exercise process_item so they do not need
  // start_match/match_post/summary, but the process_item tests below do —
  // those members are added here as no-op call counters so a test can assert
  // they were hit.
  //
  // The three build steps succeed unless a test says otherwise. add_item()
  // builds the filter of a container it has just created, so there is no
  // instance to configure beforehand: the switches are static, and reset by
  // the fixture that uses them.
  static bool fail_syntax;
  static bool fail_engines;
  static std::string fail_validate;
  bool build_syntax(bool, const std::string &, const std::string &, const std::string &, const std::string &, const std::string &, const std::string &) {
    return !fail_syntax;
  }
  bool build_engines(bool, const char *, const std::string &, const std::string &, const std::string &) { return !fail_engines; }
  bool validate(std::string &message) {
    message = fail_validate;
    return fail_validate.empty();
  }

  struct summary_stub {
    int returnCode = 0;
    std::string list_separator = ", ";
  };
  summary_stub summary;

  // What build_filters() hands the number format to.
  struct context_stub {
    bool number_format_set = false;
    str::number_format number_format;
    void set_number_format(const str::number_format &fmt) {
      number_format_set = true;
      number_format = fmt;
    }
  };
  std::shared_ptr<context_stub> context = std::make_shared<context_stub>();
  bool human_number_format = false;
  void set_human_number_format(const bool v) { human_number_format = v; }

  int start_match_calls = 0;
  int match_post_calls = 0;
  int fetch_hash_calls = 0;

  void start_match() { ++start_match_calls; }
  void match_post() { ++match_post_calls; }
  void fetch_hash(bool) { ++fetch_hash_calls; }

  // Records list and message accessor present only because process_item
  // touches them in the matched/event branches; the tests in this file stay
  // on the empty-result path so these do not need to be functional.
  std::list<std::map<std::string, std::string>> records_;
  std::string message;
  // A failure the top syntax raises when it is rendered (a template function).
  std::string render_failure;
  std::string get_message() {
    if (!render_failure.empty()) evaluation_failure = render_failure;
    return message;
  }

  // An evaluation that failed on a record (a refused regular expression, a
  // unit the keyword does not take), as modern_filters reports it.
  std::string evaluation_failure;
  bool has_evaluation_errors() const { return !evaluation_failure.empty(); }
  std::string get_evaluation_failure() const { return "Filter evaluation failed: " + evaluation_failure; }
  std::string with_evaluation_failure(const std::string &m) const { return m + " (" + get_evaluation_failure() + ")"; }
};
bool stub_filter_type::fail_syntax = false;
bool stub_filter_type::fail_engines = false;
std::string stub_filter_type::fail_validate;

// The batch handed to process_items(): a pointer in the modules, and only
// ever dereferenced by the helper to name it in a trace line. Built from an
// int so the tests can keep passing `0` for "some data".
struct stub_transient_data {
  stub_transient_data(int = 0) {}
  const stub_transient_data *operator->() const { return this; }
  std::string to_string() const { return "stub data"; }
};

struct stub_runtime_data {
  typedef stub_filter_type filter_type;
  typedef stub_transient_data transient_data_type;

  bool booted = false;
  boost::posix_time::ptime last_touch;
  // Configurable result so individual tests can drive process_item down the
  // matched / unmatched branch they want.
  modern_filter::match_result next_result{true, false};

  // Whether the data handed to process_items() concerns this filter at all.
  bool changed = true;
  // What has_changed() / process_item() throw, to drive the catch blocks:
  // 's' a std::exception, 'n' an nsclient_exception, 'x' something else.
  char throw_on_changed = 0;
  char throw_on_process = 0;

  static void raise(const char what) {
    if (what == 's') throw std::runtime_error("boom");
    if (what == 'n') throw nsclient::nsclient_exception("boom");
    if (what == 'x') throw 42;
  }

  void boot() { booted = true; }
  void touch(boost::posix_time::ptime now) { last_touch = now; }
  bool has_changed(transient_data_type) const {
    raise(throw_on_changed);
    return changed;
  }
  modern_filter::match_result process_item(filter_type &, transient_data_type) {
    raise(throw_on_process);
    return next_result;
  }
};

struct stub_config_object {
  std::string alias_;
  nscapi::settings_filters::filter_object filter;

  stub_config_object(const std::string &alias) : alias_(alias), filter("${list}", "${detail}", "NSCA") {}

  std::string get_alias() const { return alias_; }
};

// Convenient type aliases for the template instantiation under test.
using helper_type = parsers::where::realtime_filter_helper<stub_runtime_data, stub_config_object>;
using container_type = helper_type::container;

// Helper: create a fixed ptime for deterministic tests.
static boost::posix_time::ptime make_time(int hour, int min, int sec) {
  return boost::posix_time::ptime(boost::gregorian::date(2026, 3, 9), boost::posix_time::time_duration(hour, min, sec));
}

// ============================================================================
// container — construction & accessor tests
// ============================================================================

TEST(RealtimeContainer, DefaultConstruction) {
  stub_runtime_data rd;
  container_type c("my_alias", "my_event", rd);

  EXPECT_EQ(c.get_alias(), "my_alias");
  EXPECT_EQ(c.get_event_name(), "my_event");
  EXPECT_EQ(c.command, "my_alias");
  EXPECT_EQ(c.severity, 0);
  EXPECT_FALSE(c.debug);
  EXPECT_FALSE(c.escape_html);
}

TEST(RealtimeContainer, SetAndGetTarget) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);

  c.set_target("my_target", "tid", "sid");
  EXPECT_EQ(c.get_target(), "my_target");
  EXPECT_EQ(c.get_target_id(), "tid");
  EXPECT_EQ(c.get_source_id(), "sid");
}

TEST(RealtimeContainer, IsEventAndIsEvents) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);

  c.set_target("event", "", "");
  EXPECT_TRUE(c.is_event());
  EXPECT_FALSE(c.is_events());

  c.set_target("events", "", "");
  EXPECT_FALSE(c.is_event());
  EXPECT_TRUE(c.is_events());

  c.set_target("other", "", "");
  EXPECT_FALSE(c.is_event());
  EXPECT_FALSE(c.is_events());
}

// ============================================================================
// container — is_silent() tests
// ============================================================================

TEST(RealtimeContainer, IsSilentWithoutSilentPeriod) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  // No silent_period set — should never be silent.
  EXPECT_FALSE(c.is_silent(make_time(12, 0, 0)));
}

TEST(RealtimeContainer, IsSilentBeforeAlertTime) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.silent_period = boost::posix_time::seconds(60);

  // Touch with alert=true at 12:00:00 — next_alert_ = 12:01:00
  c.touch(make_time(12, 0, 0), true);

  // Before 12:01:00 — should be silent.
  EXPECT_TRUE(c.is_silent(make_time(12, 0, 30)));
  // At exactly 12:01:00 — not silent (now < next_alert_ is false).
  EXPECT_FALSE(c.is_silent(make_time(12, 1, 0)));
  // After 12:01:00 — not silent.
  EXPECT_FALSE(c.is_silent(make_time(12, 1, 1)));
}

TEST(RealtimeContainer, IsSilentAfterNonAlertTouch) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.silent_period = boost::posix_time::seconds(60);

  // Touch with alert=false at 12:00:00 — next_alert_ = 12:00:00 (now)
  c.touch(make_time(12, 0, 0), false);

  // At 12:00:00 or later — not silent.
  EXPECT_FALSE(c.is_silent(make_time(12, 0, 0)));
  EXPECT_FALSE(c.is_silent(make_time(12, 0, 1)));
}

// ============================================================================
// container — touch() tests
// ============================================================================

TEST(RealtimeContainer, TouchSetsNextOkWithMaxAge) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.max_age = boost::posix_time::seconds(120);

  c.touch(make_time(10, 0, 0), false);

  // After touch, next_ok_ = 10:00:00 + 120s = 10:02:00
  // Verify via has_timedout:
  EXPECT_FALSE(c.has_timedout(make_time(10, 1, 59)));
  EXPECT_TRUE(c.has_timedout(make_time(10, 2, 0)));
}

TEST(RealtimeContainer, TouchWithAlertSetsSilentPeriod) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.silent_period = boost::posix_time::seconds(30);

  c.touch(make_time(10, 0, 0), true);

  // next_alert_ = 10:00:30
  EXPECT_TRUE(c.is_silent(make_time(10, 0, 15)));
  EXPECT_FALSE(c.is_silent(make_time(10, 0, 30)));
}

TEST(RealtimeContainer, TouchWithoutAlertResetsSilentToNow) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.silent_period = boost::posix_time::seconds(30);

  // First, trigger an alert to set next_alert_ into the future.
  c.touch(make_time(10, 0, 0), true);
  EXPECT_TRUE(c.is_silent(make_time(10, 0, 15)));

  // Now touch without alert — next_alert_ resets to now (10:00:20).
  c.touch(make_time(10, 0, 20), false);
  EXPECT_FALSE(c.is_silent(make_time(10, 0, 20)));
  EXPECT_FALSE(c.is_silent(make_time(10, 0, 25)));
}

TEST(RealtimeContainer, TouchDelegatesDataTouch) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);

  auto t = make_time(14, 30, 0);
  c.touch(t, false);

  EXPECT_EQ(c.data.last_touch, t);
}

TEST(RealtimeContainer, TouchWithoutMaxAgeDoesNotSetTimeout) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  // max_age not set

  c.touch(make_time(10, 0, 0), false);

  // has_timedout should always be false without max_age
  EXPECT_FALSE(c.has_timedout(make_time(10, 0, 0)));
  EXPECT_FALSE(c.has_timedout(make_time(23, 59, 59)));
}

TEST(RealtimeContainer, TouchWithoutSilentPeriodDoesNotAffectSilence) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  // silent_period not set

  c.touch(make_time(10, 0, 0), true);
  EXPECT_FALSE(c.is_silent(make_time(10, 0, 0)));
}

// ============================================================================
// container — has_timedout() tests
// ============================================================================

TEST(RealtimeContainer, HasTimedoutWithoutMaxAge) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  // No max_age — never times out.
  EXPECT_FALSE(c.has_timedout(make_time(0, 0, 0)));
  EXPECT_FALSE(c.has_timedout(make_time(23, 59, 59)));
}

TEST(RealtimeContainer, HasTimedoutBeforeExpiry) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.max_age = boost::posix_time::seconds(60);

  c.touch(make_time(12, 0, 0), false);

  // next_ok_ = 12:01:00
  EXPECT_FALSE(c.has_timedout(make_time(12, 0, 30)));
  EXPECT_FALSE(c.has_timedout(make_time(12, 0, 59)));
}

TEST(RealtimeContainer, HasTimedoutAtExpiry) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.max_age = boost::posix_time::seconds(60);

  c.touch(make_time(12, 0, 0), false);

  // Exactly at expiry: next_ok_ <= now
  EXPECT_TRUE(c.has_timedout(make_time(12, 1, 0)));
}

TEST(RealtimeContainer, HasTimedoutAfterExpiry) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.max_age = boost::posix_time::seconds(60);

  c.touch(make_time(12, 0, 0), false);

  EXPECT_TRUE(c.has_timedout(make_time(12, 5, 0)));
}

TEST(RealtimeContainer, HasTimedoutResetsAfterRetouch) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.max_age = boost::posix_time::seconds(60);

  c.touch(make_time(12, 0, 0), false);
  EXPECT_TRUE(c.has_timedout(make_time(12, 1, 0)));

  // Re-touch at 12:01:00 — next_ok_ = 12:02:00
  c.touch(make_time(12, 1, 0), false);
  EXPECT_FALSE(c.has_timedout(make_time(12, 1, 30)));
  EXPECT_TRUE(c.has_timedout(make_time(12, 2, 0)));
}

// ============================================================================
// container — find_minimum_timeout() tests
// ============================================================================

TEST(RealtimeContainer, FindMinimumTimeoutWithoutMaxAge) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  // No max_age

  boost::optional<boost::posix_time::ptime> minNext;
  EXPECT_FALSE(c.find_minimum_timeout(minNext));
  EXPECT_FALSE(minNext.is_initialized());
}

TEST(RealtimeContainer, FindMinimumTimeoutSetsFirstValue) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.max_age = boost::posix_time::seconds(60);
  c.touch(make_time(10, 0, 0), false);

  boost::optional<boost::posix_time::ptime> minNext;
  EXPECT_TRUE(c.find_minimum_timeout(minNext));
  ASSERT_TRUE(minNext.is_initialized());
  EXPECT_EQ(minNext.value(), make_time(10, 1, 0));
}

TEST(RealtimeContainer, FindMinimumTimeoutKeepsSmallerExisting) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.max_age = boost::posix_time::seconds(120);
  c.touch(make_time(10, 0, 0), false);

  // Pre-set minNext to an earlier time — container's next_ok_ (10:02:00)
  // is later, so should not update and return false.
  boost::optional<boost::posix_time::ptime> minNext = make_time(10, 0, 30);
  EXPECT_FALSE(c.find_minimum_timeout(minNext));
  EXPECT_EQ(minNext.value(), make_time(10, 0, 30));
}

TEST(RealtimeContainer, FindMinimumTimeoutUpdatesLargerExisting) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.max_age = boost::posix_time::seconds(30);
  c.touch(make_time(10, 0, 0), false);

  // Pre-set minNext to a later time — container's next_ok_ (10:00:30)
  // is earlier, so should update.
  boost::optional<boost::posix_time::ptime> minNext = make_time(10, 5, 0);
  EXPECT_TRUE(c.find_minimum_timeout(minNext));
  EXPECT_EQ(minNext.value(), make_time(10, 0, 30));
}

TEST(RealtimeContainer, FindMinimumTimeoutUpdatesEqualExisting) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.max_age = boost::posix_time::seconds(60);
  c.touch(make_time(10, 0, 0), false);

  // Pre-set minNext to equal value — should still update (returns true).
  boost::optional<boost::posix_time::ptime> minNext = make_time(10, 1, 0);
  EXPECT_TRUE(c.find_minimum_timeout(minNext));
  EXPECT_EQ(minNext.value(), make_time(10, 1, 0));
}

// ============================================================================
// container — combined timer scenarios
// ============================================================================

TEST(RealtimeContainer, SilentPeriodAndMaxAgeIndependent) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.max_age = boost::posix_time::seconds(120);
  c.silent_period = boost::posix_time::seconds(30);

  c.touch(make_time(10, 0, 0), true);

  // At 10:00:15: silent but not timed out
  EXPECT_TRUE(c.is_silent(make_time(10, 0, 15)));
  EXPECT_FALSE(c.has_timedout(make_time(10, 0, 15)));

  // At 10:00:45: not silent, not timed out
  EXPECT_FALSE(c.is_silent(make_time(10, 0, 45)));
  EXPECT_FALSE(c.has_timedout(make_time(10, 0, 45)));

  // At 10:02:00: not silent, timed out
  EXPECT_FALSE(c.is_silent(make_time(10, 2, 0)));
  EXPECT_TRUE(c.has_timedout(make_time(10, 2, 0)));
}

TEST(RealtimeContainer, MultipleAlertTouchesExtendSilentPeriod) {
  stub_runtime_data rd;
  container_type c("a", "e", rd);
  c.silent_period = boost::posix_time::seconds(30);

  c.touch(make_time(10, 0, 0), true);
  // next_alert_ = 10:00:30

  // Touch again with alert at 10:00:20 — next_alert_ = 10:00:50
  c.touch(make_time(10, 0, 20), true);
  EXPECT_TRUE(c.is_silent(make_time(10, 0, 40)));
  EXPECT_FALSE(c.is_silent(make_time(10, 0, 50)));
}

// ============================================================================
// realtime_filter_helper — items list management
// ============================================================================

TEST(RealtimeFilterHelper, InitiallyEmpty) {
  helper_type helper(nullptr, 0);
  EXPECT_TRUE(helper.items.empty());
}

// ============================================================================
// process_item — match_post is invoked even when no rows matched
// ============================================================================
//
// modern_filter::match() now defers per-row warn/crit evaluation until
// match_post() runs, and modern_filter::match_post() is also where the no-rows
// force-evaluate path runs for mixed expressions. The realtime helper
// previously skipped match_post() entirely; without it the deferred verdict
// would never materialise. These tests pin the contract that the helper
// always calls start_match / match_post around the per-tick iteration,
// regardless of whether the iteration produced any matched rows.

TEST(RealtimeFilterHelperProcessItem, CallsMatchPostOnEmptyResult) {
  helper_type helper(nullptr, 0);
  stub_runtime_data rd;
  rd.next_result = modern_filter::match_result(false, false);  // no rows matched
  // process_item takes the container by `std::shared_ptr` (helper_type's
  // own container_type alias), so build it as std::shared_ptr explicitly
  // rather than via std::make_shared.
  std::shared_ptr<container_type> item(new container_type("alias", "event", rd));

  // Default target ("") is neither "event" nor "events" — process_item takes
  // the submission branch, but the early `if (!result.matched_filter) return
  // false` exits before any nscapi::core_helper call (which would dereference
  // the null core pointer).
  const bool ok = helper.process_item(item, /*data=*/0, /*is_silent=*/false);

  EXPECT_FALSE(ok);
  EXPECT_EQ(item->filter.start_match_calls, 1);
  EXPECT_EQ(item->filter.match_post_calls, 1);
  // No event target → fetch_hash should never be called.
  EXPECT_EQ(item->filter.fetch_hash_calls, 0);
}

TEST(RealtimeFilterHelperProcessItem, MatchPostRunsBeforeEarlyReturn) {
  // Regression sentinel: if a future refactor moves match_post() below the
  // early `return false` branch, this test would catch it because the call
  // counter would still be 0 after the unmatched tick.
  helper_type helper(nullptr, 0);
  stub_runtime_data rd;
  rd.next_result = modern_filter::match_result(false, false);
  std::shared_ptr<container_type> item(new container_type("a", "e", rd));

  helper.process_item(item, 0, false);
  helper.process_item(item, 0, false);

  EXPECT_EQ(item->filter.match_post_calls, 2);
  EXPECT_EQ(item->filter.start_match_calls, 2);
}

TEST(RealtimeFilterHelperProcessItem, SeverityIsAppliedAfterStartMatch) {
  // The helper sets summary.returnCode = severity *after* start_match()
  // resets it. Confirm both happen in that order by checking returnCode
  // ends up at the configured severity even though our stub start_match
  // doesn't touch it.
  helper_type helper(nullptr, 0);
  stub_runtime_data rd;
  rd.next_result = modern_filter::match_result(false, false);
  std::shared_ptr<container_type> item(new container_type("a", "e", rd));
  item->severity = 2;  // CRITICAL

  helper.process_item(item, 0, false);

  EXPECT_EQ(item->filter.summary.returnCode, 2);
}

// ============================================================================
// process_item - a record whose evaluation failed is reported, not dropped
// ============================================================================
//
// A refused regular expression is a non-match as far as the engine's verdict
// goes, so the batch used to be dropped as "nothing matched" and the line the
// filter exists to alert on never raised anything. It is now submitted as
// UNKNOWN naming the failure, unless the filter is silenced or feeds an event
// channel (which carries no status).

namespace {
nscapi::test_helpers::stub_core &stub() { return nscapi::test_helpers::stub_core::instance(); }

std::shared_ptr<container_type> failing_item(stub_runtime_data &rd, const std::string &target) {
  rd.next_result = modern_filter::match_result(false, false);  // the refused record did not match
  std::shared_ptr<container_type> item(new container_type("logwatch", "logwatch", rd));
  item->set_target(target, "", "");
  item->filter.evaluation_failure = "Refusing to match a regular expression against 2000000 bytes (in: line regexp 'x')";
  return item;
}
}  // namespace

TEST(RealtimeFilterHelperProcessItem, AnEvaluationFailureIsSubmittedAsUnknown) {
  stub().reset();
  helper_type helper(nscapi::plugin_singleton->get_core(), 0);
  stub_runtime_data rd;
  const auto item = failing_item(rd, "NSCA");

  // Submitted, but no alert: the return value is what starts the silent
  // period, and a failure on its own must not.
  EXPECT_FALSE(helper.process_item(item, 0, /*is_silent=*/false));
  EXPECT_EQ(1, item->error_count.load());
  ASSERT_EQ(1u, stub().submissions().size());
  const PB::Commands::SubmitRequestMessage &sent = stub().submissions().front();
  EXPECT_EQ("NSCA", sent.channel());
  ASSERT_EQ(1, sent.payload_size());
  EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, sent.payload(0).result());
  EXPECT_EQ("logwatch", sent.payload(0).command());
  EXPECT_EQ("Filter evaluation failed: Refusing to match a regular expression against 2000000 bytes (in: line regexp 'x')", sent.payload(0).lines(0).message());
}

TEST(RealtimeFilterHelperProcessItem, ASilencedFilterOnlyCountsTheFailure) {
  stub().reset();
  helper_type helper(nscapi::plugin_singleton->get_core(), 0);
  stub_runtime_data rd;
  const auto item = failing_item(rd, "NSCA");

  EXPECT_FALSE(helper.process_item(item, 0, /*is_silent=*/true));
  EXPECT_EQ(1, item->error_count.load());
  EXPECT_TRUE(stub().submissions().empty());
}

TEST(RealtimeFilterHelperProcessItem, AnEventFilterHasNoStatusToCarryTheFailure) {
  // Nothing matched, so there is nothing to emit: the failure is logged and
  // counted on the filter.
  stub().reset();
  helper_type helper(nscapi::plugin_singleton->get_core(), 0);
  stub_runtime_data rd;
  const auto item = failing_item(rd, "event");

  EXPECT_FALSE(helper.process_item(item, 0, false));
  EXPECT_EQ(1, item->error_count.load());
  EXPECT_TRUE(stub().submissions().empty());
  EXPECT_TRUE(stub().events().empty());
}

namespace {
// A batch where one record failed (the oversized line) and another matched.
std::shared_ptr<container_type> mixed_item(stub_runtime_data &rd, const std::string &target) {
  const auto item = failing_item(rd, target);
  item->data.next_result = modern_filter::match_result(true, false);
  item->filter.records_.push_back({{"line", "ERROR: disk on fire"}});
  item->filter.message = "logwatch: ERROR: disk on fire";
  return item;
}
}  // namespace

TEST(RealtimeFilterHelperProcessItem, AnEventFilterStillEmitsWhatMatchedBesideAFailure) {
  // A log batch is every line written since the last read: a line over the
  // regular-expression subject limit, written in the same burst as a matching
  // one, used to drop the whole batch - and with it the event for the line the
  // filter exists to catch.
  for (const std::string target : {"event", "events"}) {
    stub().reset();
    helper_type helper(nscapi::plugin_singleton->get_core(), 0);
    stub_runtime_data rd;
    const auto item = mixed_item(rd, target);

    EXPECT_TRUE(helper.process_item(item, 0, false)) << target;
    EXPECT_EQ(1, item->error_count.load()) << target;
    EXPECT_TRUE(stub().submissions().empty()) << target;
    ASSERT_EQ(1u, stub().events().size()) << target;
    ASSERT_EQ(1, stub().events().front().payload_size()) << target;
    const auto &data = stub().events().front().payload(0).data();
    bool found = false;
    for (const auto &kv : data) found = found || (kv.key() == "line" && kv.value() == "ERROR: disk on fire");
    EXPECT_TRUE(found) << target << ": " << stub().events().front().DebugString();
  }
}

TEST(RealtimeFilterHelperProcessItem, AStatusFilterKeepsTheVerdictTheMatchedRecordsReached) {
  stub().reset();
  helper_type helper(nscapi::plugin_singleton->get_core(), 0);
  stub_runtime_data rd;
  const auto item = mixed_item(rd, "NSCA");
  item->severity = NSCAPI::query_return_codes::returnCRIT;

  EXPECT_TRUE(helper.process_item(item, 0, false));
  ASSERT_EQ(1u, stub().submissions().size());
  const auto &payload = stub().submissions().front().payload(0);
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, payload.result());
  EXPECT_EQ("logwatch: ERROR: disk on fire (Filter evaluation failed: Refusing to match a regular expression against 2000000 bytes (in: line regexp 'x'))",
            payload.lines(0).message());
}

TEST(RealtimeFilterHelperProcessItem, AFailureAloneDoesNotStartTheSilentPeriod) {
  // An oversized line followed shortly by a matching one: the failure must not
  // silence the filter, or the matching line is suppressed.
  stub().reset();
  helper_type helper(nscapi::plugin_singleton->get_core(), 0);
  stub_runtime_data rd;
  const auto item = failing_item(rd, "NSCA");
  item->silent_period = boost::posix_time::seconds(60);
  // A container is silent until its first touch, as the module's init does.
  item->touch(make_time(11, 59, 0), false);
  const boost::posix_time::ptime t0 = make_time(12, 0, 0);

  if (helper.process_item(item, 0, item->is_silent(t0), t0)) item->touch(t0, true);
  EXPECT_FALSE(item->is_silent(make_time(12, 0, 5)));

  item->filter.evaluation_failure.clear();
  item->data.next_result = modern_filter::match_result(true, false);
  item->filter.message = "logwatch: ERROR: disk on fire";
  item->severity = NSCAPI::query_return_codes::returnCRIT;
  const boost::posix_time::ptime t1 = make_time(12, 0, 5);
  EXPECT_TRUE(helper.process_item(item, 0, item->is_silent(t1), t1));
  ASSERT_EQ(2u, stub().submissions().size());
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, stub().submissions().back().payload(0).result());
}

TEST(RealtimeFilterHelperProcessItem, APersistentFailureIsReportedOncePerInterval) {
  // A filter that fails on every batch - every second for the CheckSystem
  // filters - is counted every time, but reported when it is new and then
  // once per interval while it lasts.
  stub().reset();
  helper_type helper(nscapi::plugin_singleton->get_core(), 0);
  stub_runtime_data rd;
  const auto item = failing_item(rd, "NSCA");

  for (int s = 0; s < 10; ++s) helper.process_item(item, 0, false, make_time(12, 0, s));
  EXPECT_EQ(10, item->error_count.load());
  EXPECT_EQ(1u, stub().submissions().size());

  // The interval has passed: reported again.
  helper.process_item(item, 0, false, make_time(12, 5, 0));
  EXPECT_EQ(2u, stub().submissions().size());

  // A different failure is new, and reported at once.
  item->filter.evaluation_failure = "Invalid unit: x (in: load > 5x)";
  helper.process_item(item, 0, false, make_time(12, 5, 1));
  EXPECT_EQ(3u, stub().submissions().size());

  // A clean batch ends it: the same failure after it is new again.
  item->filter.evaluation_failure.clear();
  helper.process_item(item, 0, false, make_time(12, 5, 2));
  item->filter.evaluation_failure = "Invalid unit: x (in: load > 5x)";
  helper.process_item(item, 0, false, make_time(12, 5, 3));
  EXPECT_EQ(4u, stub().submissions().size());
}

TEST(RealtimeFilterHelperProcessItem, AThrottledFailureNeverDropsRecordsThatMatched) {
  // A filter with no thresholds and no severity: what matched reaches OK at
  // most, which cannot stand beside a failure, so the batch is UNKNOWN. A
  // repeat of the failure is throttled - but the batch is still submitted,
  // with what matched, or those lines would be lost until the interval ends.
  stub().reset();
  helper_type helper(nscapi::plugin_singleton->get_core(), 0);
  stub_runtime_data rd;
  const auto item = mixed_item(rd, "NSCA");
  item->severity = NSCAPI::query_return_codes::returnOK;

  for (int s = 0; s < 3; ++s) EXPECT_FALSE(helper.process_item(item, 0, false, make_time(12, 0, s)));
  EXPECT_EQ(3, item->error_count.load());
  ASSERT_EQ(3u, stub().submissions().size());
  for (const auto &sent : stub().submissions()) {
    EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, sent.payload(0).result());
    EXPECT_EQ("logwatch: ERROR: disk on fire (Filter evaluation failed: Refusing to match a regular expression against 2000000 bytes (in: line regexp 'x'))",
              sent.payload(0).lines(0).message());
  }
}

TEST(RealtimeFilterHelperProcessItem, AFailureThatOnlyDiffersInANumberIsTheSameFailure) {
  // The refusal names the size of the line it refused: oversized lines of
  // differing length are one failure, not a new one each batch.
  stub().reset();
  helper_type helper(nscapi::plugin_singleton->get_core(), 0);
  stub_runtime_data rd;
  const auto item = failing_item(rd, "NSCA");
  for (int s = 0; s < 5; ++s) {
    item->filter.evaluation_failure = "Refusing to match a regular expression against " + std::to_string(2000000 + s * 1234) + " bytes (in: line regexp 'x')";
    helper.process_item(item, 0, false, make_time(12, 0, s));
  }
  EXPECT_EQ(5, item->error_count.load());
  ASSERT_EQ(1u, stub().submissions().size());
  // The report itself keeps the number.
  EXPECT_EQ("Filter evaluation failed: Refusing to match a regular expression against 2000000 bytes (in: line regexp 'x')",
            stub().submissions().front().payload(0).lines(0).message());

  EXPECT_EQ(container_type::failure_key("against 2000000 bytes (in: x > 5)"), container_type::failure_key("against 17 bytes (in: x > 10)"));
  EXPECT_NE(container_type::failure_key("Invalid unit: k (in: load > 5k)"), container_type::failure_key("Invalid unit: x (in: load > 5x)"));
}

TEST(RealtimeFilterHelperProcessItem, APersistentFailureFollowsTheSilentPeriod) {
  stub().reset();
  helper_type helper(nscapi::plugin_singleton->get_core(), 0);
  stub_runtime_data rd;
  const auto item = failing_item(rd, "NSCA");
  item->silent_period = boost::posix_time::seconds(30);

  helper.process_item(item, 0, false, make_time(12, 0, 0));
  helper.process_item(item, 0, false, make_time(12, 0, 29));
  EXPECT_EQ(1u, stub().submissions().size());
  helper.process_item(item, 0, false, make_time(12, 0, 30));
  EXPECT_EQ(2u, stub().submissions().size());
}

TEST(RealtimeFilterHelperProcessItem, AFailureInTheTopSyntaxIsPartOfTheVerdict) {
  // The top syntax is rendered before the verdict is decided: a template
  // function that fails there does not go out as a clean result.
  stub().reset();
  helper_type helper(nscapi::plugin_singleton->get_core(), 0);
  stub_runtime_data rd;
  rd.next_result = modern_filter::match_result(true, false);
  std::shared_ptr<container_type> item(new container_type("logwatch", "logwatch", rd));
  item->set_target("NSCA", "", "");
  item->filter.message = "logwatch: 3 lines";
  item->filter.render_failure = "Unknown byte unit: ZB (in: %(format_bytes(size, 'ZB')))";
  item->severity = NSCAPI::query_return_codes::returnOK;

  EXPECT_FALSE(helper.process_item(item, 0, false));
  EXPECT_EQ(1, item->error_count.load());
  ASSERT_EQ(1u, stub().submissions().size());
  EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, stub().submissions().front().payload(0).result());

  // Beside a CRITICAL the matched records reached, it rides along.
  stub().reset();
  item->filter.evaluation_failure.clear();
  item->clear_failure();
  item->severity = NSCAPI::query_return_codes::returnCRIT;
  EXPECT_TRUE(helper.process_item(item, 0, false));
  ASSERT_EQ(1u, stub().submissions().size());
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, stub().submissions().front().payload(0).result());
  EXPECT_NE(std::string::npos, stub().submissions().front().payload(0).lines(0).message().find("Unknown byte unit: ZB"));
}

TEST(RealtimeFilterHelperProcessItem, AStatusFilterThatMatchedOnlyOkIsUnknownBesideAFailure) {
  // OK is not a verdict a failure can stand beside: the failed record might
  // have been the problem.
  stub().reset();
  helper_type helper(nscapi::plugin_singleton->get_core(), 0);
  stub_runtime_data rd;
  const auto item = mixed_item(rd, "NSCA");
  item->severity = NSCAPI::query_return_codes::returnOK;

  EXPECT_FALSE(helper.process_item(item, 0, false));
  ASSERT_EQ(1u, stub().submissions().size());
  EXPECT_EQ(PB::Common::ResultCode::UNKNOWN, stub().submissions().front().payload(0).result());
}

// ============================================================================
// The helper around the items: add_item, the startup priming, a batch of data
// through every filter, and the `maximum age` timeouts
// ============================================================================
//
// Everything above drives one container, or process_item() on one. The
// modules do not: they hand their configured filters to add_item() and then
// call process_startup(), process_items() and process_no_items() from their
// real-time thread, and read get_counts() for the metrics.

namespace {
class RealtimeFilterHelperItems : public ::testing::Test {
 protected:
  void SetUp() override {
    stub().reset();
    stub_filter_type::fail_syntax = false;
    stub_filter_type::fail_engines = false;
    stub_filter_type::fail_validate.clear();
  }
  void TearDown() override { SetUp(); }

  // A filter that submits a status to NSCA, as most real-time filters do.
  static std::shared_ptr<stub_config_object> config(const std::string &alias) {
    auto object = std::make_shared<stub_config_object>(alias);
    object->filter.timeout_msg = alias + " is quiet";
    return object;
  }
  // Add `object` and hand back the container it became, with a match waiting.
  std::shared_ptr<container_type> add(const std::shared_ptr<stub_config_object> &object, const stub_runtime_data &rd = stub_runtime_data()) {
    EXPECT_TRUE(helper.add_item(object, rd, "event-name"));
    const std::shared_ptr<container_type> item = helper.items.back();
    item->filter.message = object->get_alias() + ": matched";
    item->filter.records_.push_back({{"key", "value"}});
    return item;
  }
  static const PB::Commands::QueryResponseMessage::Response &sent(const std::size_t index) { return stub().submissions().at(index).payload(0); }

  // NSC_LOG_ERROR goes to stdout in a unit-test build.
  nscapi::test_helpers::stdout_capture out;
  helper_type helper{nscapi::plugin_singleton->get_core(), 7};
};
}  // namespace

// ----- add_item --------------------------------------------------------------

TEST_F(RealtimeFilterHelperItems, AddItemCopiesTheConfigurationOntoTheContainer) {
  const auto object = config("disk");
  object->filter.target = "NRDP";
  object->filter.target_id = "central";
  object->filter.source_id = "this-host";
  object->filter.command = "disk_watch";
  object->filter.severity = NSCAPI::query_return_codes::returnWARN;
  object->filter.max_age = boost::posix_time::seconds(90);
  object->filter.silent_period = boost::posix_time::seconds(30);
  object->filter.debug = true;
  object->filter.escape_html = true;
  object->filter.run_on_startup = true;

  ASSERT_TRUE(helper.add_item(object, stub_runtime_data(), "disk-event"));
  ASSERT_EQ(1u, helper.items.size());
  const container_type &item = *helper.items.front();
  EXPECT_EQ("disk", item.get_alias());
  EXPECT_EQ("disk-event", item.get_event_name());
  EXPECT_EQ("NRDP", item.get_target());
  EXPECT_EQ("central", item.get_target_id());
  EXPECT_EQ("this-host", item.get_source_id());
  EXPECT_EQ("disk_watch", item.command);
  EXPECT_EQ("disk is quiet", item.timeout_msg);
  EXPECT_EQ(NSCAPI::query_return_codes::returnWARN, item.severity);
  EXPECT_EQ(boost::posix_time::seconds(90), item.max_age.value());
  EXPECT_EQ(boost::posix_time::seconds(30), item.silent_period.value());
  EXPECT_TRUE(item.debug);
  EXPECT_TRUE(item.escape_html);
  EXPECT_TRUE(item.startup_pending);
  EXPECT_FALSE(item.broken);
  // Only a filter that was built gets its data source started.
  EXPECT_TRUE(item.data.booted);
  EXPECT_EQ(0, item.error_count.load());
}

TEST_F(RealtimeFilterHelperItems, AFilterWithoutACommandReportsUnderItsAlias) {
  const auto item = add(config("disk"));
  EXPECT_EQ("disk", item->command);
  EXPECT_FALSE(item->startup_pending);
}

TEST_F(RealtimeFilterHelperItems, AnUnsetRenderingOptionKeepsTheFiltersDefault) {
  // Unset means "inherit": the summary keeps its own separator and the
  // number format is not touched at all.
  const auto item = add(config("disk"));
  EXPECT_EQ(", ", item->filter.summary.list_separator);
  EXPECT_FALSE(item->filter.context->number_format_set);
  EXPECT_FALSE(item->filter.human_number_format);
}

TEST_F(RealtimeFilterHelperItems, TheListSeparatorIsUnescaped) {
  const auto object = config("disk");
  object->filter.list_separator = "\\n";
  EXPECT_EQ("\n", add(object)->filter.summary.list_separator);
}

TEST_F(RealtimeFilterHelperItems, AConfiguredNumberFormatReachesTheFilter) {
  const auto object = config("disk");
  object->filter.decimals = 1;
  object->filter.byte_unit = "GB";
  object->filter.thousands_separator = " ";
  const auto item = add(object);
  ASSERT_TRUE(item->filter.context->number_format_set);
  EXPECT_TRUE(item->filter.human_number_format);
  EXPECT_EQ(1, item->filter.context->number_format.decimals);
  EXPECT_EQ("GB", item->filter.context->number_format.byte_unit);
  EXPECT_EQ(" ", item->filter.context->number_format.thousands_separator);
}

TEST_F(RealtimeFilterHelperItems, AnUnknownByteUnitIsLoggedButDoesNotStopTheFilter) {
  // A one-shot query is rejected for this; persistent monitoring is not taken
  // down by a formatting typo.
  const auto object = config("disk");
  object->filter.byte_unit = "furlongs";
  const auto item = add(object);
  EXPECT_FALSE(item->broken);
  EXPECT_TRUE(out.contains("Invalid byte unit: furlongs")) << out.str();
  EXPECT_TRUE(out.contains("in real-time filter 'disk'; falling back to auto-scaling")) << out.str();
}

TEST_F(RealtimeFilterHelperItems, AFilterThatDoesNotBuildIsKeptAsBroken) {
  struct failure {
    const char *step;
    const char *logged;
  };
  for (const failure &f : {failure{"syntax", "Failed to build strings bad"}, failure{"engines", "Failed to build filters: bad"},
                           failure{"validate", "Failed to validate filter for bad: no such keyword"}}) {
    SetUp();
    out.clear();
    helper_type h(nscapi::plugin_singleton->get_core(), 7);
    stub_filter_type::fail_syntax = std::string(f.step) == "syntax";
    stub_filter_type::fail_engines = std::string(f.step) == "engines";
    if (std::string(f.step) == "validate") stub_filter_type::fail_validate = "no such keyword";

    const auto object = config("bad");
    object->filter.run_on_startup = true;
    object->filter.max_age = boost::posix_time::seconds(1);
    EXPECT_FALSE(h.add_item(object, stub_runtime_data(), "e")) << f.step;
    EXPECT_TRUE(out.contains(f.logged)) << f.step << ": " << out.str();

    // Kept, so the metrics show a filter that never came up...
    ASSERT_EQ(1u, h.items.size()) << f.step;
    const std::shared_ptr<container_type> item = h.items.front();
    EXPECT_TRUE(item->broken) << f.step;
    EXPECT_FALSE(item->data.booted) << f.step;
    const std::map<std::string, long long> counts = h.get_counts();
    EXPECT_EQ(1, counts.at("bad.errors")) << f.step;
    EXPECT_EQ(0, counts.at("bad.fired")) << f.step;

    // ...and inert: no half-built filter ever runs, primes or times out.
    EXPECT_FALSE(h.has_pending_startup()) << f.step;
    EXPECT_TRUE(h.process_startup()) << f.step;
    h.process_items(0);
    h.do_process_no_items(boost::posix_time::second_clock::local_time() + boost::posix_time::hours(1));
    h.touch_all();
    h.bump_all_errors();
    EXPECT_FALSE(h.find_minimum_timeout()) << f.step;
    EXPECT_TRUE(stub().submissions().empty()) << f.step;
    EXPECT_EQ(0, item->filter.start_match_calls) << f.step;
    EXPECT_TRUE(item->data.last_touch.is_not_a_date_time()) << f.step;
    // The build failure stays the one error counted.
    EXPECT_EQ(1, item->error_count.load()) << f.step;
  }
}

// ----- run on startup ----------------------------------------------------------

TEST_F(RealtimeFilterHelperItems, StartupPrimesOnlyTheFiltersThatAskedForIt) {
  const auto primed_config = config("primed");
  primed_config->filter.run_on_startup = true;
  primed_config->filter.command = "primed_cmd";
  primed_config->filter.target_id = "central";
  const auto primed = add(primed_config);
  const auto plain = add(config("plain"));
  ASSERT_TRUE(helper.has_pending_startup());

  EXPECT_TRUE(helper.process_startup());
  EXPECT_FALSE(helper.has_pending_startup());
  // The message the `maximum age` timeout would send, as OK.
  ASSERT_EQ(1u, stub().submissions().size());
  EXPECT_EQ("NSCA", stub().submissions().front().channel());
  EXPECT_EQ("central", stub().submissions().front().header().recipient_id());
  EXPECT_EQ("primed_cmd", sent(0).command());
  EXPECT_EQ(PB::Common::ResultCode::OK, sent(0).result());
  EXPECT_EQ("primed is quiet", sent(0).lines(0).message());
  // Delivering counts as hearing from the filter; the other one is untouched.
  EXPECT_FALSE(primed->data.last_touch.is_not_a_date_time());
  EXPECT_TRUE(plain->data.last_touch.is_not_a_date_time());
  EXPECT_EQ(0, helper.startup_attempts);

  // Once delivered it is not sent again.
  EXPECT_TRUE(helper.process_startup());
  EXPECT_EQ(1u, stub().submissions().size());
}

TEST_F(RealtimeFilterHelperItems, AStartupMessageThatCannotBeDeliveredYetIsRetried) {
  // The destination module has not registered its channel yet.
  const auto object = config("primed");
  object->filter.run_on_startup = true;
  const auto item = add(object);
  stub().fail_submissions();

  EXPECT_FALSE(helper.process_startup());
  EXPECT_FALSE(helper.process_startup());
  EXPECT_EQ(2, helper.startup_attempts);
  EXPECT_TRUE(helper.has_pending_startup());
  // Not an error yet, and not logged as one.
  EXPECT_EQ(0, item->error_count.load());
  EXPECT_FALSE(out.contains("giving up")) << out.str();
  EXPECT_TRUE(stub().has_logged("Startup message for 'primed' could not be delivered yet, will retry"));
  EXPECT_TRUE(item->data.last_touch.is_not_a_date_time());

  stub().fail_submissions(false);
  EXPECT_TRUE(helper.process_startup());
  EXPECT_FALSE(helper.has_pending_startup());
  EXPECT_EQ(3u, stub().submissions().size());
  EXPECT_EQ(0, item->error_count.load());
}

TEST_F(RealtimeFilterHelperItems, AStartupMessageIsAbandonedAfterTheLastAttempt) {
  const auto object = config("primed");
  object->filter.run_on_startup = true;
  const auto item = add(object);
  stub().fail_submissions();

  for (int round = 1; round < helper_type::max_startup_attempts; ++round) {
    EXPECT_FALSE(helper.process_startup()) << round;
  }
  EXPECT_EQ(0, item->error_count.load());
  // The last round gives up: nothing is pending any more, and now it is an error.
  EXPECT_TRUE(helper.process_startup());
  EXPECT_FALSE(helper.has_pending_startup());
  EXPECT_EQ(1, item->error_count.load());
  EXPECT_TRUE(out.contains("Failed to submit startup message for 'primed', giving up: ")) << out.str();
  EXPECT_EQ(static_cast<std::size_t>(helper_type::max_startup_attempts), stub().submissions().size());

  // And stays abandoned.
  EXPECT_TRUE(helper.process_startup());
  EXPECT_EQ(static_cast<std::size_t>(helper_type::max_startup_attempts), stub().submissions().size());
  EXPECT_EQ(1, item->error_count.load());
}

// ----- process_items -----------------------------------------------------------

TEST_F(RealtimeFilterHelperItems, AMatchIsSubmittedWithTheFiltersSeverityAndCounted) {
  const auto object = config("disk");
  object->filter.severity = NSCAPI::query_return_codes::returnCRIT;
  object->filter.source_id = "this-host";
  const auto item = add(object);

  helper.process_items(0);
  ASSERT_EQ(1u, stub().submissions().size());
  EXPECT_EQ("NSCA", stub().submissions().front().channel());
  EXPECT_EQ("this-host", stub().submissions().front().header().sender_id());
  EXPECT_EQ("disk", sent(0).command());
  EXPECT_EQ(PB::Common::ResultCode::CRITICAL, sent(0).result());
  EXPECT_EQ("disk: matched", sent(0).lines(0).message());
  EXPECT_FALSE(item->data.last_touch.is_not_a_date_time());
  const std::map<std::string, long long> counts = helper.get_counts();
  EXPECT_EQ(1, counts.at("disk.fired"));
  EXPECT_EQ(0, counts.at("disk.errors"));
}

TEST_F(RealtimeFilterHelperItems, AMatchWithNothingToRenderSaysSo) {
  const auto item = add(config("disk"));
  item->filter.message.clear();
  helper.process_items(0);
  ASSERT_EQ(1u, stub().submissions().size());
  EXPECT_EQ("Nothing matched", sent(0).lines(0).message());
}

TEST_F(RealtimeFilterHelperItems, SeverityMinusOneLeavesTheVerdictToTheFilter) {
  const auto object = config("disk");
  object->filter.severity = -1;
  const auto item = add(object);
  // start_match() of the real filter resets the summary; the stub keeps what
  // the "engines" reached.
  item->filter.summary.returnCode = NSCAPI::query_return_codes::returnWARN;
  helper.process_items(0);
  ASSERT_EQ(1u, stub().submissions().size());
  EXPECT_EQ(PB::Common::ResultCode::WARNING, sent(0).result());
}

TEST_F(RealtimeFilterHelperItems, AnAlertStartsTheSilentPeriod) {
  const auto object = config("disk");
  object->filter.silent_period = boost::posix_time::minutes(10);
  const auto item = add(object);
  // As every module does once its filters are added: the periods are counted
  // from here.
  helper.touch_all();

  helper.process_items(0);
  helper.process_items(0);
  helper.process_items(0);
  // The first match went out; the next two are evaluated and counted, and
  // kept to themselves.
  EXPECT_EQ(1u, stub().submissions().size());
  EXPECT_EQ(3, item->filter.start_match_calls);
  EXPECT_EQ(3, helper.get_counts().at("disk.fired"));
}

TEST_F(RealtimeFilterHelperItems, DataThatDoesNotConcernAFilterIsNotEvaluated) {
  stub_runtime_data unconcerned;
  unconcerned.changed = false;
  const auto skipped = add(config("other"), unconcerned);
  const auto item = add(config("disk"));

  helper.process_items(0);
  EXPECT_EQ(0, skipped->filter.start_match_calls);
  EXPECT_TRUE(skipped->data.last_touch.is_not_a_date_time());
  EXPECT_EQ(1, item->filter.start_match_calls);
  ASSERT_EQ(1u, stub().submissions().size());
  EXPECT_EQ("disk", sent(0).command());
}

TEST_F(RealtimeFilterHelperItems, AFilterThatDoesNotMatchSubmitsNothingAndIsNotTouched) {
  stub_runtime_data quiet;
  quiet.next_result = modern_filter::match_result(false, false);
  const auto item = add(config("disk"), quiet);
  helper.process_items(0);
  EXPECT_TRUE(stub().submissions().empty());
  EXPECT_TRUE(item->data.last_touch.is_not_a_date_time());
  EXPECT_EQ(0, helper.get_counts().at("disk.fired"));
}

TEST_F(RealtimeFilterHelperItems, EachEventRecordIsEmittedOnItsOwnAndABatchAsOne) {
  const auto single_config = config("single");
  single_config->filter.target = "event";
  const auto single = add(single_config);
  single->filter.records_.push_back({{"key", "second"}});
  const auto batch_config = config("batch");
  batch_config->filter.target = "events";
  const auto batch = add(batch_config);
  batch->filter.records_.push_back({{"key", "second"}});

  helper.process_items(0);
  EXPECT_TRUE(stub().submissions().empty());
  // `event`: one message per record. `events`: one message carrying both.
  ASSERT_EQ(3u, stub().events().size());
  EXPECT_EQ(1, stub().events().at(0).payload_size());
  EXPECT_EQ(1, stub().events().at(1).payload_size());
  EXPECT_EQ(2, stub().events().at(2).payload_size());
  EXPECT_EQ("event-name:single", stub().events().at(0).payload(0).event());
  EXPECT_EQ("event-name:batch", stub().events().at(2).payload(0).event());
  // Both asked the filter to keep the records.
  EXPECT_EQ(1, single->filter.fetch_hash_calls);
  EXPECT_EQ(1, batch->filter.fetch_hash_calls);
}

TEST_F(RealtimeFilterHelperItems, ADeliveryFailureIsCountedAgainstTheFilter) {
  // Still an alert as far as the silent period goes: the records matched.
  for (const std::string target : {"NSCA", "event", "events"}) {
    SetUp();
    out.clear();
    helper_type h(nscapi::plugin_singleton->get_core(), 7);
    const auto object = config("disk");
    object->filter.target = target;
    ASSERT_TRUE(h.add_item(object, stub_runtime_data(), "e"));
    const std::shared_ptr<container_type> item = h.items.back();
    item->filter.message = "disk: matched";
    item->filter.records_.push_back({{"key", "value"}});
    stub().fail_submissions();
    stub().fail_events();

    EXPECT_TRUE(h.process_item(item, 0, false)) << target;
    EXPECT_EQ(1, item->error_count.load()) << target;
    EXPECT_EQ(1, item->match_count.load()) << target;
    EXPECT_TRUE(out.contains("Failed to submit '")) << target << ": " << out.str();
  }
}

TEST_F(RealtimeFilterHelperItems, AnExceptionWhileEvaluatingIsCountedAgainstThatFilterOnly) {
  for (const char kind : {'s', 'n', 'x'}) {
    SetUp();
    helper_type h(nscapi::plugin_singleton->get_core(), 7);
    stub_runtime_data throwing;
    throwing.throw_on_process = kind;
    ASSERT_TRUE(h.add_item(config("bad"), throwing, "e"));
    ASSERT_TRUE(h.add_item(config("good"), stub_runtime_data(), "e"));
    h.items.back()->filter.message = "good: matched";

    h.process_items(0);
    const std::map<std::string, long long> counts = h.get_counts();
    EXPECT_EQ(1, counts.at("bad.errors")) << kind;
    EXPECT_EQ(0, counts.at("bad.fired")) << kind;
    EXPECT_EQ(0, counts.at("good.errors")) << kind;
    EXPECT_EQ(1, counts.at("good.fired")) << kind;
    // The filter after the failing one still ran and reported.
    ASSERT_EQ(1u, stub().submissions().size()) << kind;
    EXPECT_EQ("good", sent(0).command()) << kind;
    EXPECT_TRUE(stub().has_logged("Realtime filter 'bad' failed")) << kind;
  }
}

TEST_F(RealtimeFilterHelperItems, AnExceptionOutsideAnyFilterIsChargedToAllOfThem) {
  // has_changed() runs before a filter is picked, so its failure belongs to
  // the cycle: every filter that is running gets it, a broken one does not.
  for (const char kind : {'s', 'n', 'x'}) {
    SetUp();
    helper_type h(nscapi::plugin_singleton->get_core(), 7);
    ASSERT_TRUE(h.add_item(config("first"), stub_runtime_data(), "e"));
    stub_runtime_data throwing;
    throwing.throw_on_changed = kind;
    ASSERT_TRUE(h.add_item(config("second"), throwing, "e"));
    ASSERT_TRUE(h.add_item(config("third"), stub_runtime_data(), "e"));
    stub_filter_type::fail_syntax = true;
    ASSERT_FALSE(h.add_item(config("broken"), stub_runtime_data(), "e"));

    h.process_items(0);
    const std::map<std::string, long long> counts = h.get_counts();
    EXPECT_EQ(1, counts.at("first.errors")) << kind;
    EXPECT_EQ(1, counts.at("second.errors")) << kind;
    EXPECT_EQ(1, counts.at("third.errors")) << kind;
    EXPECT_EQ(1, counts.at("broken.errors")) << kind;
    // The cycle stopped where it threw.
    EXPECT_EQ(1, counts.at("first.fired")) << kind;
    EXPECT_EQ(0, counts.at("third.fired")) << kind;
    EXPECT_TRUE(stub().has_logged("Realtime processing faillure")) << kind;
  }
}

// ----- maximum age -------------------------------------------------------------

TEST_F(RealtimeFilterHelperItems, AFilterNotHeardFromForItsMaximumAgeReportsItsTimeoutMessage) {
  const auto object = config("heartbeat");
  object->filter.max_age = boost::posix_time::seconds(60);
  object->filter.command = "heartbeat_cmd";
  object->filter.target_id = "central";
  const auto item = add(object);
  const auto ageless = add(config("ageless"));
  const boost::posix_time::ptime start = make_time(12, 0, 0);
  item->touch(start, false);
  ageless->touch(start, false);

  helper.do_process_no_items(start + boost::posix_time::seconds(59));
  EXPECT_TRUE(stub().submissions().empty());

  helper.do_process_no_items(start + boost::posix_time::seconds(60));
  ASSERT_EQ(1u, stub().submissions().size());
  EXPECT_EQ("NSCA", stub().submissions().front().channel());
  EXPECT_EQ("central", stub().submissions().front().header().recipient_id());
  EXPECT_EQ("heartbeat_cmd", sent(0).command());
  EXPECT_EQ(PB::Common::ResultCode::OK, sent(0).result());
  EXPECT_EQ("heartbeat is quiet", sent(0).lines(0).message());

  // Reporting restarts the clock: the next one is a full period later.
  helper.do_process_no_items(start + boost::posix_time::seconds(119));
  EXPECT_EQ(1u, stub().submissions().size());
  helper.do_process_no_items(start + boost::posix_time::seconds(120));
  EXPECT_EQ(2u, stub().submissions().size());
  EXPECT_EQ(0, item->error_count.load());
  EXPECT_EQ(0, item->match_count.load());
}

TEST_F(RealtimeFilterHelperItems, ATimeoutThatCannotBeDeliveredIsCounted) {
  const auto object = config("heartbeat");
  object->filter.max_age = boost::posix_time::seconds(60);
  const auto item = add(object);
  item->touch(make_time(12, 0, 0), false);
  stub().fail_submissions();

  helper.do_process_no_items(make_time(12, 1, 0));
  EXPECT_EQ(1, item->error_count.load());
  EXPECT_TRUE(out.contains("Failed to submit result: ")) << out.str();
  // Still re-armed, so a destination that stays away is not hammered.
  helper.do_process_no_items(make_time(12, 1, 30));
  EXPECT_EQ(1, item->error_count.load());
}

TEST_F(RealtimeFilterHelperItems, ProcessNoItemsReportsWhatIsOverdueNow) {
  const auto object = config("heartbeat");
  object->filter.max_age = boost::posix_time::seconds(60);
  const auto item = add(object);
  item->touch(boost::posix_time::second_clock::local_time() - boost::posix_time::hours(1), false);
  helper.process_no_items();
  ASSERT_EQ(1u, stub().submissions().size());
  EXPECT_EQ("heartbeat is quiet", sent(0).lines(0).message());
  // process_items() ends with the same sweep.
  item->touch(boost::posix_time::second_clock::local_time() - boost::posix_time::hours(1), false);
  item->data.next_result = modern_filter::match_result(false, false);
  helper.process_items(0);
  EXPECT_EQ(2u, stub().submissions().size());
}

TEST_F(RealtimeFilterHelperItems, TouchAllRestartsEveryFiltersClock) {
  const auto object = config("heartbeat");
  object->filter.max_age = boost::posix_time::seconds(60);
  const auto item = add(object);
  item->touch(boost::posix_time::second_clock::local_time() - boost::posix_time::hours(1), false);
  helper.touch_all();
  helper.process_no_items();
  EXPECT_TRUE(stub().submissions().empty());
}

// ----- how long the real-time thread may sleep -----------------------------------

TEST_F(RealtimeFilterHelperItems, WithoutAMaximumAgeThereIsNothingToWakeUpFor) {
  add(config("ageless"));
  EXPECT_FALSE(helper.find_minimum_timeout());
  helper_type empty(nscapi::plugin_singleton->get_core(), 7);
  EXPECT_FALSE(empty.find_minimum_timeout());
}

TEST_F(RealtimeFilterHelperItems, TheNextWakeUpIsTheEarliestMaximumAge) {
  const auto slow_config = config("slow");
  slow_config->filter.max_age = boost::posix_time::hours(10);
  const auto fast_config = config("fast");
  fast_config->filter.max_age = boost::posix_time::hours(1);
  add(slow_config);
  add(fast_config);
  add(config("ageless"));
  helper.touch_all();

  const helper_type::op_duration wait = helper.find_minimum_timeout();
  ASSERT_TRUE(wait);
  // touch_all() and find_minimum_timeout() each read the wall clock, so the
  // wait is the fast filter's hour less however long the runner took between
  // the two. The periods are far enough apart that a stall of many minutes
  // still tells the fast one from the slow one.
  EXPECT_LE(wait.value().total_seconds(), 3600);
  EXPECT_GT(wait.value().total_seconds(), 1800);
}

TEST_F(RealtimeFilterHelperItems, AnOverdueFilterIsAssumedStaleAndTheWaitStartsOver) {
  const auto object = config("heartbeat");
  object->filter.max_age = boost::posix_time::hours(1);
  const auto item = add(object);
  item->touch(boost::posix_time::second_clock::local_time() - boost::posix_time::hours(5), false);

  const helper_type::op_duration wait = helper.find_minimum_timeout();
  ASSERT_TRUE(wait);
  // A full period from when the helper restarted the clocks. It reads the
  // wall clock once before that and once for it, so a stalled runner makes
  // the wait longer than the period, never shorter: no upper bound.
  EXPECT_GE(wait.value().total_seconds(), 3600);
  EXPECT_TRUE(out.contains("Invalid duration for eventlog check, assuming all values stale")) << out.str();
  EXPECT_FALSE(out.contains("Something is fishy")) << out.str();
}

TEST_F(RealtimeFilterHelperItems, AMaximumAgeThatCanNeverBeMetFallsBackToThirtySeconds) {
  // A zero period is overdue the moment it is touched; without the fallback
  // the real-time thread would spin.
  const auto object = config("heartbeat");
  object->filter.max_age = boost::posix_time::seconds(0);
  add(object);
  helper.touch_all();

  const helper_type::op_duration wait = helper.find_minimum_timeout();
  ASSERT_TRUE(wait);
  EXPECT_EQ(30, wait.value().total_seconds());
  EXPECT_TRUE(out.contains("Something is fishy with your periods, returning 30 seconds...")) << out.str();
}
