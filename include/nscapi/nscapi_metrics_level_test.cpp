// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The per-module / per-section metrics publishing level: the parser, the
// inheritance from `default`, what a bad value falls back to, and what
// apply() does to a bundle at each level.

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <nscapi/nscapi_metrics_helper.hpp>
#include <nscapi/nscapi_metrics_level.hpp>
#include <set>
#include <string>
#include <vector>

using nscapi::metrics_level::level;
using nscapi::metrics_level::make_policy;
using nscapi::metrics_level::parse;
using nscapi::metrics_level::policy;
using nscapi::metrics_level::settings_values;

namespace {

std::vector<std::string> keys_of(const PB::Metrics::MetricsBundle &bundle) {
  std::vector<std::string> out;
  for (const PB::Metrics::Metric &m : bundle.value()) out.push_back(m.key());
  return out;
}

std::vector<std::string> sections_of(const PB::Metrics::MetricsBundle &bundle) {
  std::vector<std::string> out;
  for (const PB::Metrics::MetricsBundle &c : bundle.children()) out.push_back(c.key());
  return out;
}

// A module bundle with a per-instance section that has a total (cpu), one
// without an aggregate (temperature) and one with no instances (mem).
PB::Metrics::MetricsBundle sample_bundle() {
  using namespace nscapi::metrics;
  PB::Metrics::MetricsBundle top;
  top.set_key("system");
  metric(&top, "refresh_interval").unit("seconds").gauge(1);
  PB::Metrics::MetricsBundle *cpu = top.add_children();
  cpu->set_key("cpu");
  for (const std::string name : {"core_0", "core_1", "total"}) {
    for_instance(cpu, name, "core", core_label(name)).metric("idle").unit("percent").gauge(50);
  }
  PB::Metrics::MetricsBundle *temp = top.add_children();
  temp->set_key("temperature");
  for_instance(temp, "zone0", "zone").metric("temperature").unit("celsius").gauge(40);
  PB::Metrics::MetricsBundle *mem = top.add_children();
  mem->set_key("mem");
  metric(mem, "physical.total").unit("bytes").gauge(100);
  return top;
}

const std::set<std::string> kSummarisable = {"cpu"};

}  // namespace

// --- parsing ----------------------------------------------------------------

TEST(MetricsLevel, ParsesTheThreeNames) {
  level l = level::full;
  ASSERT_TRUE(parse("off", l));
  EXPECT_EQ(l, level::off);
  ASSERT_TRUE(parse("summary", l));
  EXPECT_EQ(l, level::summary);
  ASSERT_TRUE(parse("full", l));
  EXPECT_EQ(l, level::full);
}

TEST(MetricsLevel, ParsingIgnoresCaseAndBlanks) {
  level l = level::full;
  ASSERT_TRUE(parse("  Summary ", l));
  EXPECT_EQ(l, level::summary);
  ASSERT_TRUE(parse("OFF", l));
  EXPECT_EQ(l, level::off);
}

TEST(MetricsLevel, BooleanSpellingsMeanFullAndOff) {
  for (const char *on : {"true", "TRUE", "on", "yes", "1"}) {
    level l = level::off;
    ASSERT_TRUE(parse(on, l)) << on;
    EXPECT_EQ(l, level::full) << on;
  }
  for (const char *off : {"false", "False", "no", "0"}) {
    level l = level::full;
    ASSERT_TRUE(parse(off, l)) << off;
    EXPECT_EQ(l, level::off) << off;
  }
}

TEST(MetricsLevel, AnythingElseIsRejectedAndLeavesTheValueAlone) {
  for (const char *bad : {"", "  ", "partial", "2", "fulll", "sum"}) {
    level l = level::summary;
    EXPECT_FALSE(parse(bad, l)) << bad;
    EXPECT_EQ(l, level::summary) << bad;
  }
}

TEST(MetricsLevel, NamesRoundTrip) {
  for (const level l : {level::off, level::summary, level::full}) {
    level back = level::full;
    ASSERT_TRUE(parse(nscapi::metrics_level::to_string(l), back));
    EXPECT_EQ(back, l);
  }
}

// --- the policy -------------------------------------------------------------

TEST(MetricsLevel, ADefaultPolicyPublishesEverythingInFull) {
  const policy p;
  EXPECT_TRUE(p.is_full());
  EXPECT_TRUE(p.publishes_anything());
  EXPECT_EQ(p.level_for("cpu"), level::full);
}

TEST(MetricsLevel, ASectionWithoutAValueInheritsTheDefault) {
  settings_values v;
  v.default_value = "summary";
  v.sections["cpu"] = "";
  v.sections["network"] = "off";
  std::vector<std::string> errors;
  const auto p = make_policy(v, "/settings/x/metrics", errors);
  EXPECT_TRUE(errors.empty());
  EXPECT_EQ(p->level_for("cpu"), level::summary);
  EXPECT_EQ(p->level_for("network"), level::off);
  EXPECT_EQ(p->level_for("not-a-section"), level::summary);
}

TEST(MetricsLevel, AnUnknownDefaultIsReportedAndReadsAsFull) {
  settings_values v;
  v.default_value = "most";
  std::vector<std::string> errors;
  const auto p = make_policy(v, "/settings/x/metrics", errors);
  ASSERT_EQ(errors.size(), 1u);
  EXPECT_NE(errors[0].find("'most'"), std::string::npos) << errors[0];
  EXPECT_NE(errors[0].find("/settings/x/metrics"), std::string::npos) << errors[0];
  EXPECT_EQ(p->default_level(), level::full);
}

TEST(MetricsLevel, AnUnknownSectionValueIsReportedAndInherits) {
  settings_values v;
  v.default_value = "off";
  v.sections["cpu"] = "sometimes";
  v.sections["mem"] = "full";
  std::vector<std::string> errors;
  const auto p = make_policy(v, "/settings/x/metrics", errors);
  ASSERT_EQ(errors.size(), 1u);
  EXPECT_NE(errors[0].find("'cpu'"), std::string::npos) << errors[0];
  EXPECT_EQ(p->level_for("cpu"), level::off);
  EXPECT_EQ(p->level_for("mem"), level::full);
}

TEST(MetricsLevel, AnEmptyDefaultIsFull) {
  settings_values v;
  v.default_value = "";
  std::vector<std::string> errors;
  EXPECT_EQ(make_policy(v, "p", errors)->default_level(), level::full);
  EXPECT_TRUE(errors.empty());
}

TEST(MetricsLevel, DefaultOffPublishesNothingUnlessASectionIsTurnedBackOn) {
  EXPECT_FALSE(policy(level::off).publishes_anything());
  EXPECT_FALSE(policy(level::off, {{"cpu", level::off}}).publishes_anything());
  EXPECT_TRUE(policy(level::off, {{"cpu", level::summary}}).publishes_anything());
}

TEST(MetricsLevel, TheHolderSwapsPoliciesWhole) {
  nscapi::metrics_level::policy_holder holder;
  const auto before = holder.get();
  EXPECT_TRUE(before->is_full());
  holder.set(std::make_shared<const policy>(level::off));
  EXPECT_EQ(holder.get()->default_level(), level::off);
  // The copy taken before the swap is unchanged: a fetchMetrics round that
  // started under the old configuration finishes under it.
  EXPECT_TRUE(before->is_full());
  holder.set(nullptr);
  EXPECT_TRUE(holder.get()->is_full());
}

// --- apply ------------------------------------------------------------------

TEST(MetricsLevel, FullChangesNothing) {
  const PB::Metrics::MetricsBundle original = sample_bundle();
  PB::Metrics::MetricsBundle b = original;
  nscapi::metrics_level::apply(policy(), &b, kSummarisable);
  EXPECT_EQ(b.SerializeAsString(), original.SerializeAsString());
}

TEST(MetricsLevel, OffRemovesTheSection) {
  PB::Metrics::MetricsBundle b = sample_bundle();
  nscapi::metrics_level::apply(policy(level::full, {{"cpu", level::off}}), &b, kSummarisable);
  EXPECT_EQ(sections_of(b), (std::vector<std::string>{"temperature", "mem"}));
  EXPECT_EQ(keys_of(b), std::vector<std::string>{"refresh_interval"});
}

TEST(MetricsLevel, SummaryKeepsTheTotalAndDropsTheInstances) {
  PB::Metrics::MetricsBundle b = sample_bundle();
  nscapi::metrics_level::apply(policy(level::summary), &b, kSummarisable);
  ASSERT_EQ(sections_of(b), (std::vector<std::string>{"cpu", "temperature", "mem"}));
  EXPECT_EQ(keys_of(b.children(0)), std::vector<std::string>{"total.idle"});
  // No aggregate to fall back on: published in full rather than emptied.
  EXPECT_EQ(keys_of(b.children(1)), std::vector<std::string>{"zone0.temperature"});
  // No instances at all: summary is full.
  EXPECT_EQ(keys_of(b.children(2)), std::vector<std::string>{"physical.total"});
}

// A family broken down by something that is not an instance (the mode of CPU
// time) keeps the breakdown of its total row.
TEST(MetricsLevel, SummaryKeepsEveryBreakdownOfTheTotal) {
  using namespace nscapi::metrics;
  PB::Metrics::MetricsBundle top;
  top.set_key("system");
  PB::Metrics::MetricsBundle *cpu = top.add_children();
  cpu->set_key("cpu");
  for (const std::string name : {"core_0", "total"}) {
    for (const std::string mode : {"user", "idle"}) {
      metric(cpu, "time").key(name + ".time." + mode).label("core", core_label(name)).label("mode", mode).unit("seconds").counter(1);
    }
  }
  // An instance that is not the aggregate stays out, whatever a later label
  // happens to read.
  metric(cpu, "time").key("core_1.time.total").label("core", "1").label("mode", "total").unit("seconds").counter(1);
  nscapi::metrics_level::apply(policy(level::summary), &top, kSummarisable);
  EXPECT_EQ(keys_of(top.children(0)), (std::vector<std::string>{"total.time.user", "total.time.idle"}));
}

TEST(MetricsLevel, SummaryIsAStrictSubsetOfFull) {
  const PB::Metrics::MetricsBundle full = sample_bundle();
  PB::Metrics::MetricsBundle summary = full;
  nscapi::metrics_level::apply(policy(level::summary), &summary, kSummarisable);
  for (int s = 0; s < summary.children_size(); ++s) {
    const std::vector<std::string> all = keys_of(full.children(s));
    for (const std::string &k : keys_of(summary.children(s))) {
      EXPECT_NE(std::find(all.begin(), all.end(), k), all.end()) << k;
    }
  }
}

TEST(MetricsLevel, TheUnderscoreTotalOfTheDiskSectionIsAnAggregate) {
  PB::Metrics::MetricsBundle section;
  for (const std::string name : {"sda", "_Total", "sdb"}) {
    nscapi::metrics::for_instance(&section, name, "disk").metric("reads_per_sec").gauge(1);
  }
  nscapi::metrics::metric(&section, "loose").gauge(1);
  nscapi::metrics_level::summarise(&section);
  EXPECT_EQ(keys_of(section), (std::vector<std::string>{"_Total.reads_per_sec", "loose"}));
}

// --- apply_whole ------------------------------------------------------------

namespace {
// What a module that publishes whole hands the core: another module's bundle
// first, then its own - loose host counters, per-instance samples, a count.
PB::Metrics::MetricsMessage::Response whole_response() {
  using namespace nscapi::metrics;
  PB::Metrics::MetricsMessage::Response r;
  PB::Metrics::MetricsBundle *other = r.add_bundles();
  other->set_key("other");
  for_instance(other, "a", "thing").metric("x").gauge(1);
  PB::Metrics::MetricsBundle *own = r.add_bundles();
  own->set_key("hyperv");
  metric(own, "logical_processors").gauge(8);
  for (const std::string vm : {"web", "db"}) for_instance(own, vm, "vm").metric("vcpus").gauge(2);
  metric(own, "vms.total").gauge(2);
  return r;
}
}  // namespace

TEST(MetricsLevel, WholeAtFullChangesNothing) {
  const PB::Metrics::MetricsMessage::Response original = whole_response();
  PB::Metrics::MetricsMessage::Response r = original;
  nscapi::metrics_level::apply_whole(level::full, &r, 1);
  EXPECT_EQ(r.SerializeAsString(), original.SerializeAsString());
}

TEST(MetricsLevel, WholeOffRemovesOnlyTheModulesOwnBundles) {
  PB::Metrics::MetricsMessage::Response r = whole_response();
  nscapi::metrics_level::apply_whole(level::off, &r, 1);
  ASSERT_EQ(r.bundles_size(), 1);
  EXPECT_EQ(r.bundles(0).key(), "other");
}

TEST(MetricsLevel, WholeSummaryKeepsWhatHasNoInstanceLabelAndLeavesOthersAlone) {
  const PB::Metrics::MetricsMessage::Response full = whole_response();
  PB::Metrics::MetricsMessage::Response r = full;
  nscapi::metrics_level::apply_whole(level::summary, &r, 1);
  ASSERT_EQ(r.bundles_size(), 2);
  EXPECT_EQ(r.bundles(0).SerializeAsString(), full.bundles(0).SerializeAsString());
  EXPECT_EQ(keys_of(r.bundles(1)), (std::vector<std::string>{"logical_processors", "vms.total"}));
}

TEST(MetricsLevel, WholeWithNothingOfItsOwnIsANoOp) {
  PB::Metrics::MetricsMessage::Response r = whole_response();
  nscapi::metrics_level::apply_whole(level::off, &r, 2);
  EXPECT_EQ(r.bundles_size(), 2);
}

TEST(MetricsLevel, TheDefaultDescriptionNamesTheInstancesASummaryDrops) {
  EXPECT_NE(nscapi::metrics_level::default_key_description().find("samples (per core, per interface, per disk), and is"), std::string::npos);
  EXPECT_NE(nscapi::metrics_level::default_key_description("per node").find("samples (per node), and is"), std::string::npos);
}
