// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_state_store.hpp"

#include <gtest/gtest.h>

#include <initializer_list>
#include <map>
#include <string>
#include <vector>

using nsclient::core::check_state_store;
namespace cs = nsclient::core::check_state;
using cs::status;

namespace {

cs::moment at(const long long seconds) {
  cs::moment m;
  m.steady = std::chrono::seconds(100000 + seconds);
  m.wall = 1700000000 + seconds;
  return m;
}

cs::observation result(const std::string &name, const status s, const std::string &message = "") {
  cs::observation o;
  o.key = cs::named_key(name);
  o.name = name;
  o.command = name;
  o.result = s;
  o.message = message;
  return o;
}

PB::Commands::QueryRequestMessage request(const std::string &command, std::initializer_list<const char *> arguments = {}) {
  PB::Commands::QueryRequestMessage m;
  m.add_payload()->set_command(command);
  for (const char *a : arguments) m.mutable_payload(0)->add_arguments(a);
  return m;
}

PB::Commands::QueryResponseMessage answer(const std::string &command, const PB::Common::ResultCode code, const std::string &message = "text") {
  PB::Commands::QueryResponseMessage m;
  m.add_payload()->set_command(command);
  m.mutable_payload(0)->set_result(code);
  m.mutable_payload(0)->add_lines()->set_message(message);
  return m;
}

template <class Message>
void stamp(Message &m, const std::string &key, const std::string &value) {
  PB::Common::KeyValue *kv = m.mutable_header()->add_metadata();
  kv->set_key(key);
  kv->set_value(value);
}

PB::Commands::SubmitRequestMessage submission(const std::string &alias, const std::string &command, const PB::Common::ResultCode code,
                                              const std::string &sender = "") {
  PB::Commands::SubmitRequestMessage m;
  if (!sender.empty()) m.mutable_header()->set_sender_id(sender);
  m.add_payload()->set_command(command);
  m.mutable_payload(0)->set_alias(alias);
  m.mutable_payload(0)->set_result(code);
  m.mutable_payload(0)->add_lines()->set_message("text");
  return m;
}

std::map<std::string, std::string> data_of(const PB::Commands::EventMessage &m) {
  std::map<std::string, std::string> out;
  for (const PB::Common::KeyValue &kv : m.payload(0).data()) out[kv.key()] = kv.value();
  return out;
}

class CheckStateStore : public ::testing::Test {
 protected:
  check_state_store store_{at(0)};

  void configure(const long long confirm, const long long remove_after = 3600, const std::size_t max_entries = 100) {
    check_state_store::options o;
    o.confirm = confirm;
    o.remove_after = std::chrono::seconds(remove_after);
    o.max_entries = max_entries;
    store_.configure(o, at(0));
  }
  status overall(const long long now = 0) { return store_.get_summary(at(now)).status; }
  std::vector<PB::Health::CheckState> list(const bool all, const long long now = 0) {
    check_state_store::summary s;
    return store_.list(all, s, at(now));
  }
  std::string names(const bool all) {
    std::string out;
    for (const PB::Health::CheckState &c : list(all)) out += (out.empty() ? "" : ",") + c.name();
    return out;
  }
};

}  // namespace

// ---------------------------------------------------------------------------
// The overall status
// ---------------------------------------------------------------------------

TEST(check_state_rules, the_worst_status_ranks_unknown_between_warning_and_critical) {
  cs::counts c;
  EXPECT_EQ(cs::worst(c), status::ok) << "nothing has reported";
  c.ok = 5;
  EXPECT_EQ(cs::worst(c), status::ok);
  c.pending = 1;
  EXPECT_EQ(cs::worst(c), status::ok);
  c.warning = 1;
  EXPECT_EQ(cs::worst(c), status::warning);
  c.unknown = 1;
  EXPECT_EQ(cs::worst(c), status::unknown);
  c.critical = 1;
  EXPECT_EQ(cs::worst(c), status::critical);
  // The order the notification clients use, whichever of the two changes.
  EXPECT_LT(client::notify::severity(status::warning), client::notify::severity(status::unknown));
  EXPECT_LT(client::notify::severity(status::unknown), client::notify::severity(status::critical));
}

TEST(check_state_rules, the_event_follows_the_overall_status) {
  EXPECT_EQ(cs::decide_event(status::ok, status::ok), cs::event::none);
  EXPECT_EQ(cs::decide_event(status::critical, status::critical), cs::event::none);
  EXPECT_EQ(cs::decide_event(status::ok, status::warning), cs::event::degraded);
  EXPECT_EQ(cs::decide_event(status::warning, status::critical), cs::event::degraded);
  EXPECT_EQ(cs::decide_event(status::critical, status::warning), cs::event::degraded) << "better, but not well";
  EXPECT_EQ(cs::decide_event(status::unknown, status::ok), cs::event::restored);
}

TEST_F(CheckStateStore, starts_ok_and_empty) {
  const check_state_store::summary s = store_.get_summary(at(10));
  EXPECT_TRUE(s.enabled);
  EXPECT_EQ(s.status, status::ok);
  EXPECT_EQ(s.tally.total(), 0u);
  EXPECT_EQ(s.since, at(0).wall);
  EXPECT_EQ(s.duration, 10);
}

TEST_F(CheckStateStore, a_check_fails_and_recovers) {
  store_.record(result("cpu", status::ok, "fine"), at(0));
  EXPECT_EQ(overall(), status::ok);
  EXPECT_TRUE(list(false).empty());

  store_.record(result("cpu", status::critical, "too hot"), at(60));
  EXPECT_EQ(overall(), status::critical);
  const std::vector<PB::Health::CheckState> failing = list(false, 90);
  ASSERT_EQ(failing.size(), 1u);
  EXPECT_EQ(failing[0].name(), "cpu");
  EXPECT_EQ(failing[0].status(), PB::Common::ResultCode::CRITICAL);
  EXPECT_TRUE(failing[0].confirmed());
  EXPECT_TRUE(failing[0].changed());
  EXPECT_EQ(failing[0].previous(), PB::Common::ResultCode::OK);
  EXPECT_EQ(failing[0].message(), "too hot");
  EXPECT_EQ(failing[0].since(), at(60).wall);
  EXPECT_EQ(failing[0].duration(), 30);

  store_.record(result("cpu", status::ok, "fine"), at(120));
  EXPECT_EQ(overall(), status::ok);
  EXPECT_TRUE(list(false).empty());
  EXPECT_EQ(names(true), "cpu");
}

TEST_F(CheckStateStore, a_first_result_that_is_unknown_counts) {
  // The tracker skips it for mails; a status page has to show it.
  store_.record(result("cpu", status::unknown), at(0));
  EXPECT_EQ(overall(), status::unknown);
}

TEST_F(CheckStateStore, the_overall_status_is_the_worst_of_all_checks) {
  store_.record(result("a", status::ok), at(0));
  store_.record(result("b", status::warning), at(0));
  store_.record(result("c", status::unknown), at(0));
  store_.record(result("d", status::critical), at(0));
  EXPECT_EQ(overall(), status::critical);
  EXPECT_EQ(names(false), "d,c,b") << "worst first";
  EXPECT_EQ(names(true), "d,c,b,a");

  store_.record(result("d", status::ok), at(1));
  EXPECT_EQ(overall(), status::unknown);
  store_.record(result("c", status::ok), at(2));
  EXPECT_EQ(overall(), status::warning);
  store_.record(result("b", status::ok), at(3));
  EXPECT_EQ(overall(), status::ok);

  const check_state_store::summary s = store_.get_summary(at(3));
  EXPECT_EQ(s.tally.ok, 4u);
  EXPECT_EQ(s.tally.problems(), 0u);
  EXPECT_EQ(s.since, at(3).wall);
}

// ---------------------------------------------------------------------------
// confirm
// ---------------------------------------------------------------------------

TEST_F(CheckStateStore, a_flap_shorter_than_confirm_changes_nothing) {
  configure(3);
  for (int i = 0; i < 3; ++i) store_.record(result("cpu", status::ok, "fine"), at(i));
  const std::uint64_t revision = store_.get_revision();
  store_.record(result("cpu", status::critical, "spike"), at(10));
  store_.record(result("cpu", status::critical, "spike"), at(11));
  EXPECT_EQ(overall(), status::ok);
  EXPECT_EQ(list(true)[0].message(), "fine") << "the text of the status that is shown";
  store_.record(result("cpu", status::ok), at(12));
  EXPECT_EQ(store_.get_revision(), revision);
  EXPECT_TRUE(store_.take_transitions().empty());

  for (int i = 0; i < 3; ++i) store_.record(result("cpu", status::critical, "down"), at(20 + i));
  EXPECT_EQ(overall(), status::critical);
  EXPECT_EQ(list(false, 30)[0].since(), at(20).wall) << "since the first of the run";
  EXPECT_EQ(list(false)[0].message(), "down");
}

TEST_F(CheckStateStore, a_new_check_is_pending_until_confirmed) {
  configure(2);
  store_.record(result("cpu", status::critical, "down"), at(0));
  EXPECT_EQ(overall(), status::ok);
  EXPECT_EQ(store_.get_summary(at(0)).tally.pending, 1u);
  EXPECT_TRUE(list(false).empty());
  ASSERT_EQ(list(true).size(), 1u);
  EXPECT_FALSE(list(true)[0].confirmed());
  EXPECT_EQ(list(true)[0].status(), PB::Common::ResultCode::CRITICAL);

  store_.record(result("cpu", status::warning), at(1));
  EXPECT_EQ(overall(), status::warning) << "two problems in a row, whichever they were";
  EXPECT_EQ(store_.get_summary(at(1)).tally.pending, 0u);
}

// ---------------------------------------------------------------------------
// Removal and the cap
// ---------------------------------------------------------------------------

TEST_F(CheckStateStore, a_silent_check_is_removed_and_the_system_restored) {
  store_.record(result("old", status::critical), at(0));
  store_.record(result("live", status::ok), at(0));
  store_.take_transitions();

  store_.record(result("live", status::ok), at(3600));
  EXPECT_EQ(store_.prune(at(3600)), 0u) << "not longer than, only as long as";
  EXPECT_EQ(store_.prune(at(3601)), 1u);
  EXPECT_EQ(overall(), status::ok);
  EXPECT_EQ(names(true), "live");

  const std::vector<cs::transition> t = store_.take_transitions();
  ASSERT_EQ(t.size(), 1u);
  EXPECT_EQ(cs::decide_event(t[0].from, t[0].to), cs::event::restored);
  EXPECT_EQ(t[0].reason, "removed");
  EXPECT_EQ(t[0].check, "old");
  EXPECT_EQ(t[0].lasted, 3601);
}

TEST_F(CheckStateStore, zero_never_removes_a_check) {
  configure(1, 0);
  store_.record(result("old", status::critical), at(0));
  EXPECT_EQ(store_.prune(at(100000000)), 0u);
  EXPECT_EQ(overall(), status::critical);
}

TEST_F(CheckStateStore, setting_the_clock_removes_nothing) {
  store_.record(result("cpu", status::critical), at(0));
  cs::moment later = at(10);
  later.wall += 86400;
  EXPECT_EQ(store_.prune(later), 0u);
  check_state_store::summary s;
  EXPECT_EQ(store_.list(false, s, later)[0].duration(), 10);
}

TEST_F(CheckStateStore, a_removed_check_that_returns_is_a_new_one) {
  store_.record(result("cpu", status::critical), at(0));
  const std::uint64_t id = list(true)[0].id();
  store_.prune(at(4000));
  store_.record(result("cpu", status::critical), at(4001));
  ASSERT_EQ(list(true).size(), 1u);
  EXPECT_NE(list(true)[0].id(), id);
  EXPECT_FALSE(list(true)[0].changed());
}

TEST_F(CheckStateStore, the_cap_gives_up_healthy_checks_before_failing_ones) {
  configure(1, 3600, 3);
  store_.record(result("bad", status::critical), at(0));
  store_.record(result("fine1", status::ok), at(1));
  store_.record(result("fine2", status::ok), at(2));
  store_.record(result("fine3", status::ok), at(3));
  EXPECT_EQ(names(true), "bad,fine2,fine3");
  EXPECT_EQ(store_.get_summary(at(3)).dropped, 1u);

  store_.record(result("bad2", status::warning), at(4));
  store_.record(result("bad3", status::warning), at(5));
  EXPECT_EQ(names(true), "bad,bad2,bad3");
  store_.record(result("fine4", status::ok), at(6));
  EXPECT_EQ(names(true), "bad,bad2,bad3") << "an OK never pushes out a failure";
  EXPECT_EQ(overall(), status::critical);
  store_.record(result("bad4", status::unknown), at(7));
  EXPECT_EQ(names(true), "bad4,bad2,bad3") << "a failure pushes out the one heard from longest ago";
  EXPECT_EQ(store_.get_summary(at(7)).tally.total(), 3u);
}

// ---------------------------------------------------------------------------
// The revision
// ---------------------------------------------------------------------------

TEST_F(CheckStateStore, the_revision_only_moves_on_a_change) {
  EXPECT_EQ(store_.get_revision(), 0u);
  store_.record(result("cpu", status::warning, "81%"), at(0));
  const std::uint64_t first = store_.get_revision();
  EXPECT_GT(first, 0u);
  store_.record(result("cpu", status::warning, "82%"), at(1));
  store_.prune(at(2));
  store_.get_summary(at(2));
  EXPECT_EQ(store_.get_revision(), first) << "a new text is not a change";
  EXPECT_EQ(list(true)[0].message(), "82%");

  store_.record(result("cpu", status::ok), at(3));
  const std::uint64_t second = store_.get_revision();
  EXPECT_GT(second, first);
  store_.record(result("disk", status::ok), at(4));
  const std::uint64_t third = store_.get_revision();
  EXPECT_GT(third, second) << "a new check, even one that is OK";
  store_.prune(at(100000));
  EXPECT_GT(store_.get_revision(), third);
}

// ---------------------------------------------------------------------------
// Transitions and events
// ---------------------------------------------------------------------------

TEST_F(CheckStateStore, only_a_change_of_the_overall_status_is_a_transition) {
  store_.record(result("a", status::warning), at(0));
  store_.record(result("b", status::warning), at(1));
  store_.record(result("c", status::critical), at(2));
  store_.record(result("a", status::critical), at(3));
  store_.record(result("a", status::ok), at(4));
  store_.record(result("c", status::ok), at(5));
  store_.record(result("b", status::ok), at(6));

  const std::vector<cs::transition> t = store_.take_transitions();
  ASSERT_EQ(t.size(), 4u);
  EXPECT_EQ(t[0].to, status::warning);
  EXPECT_EQ(t[1].to, status::critical);
  EXPECT_EQ(t[2].to, status::warning);
  EXPECT_EQ(t[3].to, status::ok);
  EXPECT_EQ(t[1].check, "c");
  ASSERT_EQ(t[1].failing.size(), 3u);
  EXPECT_EQ(t[1].failing[0].first, "c");
  EXPECT_LT(t[0].revision, t[1].revision);
  EXPECT_TRUE(store_.take_transitions().empty());
}

TEST_F(CheckStateStore, the_events_carry_the_status_and_the_failing_checks) {
  store_.record(result("cpu", status::ok), at(0));
  store_.record(result("disk", status::critical), at(100));
  store_.record(result("disk", status::ok), at(160));
  const std::vector<cs::transition> t = store_.take_transitions();
  ASSERT_EQ(t.size(), 2u);

  const PB::Commands::EventMessage degraded = cs::make_event(t[0]);
  ASSERT_EQ(degraded.payload_size(), 1);
  EXPECT_EQ(degraded.payload(0).event(), "health:degraded");
  std::map<std::string, std::string> data = data_of(degraded);
  EXPECT_EQ(data["status"], "CRITICAL");
  EXPECT_EQ(data["previous_status"], "OK");
  EXPECT_EQ(data["reason"], "result");
  EXPECT_EQ(data["check"], "disk");
  EXPECT_EQ(data["failing"], "disk (CRITICAL)");
  EXPECT_EQ(data["failing_count"], "1");
  EXPECT_EQ(data["total_count"], "2");
  EXPECT_EQ(data["message"], "System is degraded: CRITICAL, 1 of 2 checks failing: disk (CRITICAL)");

  const PB::Commands::EventMessage restored = cs::make_event(t[1]);
  EXPECT_EQ(restored.payload(0).event(), "health:restored");
  data = data_of(restored);
  EXPECT_EQ(data["status"], "OK");
  EXPECT_EQ(data["previous_status"], "CRITICAL");
  EXPECT_EQ(data["previous_duration"], "60");
  EXPECT_EQ(data["failing"], "");
  EXPECT_EQ(data["message"], "System is restored: no check is failing");
}

TEST_F(CheckStateStore, an_event_names_a_bounded_number_of_checks) {
  configure(1, 3600, 100);
  for (int i = 0; i < 30; ++i) store_.record(result("w" + std::to_string(100 + i), status::warning), at(i));
  store_.take_transitions();
  store_.record(result("crit", status::critical), at(40));
  const cs::transition t = store_.take_transitions().at(0);
  EXPECT_EQ(t.failing.size(), cs::max_event_checks);
  EXPECT_EQ(t.failing[0].first, "crit");
  const std::string text = cs::describe_failing(t);
  EXPECT_EQ(text.substr(text.size() - 12), " and 11 more");
}

TEST_F(CheckStateStore, uncollected_transitions_are_bounded) {
  for (int i = 0; i < 500; ++i) store_.record(result("flap", i % 2 ? status::ok : status::critical), at(i));
  EXPECT_EQ(store_.take_transitions().size(), check_state_store::max_pending_transitions);
}

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

TEST_F(CheckStateStore, disabling_forgets_everything_and_ends_a_degraded_state) {
  store_.record(result("cpu", status::critical), at(0));
  check_state_store::options o = store_.get_options();
  o.enabled = false;
  store_.configure(o, at(1));
  EXPECT_FALSE(store_.get_summary(at(1)).enabled);
  EXPECT_TRUE(list(true).empty());
  // The change to CRITICAL nobody had collected yet, and the end of it: a
  // subscriber told "degraded" must not be left there for good.
  const std::vector<cs::transition> told = store_.take_transitions();
  ASSERT_EQ(told.size(), 2u);
  EXPECT_EQ(told[0].to, status::critical);
  EXPECT_EQ(told[1].from, status::critical);
  EXPECT_EQ(told[1].to, status::ok);
  EXPECT_EQ(told[1].reason, "disabled");
  EXPECT_EQ(cs::decide_event(told[1].from, told[1].to), cs::event::restored);
  EXPECT_NE(cs::describe(told[1]).find("switched off"), std::string::npos);
  store_.record(result("cpu", status::critical), at(2));
  EXPECT_TRUE(list(true).empty());
  EXPECT_TRUE(store_.take_transitions().empty());
}

TEST_F(CheckStateStore, disabling_a_healthy_system_says_nothing) {
  store_.record(result("cpu", status::ok), at(0));
  check_state_store::options o = store_.get_options();
  o.enabled = false;
  store_.configure(o, at(1));
  EXPECT_TRUE(store_.take_transitions().empty());
}

TEST_F(CheckStateStore, a_reload_keeps_the_state) {
  store_.record(result("cpu", status::critical), at(0));
  const std::uint64_t revision = store_.get_revision();
  store_.configure(store_.get_options(), at(1));
  EXPECT_EQ(store_.get_revision(), revision);
  EXPECT_EQ(names(false), "cpu");
}

TEST_F(CheckStateStore, a_lowered_cap_trims_and_out_of_range_values_are_clamped) {
  store_.record(result("bad", status::critical), at(0));
  store_.record(result("fine", status::ok), at(1));
  check_state_store::options o = store_.get_options();
  o.max_entries = 0;
  o.confirm = 0;
  o.remove_after = std::chrono::seconds(-5);
  store_.configure(o, at(2));
  EXPECT_EQ(names(true), "bad");
  EXPECT_EQ(store_.get_options().max_entries, 1u);
  EXPECT_EQ(store_.get_options().confirm, 1);
  EXPECT_EQ(store_.get_options().remove_after.count(), 0);
}

// ---------------------------------------------------------------------------
// Which check a query is about
// ---------------------------------------------------------------------------

TEST(check_state_query, a_command_and_its_arguments_are_the_check) {
  const auto c = cs::from_query(request("check_drive", {"drive=c:"}), answer("check_drive", PB::Common::ResultCode::OK), "NRPEServer", false, true);
  const auto d = cs::from_query(request("Check_Drive", {"drive=d:"}), answer("check_drive", PB::Common::ResultCode::CRITICAL), "NRPEServer", false, true);
  const auto again = cs::from_query(request("Check_Drive", {"drive=c:"}), answer("check_drive", PB::Common::ResultCode::CRITICAL), "Web", false, true);
  ASSERT_EQ(c.size(), 1u);
  ASSERT_EQ(d.size(), 1u);
  EXPECT_NE(c[0].key, d[0].key);
  EXPECT_EQ(c[0].key, again[0].key) << "whoever asks, in whatever case";
  EXPECT_EQ(c[0].name, "check_drive");
  EXPECT_EQ(c[0].subject, "NRPEServer");
  EXPECT_FALSE(c[0].passive);
  EXPECT_EQ(c[0].arguments, std::vector<std::string>{"drive=c:"});
  EXPECT_NE(cs::active_key("x", request("x", {"ab", "c"}).payload(0).arguments()), cs::active_key("x", request("x", {"a", "bc"}).payload(0).arguments()));
}

TEST(check_state_query, credentials_reach_neither_the_key_nor_what_is_shown) {
  const auto r = cs::from_query(request("check_sql", {"password=hunter2", "query=select 1", "warning=count>1"}),
                                answer("check_sql", PB::Common::ResultCode::UNKNOWN, "bad option password=hunter2\nsecond line"), "", false, true);
  ASSERT_EQ(r.size(), 1u);
  EXPECT_EQ(r[0].arguments, std::vector<std::string>{"warning=count>1"});
  EXPECT_EQ(r[0].message, "bad option password=***");
  EXPECT_EQ(r[0].key.find("hunter2"), std::string::npos);
  EXPECT_TRUE(cs::from_query(request("check_cpu", {"warning=load>1"}), answer("check_cpu", PB::Common::ResultCode::OK), "", false, false)[0].arguments.empty());
}

TEST(check_state_query, a_nested_check_does_not_count) {
  EXPECT_TRUE(cs::from_query(request("check_cpu"), answer("check_cpu", PB::Common::ResultCode::CRITICAL), "", true, true).empty());
  // From check_timeout's thread the core cannot see the nesting.
  PB::Commands::QueryRequestMessage threaded = request("check_cpu");
  stamp(threaded, nscapi::health::nested_key, "1");
  EXPECT_TRUE(cs::from_query(threaded, answer("check_cpu", PB::Common::ResultCode::CRITICAL), "", false, true).empty());
}

TEST(check_state_query, a_denied_query_and_a_request_for_help_do_not_count) {
  PB::Commands::QueryResponseMessage denied = answer("check_cpu", PB::Common::ResultCode::UNKNOWN);
  stamp(denied, "nscp.query_denied", "check_cpu");
  EXPECT_TRUE(cs::from_query(request("check_cpu"), denied, "", false, true).empty());
  EXPECT_TRUE(cs::from_query(request("check_cpu", {"help-pb"}), answer("check_cpu", PB::Common::ResultCode::OK), "", false, true).empty());
  EXPECT_TRUE(cs::from_query(request("check_cpu", {"--help"}), answer("check_cpu", PB::Common::ResultCode::OK), "", false, true).empty());
  EXPECT_EQ(cs::from_query(request("check_x", {"service=help"}), answer("check_x", PB::Common::ResultCode::OK), "", false, true).size(), 1u);
}

TEST(check_state_query, a_batch_is_one_check_per_command) {
  PB::Commands::QueryRequestMessage batch = request("check_cpu", {"time=5m"});
  batch.add_payload()->set_command("check_memory");
  PB::Commands::QueryResponseMessage response = answer("check_memory", PB::Common::ResultCode::WARNING);
  response.add_payload()->set_command("check_cpu");
  const auto r = cs::from_query(batch, response, "", false, true);
  ASSERT_EQ(r.size(), 2u);
  EXPECT_EQ(r[0].name, "check_memory");
  EXPECT_TRUE(r[0].arguments.empty());
  EXPECT_EQ(r[1].name, "check_cpu");
  EXPECT_EQ(r[1].arguments, std::vector<std::string>{"time=5m"});
}

// ---------------------------------------------------------------------------
// Scheduled and passive checks
// ---------------------------------------------------------------------------

TEST(check_state_submission, a_scheduled_check_is_counted_once_under_its_alias) {
  // The query, as the Scheduler sends it: also when it is run through
  // run_schedules, and so nested.
  PB::Commands::QueryRequestMessage query = request("check_cpu", {"warning=load>80"});
  stamp(query, nscapi::health::check_name_key, "my cpu");
  for (const bool nested : {false, true}) {
    const auto r = cs::from_query(query, answer("check_cpu", PB::Common::ResultCode::CRITICAL), "Scheduler", nested, true);
    ASSERT_EQ(r.size(), 1u);
    EXPECT_EQ(r[0].key, cs::named_key("my cpu"));
    EXPECT_EQ(r[0].name, "my cpu");
    EXPECT_EQ(r[0].command, "check_cpu");
  }

  // The submission of the same result, even under another host's name.
  PB::Commands::SubmitRequestMessage submitted = submission("my cpu", "check_cpu", PB::Common::ResultCode::CRITICAL, "some-other-name");
  stamp(submitted, nscapi::health::check_name_key, "my cpu");
  stamp(submitted, nscapi::health::counted_key, "1");
  EXPECT_TRUE(cs::from_submission(submitted, "myhost").empty());

  // A query that failed outright was not counted, so its submission is.
  PB::Commands::SubmitRequestMessage failed = submission("", "check_cpu", PB::Common::ResultCode::UNKNOWN, "some-other-name");
  stamp(failed, nscapi::health::check_name_key, "my cpu");
  const auto r = cs::from_submission(failed, "myhost");
  ASSERT_EQ(r.size(), 1u);
  EXPECT_EQ(r[0].key, cs::named_key("my cpu"));
}

TEST(check_state_submission, a_passive_result_is_keyed_on_its_alias_or_command) {
  const auto aliased = cs::from_submission(submission("disk", "check_drive", PB::Common::ResultCode::WARNING), "myhost");
  ASSERT_EQ(aliased.size(), 1u);
  EXPECT_EQ(aliased[0].key, cs::named_key("disk"));
  EXPECT_EQ(aliased[0].name, "disk");
  EXPECT_EQ(aliased[0].command, "check_drive");
  EXPECT_TRUE(aliased[0].passive);

  const auto plain = cs::from_submission(submission("", "eventlog", PB::Common::ResultCode::OK), "myhost");
  ASSERT_EQ(plain.size(), 1u);
  EXPECT_EQ(plain[0].name, "eventlog");
  EXPECT_TRUE(cs::from_submission(submission("", "", PB::Common::ResultCode::OK), "myhost").empty());
}

TEST(check_state_submission, a_relayed_result_does_not_count) {
  EXPECT_TRUE(cs::from_submission(submission("disk", "", PB::Common::ResultCode::CRITICAL, "web01"), "myhost").empty());
  EXPECT_EQ(cs::from_submission(submission("disk", "", PB::Common::ResultCode::CRITICAL, "MyHost.example.com"), "myhost").size(), 1u);
  PB::Commands::SubmitRequestMessage per_payload = submission("disk", "", PB::Common::ResultCode::CRITICAL, "myhost");
  per_payload.mutable_payload(0)->set_source("web01");
  EXPECT_TRUE(cs::from_submission(per_payload, "myhost").empty());

  EXPECT_FALSE(cs::is_relayed("", "myhost"));
  EXPECT_FALSE(cs::is_relayed("MYHOST", "myhost"));
  EXPECT_FALSE(cs::is_relayed("myhost", "myhost.example.com"));
  EXPECT_FALSE(cs::is_relayed("localhost", "myhost"));
  EXPECT_FALSE(cs::is_relayed("web01", "")) << "a host that does not know its own name cannot tell";
  EXPECT_TRUE(cs::is_relayed("myhost.other.com", "myhost.example.com"));
  EXPECT_TRUE(cs::is_relayed("web01", "myhost.example.com"));
}
