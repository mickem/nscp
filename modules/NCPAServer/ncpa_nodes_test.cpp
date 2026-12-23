// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The built-in NCPA nodes as the agent's checks and facts answer them. The
// queries run against a stand-in that answers with what check_cpu,
// check_memory, check_pagefile, check_uptime and check_users print for the
// arguments the tree sends; the expected JSON shapes and check lines are those
// of a real NCPA 3.1.2 agent (tests/fixtures/ncpa-golden), with that host's
// numbers replaced by the ones below.

#include "ncpa_nodes.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/json.hpp>
#include <map>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/protobuf/facts.hpp>

nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

namespace json = boost::json;
namespace sh = modern_filter::shorthand;

namespace {

using ncpa::check_result;
using ncpa::node_ptr;
using ncpa::render_options;
using ncpa::walk_context;

const long long kGiB = 1073741824LL;

std::string bytes(const long long v) { return std::to_string(v) + "B"; }

// What the checks print for the queries the tree sends. Out of order on
// purpose: check_cpu lists core_10 before core_2.
struct fake_agent {
  std::map<std::string, std::string> messages = {
      {"check_cpu", "core_0=3/1/2/97,core_10=10/5/5/90,core_2=40/30/10/60"},
      {"check_memory", bytes(16 * kGiB) + "|" + bytes(4 * kGiB) + "|" + bytes(12 * kGiB)},
      {"check_pagefile", bytes(4 * kGiB) + "|" + bytes(1 * kGiB) + "|" + bytes(3 * kGiB)},
      {"check_uptime", "1325s"},
      {"check_users", "2:alice,bob"},
  };
  std::map<std::string, int> status;
  std::vector<ncpa::query> seen;
  ncpa::os_facts os{"linux", "6.18.44", "x86_64"};

  ncpa::tree_sources sources() {
    ncpa::tree_sources src;
    src.run = [this](const ncpa::query &q, std::string &message) {
      seen.push_back(q);
      message = messages[q.command];
      return status[q.command];
    };
    src.os = [this]() { return os; };
    src.host_name = "vm";
    src.options.agent_version = "0.30.0";
    src.now = 1797751114.5;
    return src;
  }
};

walk_context gi() {
  walk_context ctx;
  ctx.opts.units = "Gi";
  return ctx;
}

std::string walk(const node_ptr &node, const walk_context &ctx = walk_context()) { return json::serialize(node->walk(ctx)); }

node_ptr at(const node_ptr &root, const std::vector<std::string> &path) {
  std::string failed;
  const node_ptr out = ncpa::resolve(root, path, failed);
  EXPECT_TRUE(out) << "no node at " << failed;
  return out;
}

ncpa::request_options thresholds(const std::string &warning, const std::string &critical) {
  ncpa::request_options opts;
  opts.warning = warning;
  opts.critical = critical;
  return opts;
}

// A check request on `path` the way the controller answers it: bind the
// thresholds, build the section with them, render with the check's status.
check_result check(fake_agent &agent, const std::vector<std::string> &path, walk_context ctx) {
  ncpa::bound_check bound;
  std::string error;
  if (!ncpa::bind_check(path, ctx.opts, bound, error)) {
    check_result r;
    r.returncode = 3;
    r.stdout_text = error;
    return r;
  }
  int status = 0;
  const node_ptr section = ncpa::build_section(path.front(), agent.sources(), &bound, status, error);
  if (!bound.source.empty() && status == 3 && !error.empty()) {
    check_result r;
    r.returncode = 3;
    r.stdout_text = "UNKNOWN: " + error;
    return r;
  }
  std::vector<std::string> below(path.begin() + 1, path.end());
  ctx.opts.status = status;
  return (below.empty() ? section : at(section, below))->run_check(ctx, render_options());
}

const ncpa::query &last_query(const fake_agent &agent) { return agent.seen.back(); }

std::string expression(const std::string &range, const sh::spec &s, const double factor = 1.0) {
  std::string out;
  if (!ncpa::range_expression(range, s, factor, out)) return "<invalid>";
  return out;
}

}  // namespace

// --------------------------------------------------------------------------
// thresholds: NCPA ranges become the check's filter expressions
// --------------------------------------------------------------------------

TEST(ncpa_thresholds, ranges_become_filter_expressions) {
  const sh::spec load("load", sh::above, sh::unit_percent_number);
  EXPECT_EQ(expression("", load), "none");
  EXPECT_EQ(expression("80", load), "load > 80");
  // NCPA's ":80" alerts where "80" does.
  EXPECT_EQ(expression(":80", load), "load > 80");
  EXPECT_EQ(expression("10:", load), "load < 10");
  EXPECT_EQ(expression("~:10", load), "load > 10");
  EXPECT_EQ(expression("10:20", load), "load < 10 or load > 20");
  EXPECT_EQ(expression("@10:20", load), "load >= 10 and load <= 20");
  EXPECT_EQ(expression("10.5", load), "load > 10.5");
  EXPECT_EQ(expression("80", sh::spec("used", sh::above, sh::unit_percent)), "used > 80%");
  EXPECT_EQ(expression("@60:120", sh::spec("uptime", sh::above, sh::unit_seconds)), "uptime >= 60 and uptime <= 120");
}

TEST(ncpa_thresholds, a_byte_range_is_scaled_to_bytes) {
  // -u Gi -w 8 on memory/virtual/used: 8 GiB, compared in bytes.
  EXPECT_EQ(expression("8", sh::spec("used", sh::above), 1073741824.0), "used > 8589934592");
  EXPECT_EQ(expression("@1:2", sh::spec("free", sh::above), 1000.0), "free >= 1000 and free <= 2000");
  // -u G -w 1.5: a fractional bound scales too; NCPA takes float(warning).
  EXPECT_EQ(expression("1.5", sh::spec("used", sh::above), 1e9), "used > 1500000000");
}

TEST(ncpa_thresholds, a_range_ncpa_refuses_is_refused) {
  for (const std::string bad : {"abc", "80,90", "20:10", "~:", "10:20:30"}) {
    EXPECT_EQ(expression(bad, sh::spec("load", sh::above)), "<invalid>") << bad;
  }
  // golden error-bad-range-check.json
  fake_agent agent;
  ncpa::request_options opts = thresholds("not-a-range", "90");
  ncpa::bound_check bound;
  std::string error;
  EXPECT_FALSE(ncpa::bind_check({"cpu", "percent"}, opts, bound, error));
  EXPECT_EQ(error, "Improper warning/critical format.");
}

TEST(ncpa_thresholds, each_checkable_node_is_judged_by_its_keyword) {
  struct sample {
    std::vector<std::string> path;
    const char *source;
    const char *warning;
  } samples[] = {
      {{"cpu", "percent"}, "cpu", "load > 80"},
      {{"cpu", "user"}, "cpu", "user > 80"},
      {{"cpu", "system"}, "cpu", "system > 80"},
      {{"cpu", "idle"}, "cpu", "idle > 80"},
      {{"cpu", "count"}, "cpu", "count > 80"},
      {{"memory", "virtual"}, "virtual", "used > 80%"},
      {{"memory", "virtual", "percent"}, "virtual", "used > 80%"},
      {{"memory", "swap"}, "swap", "used > 80%"},
      {{"system", "uptime"}, "uptime", "uptime > 80"},
      {{"user", "count"}, "user", "count > 80"},
  };
  for (const sample &s : samples) {
    ncpa::bound_check bound;
    std::string error;
    ASSERT_TRUE(ncpa::bind_check(s.path, thresholds("80", ""), bound, error)) << error;
    EXPECT_EQ(bound.source, s.source);
    EXPECT_EQ(bound.warning, s.warning);
    EXPECT_EQ(bound.critical, "none");
  }
  // A byte child is compared in bytes, after `units`; an explicit `unit`
  // turns the scaling off, as it does in NCPA.
  ncpa::request_options opts = thresholds("8", "");
  opts.units = "Gi";
  ncpa::bound_check bound;
  std::string error;
  ASSERT_TRUE(ncpa::bind_check({"memory", "virtual", "total"}, opts, bound, error));
  EXPECT_EQ(bound.warning, "size > 8589934592");
  opts.unit = "B";
  ASSERT_TRUE(ncpa::bind_check({"memory", "virtual", "total"}, opts, bound, error));
  EXPECT_EQ(bound.warning, "size > 8");
}

TEST(ncpa_thresholds, what_no_check_can_judge_is_refused) {
  ncpa::bound_check bound;
  std::string error;
  EXPECT_FALSE(ncpa::bind_check({"system", "time"}, thresholds("1", ""), bound, error));
  EXPECT_EQ(error.compare(0, 8, "UNKNOWN:"), 0) << error;
  // NCPA would judge the sum or the maximum; check_cpu judges each core.
  for (const std::string a : {"max", "min", "sum"}) {
    ncpa::request_options opts = thresholds("80", "");
    opts.aggregate = a;
    EXPECT_FALSE(ncpa::bind_check({"cpu", "percent"}, opts, bound, error)) << a;
  }
  ncpa::request_options delta = thresholds("80", "");
  delta.delta = true;
  EXPECT_FALSE(ncpa::bind_check({"cpu", "percent"}, delta, bound, error));
  // Without thresholds every option is fine.
  delta.warning.clear();
  EXPECT_TRUE(ncpa::bind_check({"cpu", "percent"}, delta, bound, error));
  EXPECT_TRUE(bound.source.empty());
}

TEST(ncpa_thresholds, text_nodes_and_parents_are_left_to_the_tree) {
  // NCPA's own answers: "could not convert string to float" for a text node,
  // "Unable to run check on node without check method" for a parent.
  for (const std::vector<std::string> &path : std::vector<std::vector<std::string> >{{"system", "node"}, {"user", "list"}, {"cpu"}, {"nosuchnode"}}) {
    ncpa::bound_check bound;
    std::string error;
    EXPECT_TRUE(ncpa::bind_check(path, thresholds("1", ""), bound, error));
    EXPECT_TRUE(bound.source.empty());
  }
}

// --------------------------------------------------------------------------
// queries: what each node asks its check for
// --------------------------------------------------------------------------

TEST(ncpa_queries, each_source_asks_its_check_for_a_plain_list) {
  EXPECT_EQ(ncpa::source_query("cpu", nullptr).arguments,
            (std::list<std::string>{"time=5s", "filter=core != 'total'", "warning=none", "critical=none", "top-syntax=%(list)",
                                    "detail-syntax=%(core_id)=%(load)/%(user)/%(system)/%(idle)", "list-separator=,"}));
  EXPECT_EQ(ncpa::source_query("virtual", nullptr).command, "check_memory");
  EXPECT_EQ(ncpa::source_query("swap", nullptr).command, "check_pagefile");
  EXPECT_EQ(ncpa::source_query("uptime", nullptr).arguments.back(), "max-unit=s");
  EXPECT_EQ(ncpa::source_query("user", nullptr).command, "check_users");
}

TEST(ncpa_queries, only_the_bound_source_carries_the_thresholds) {
  ncpa::bound_check bound;
  bound.source = "virtual";
  bound.warning = "used > 80%";
  const std::list<std::string> virt = ncpa::source_query("virtual", &bound).arguments;
  EXPECT_NE(std::find(virt.begin(), virt.end(), "warning=used > 80%"), virt.end());
  const std::list<std::string> swap = ncpa::source_query("swap", &bound).arguments;
  EXPECT_NE(std::find(swap.begin(), swap.end(), "warning=none"), swap.end());
}

// --------------------------------------------------------------------------
// cpu
// --------------------------------------------------------------------------

TEST(ncpa_cores, every_spelling_of_a_core_row_is_recognised) {
  long index = -1;
  EXPECT_TRUE(ncpa::core_index("core_3", index));
  EXPECT_EQ(index, 3);
  EXPECT_TRUE(ncpa::core_index("core 12", index));
  EXPECT_EQ(index, 12);
  // The Windows PDH reader has named cores by bare number.
  EXPECT_TRUE(ncpa::core_index("7", index));
  EXPECT_EQ(index, 7);
  EXPECT_FALSE(ncpa::core_index("total", index));
  EXPECT_FALSE(ncpa::core_index("core_", index));
  EXPECT_FALSE(ncpa::core_index("core_x", index));
  EXPECT_FALSE(ncpa::core_index("", index));
}

TEST(ncpa_cpu, lists_the_cores_in_order) {
  fake_agent agent;
  int status = 0;
  std::string error;
  const node_ptr cpu = ncpa::build_section("cpu", agent.sources(), nullptr, status, error);
  // golden cpu.json: {"cpu": {"count": [[4], "cores"], "idle": [[...], ...], "percent": ..., "system": ..., "user": ...}}
  EXPECT_EQ(
      walk(cpu),
      R"({"cpu":{"count":[[3],"cores"],"idle":[[9.7E1,6E1,9E1],"%"],"percent":[[3E0,4E1,1E1],"%"],"system":[[2E0,1E1,5E0],"%"],"user":[[1E0,3E1,5E0],"%"]}})");
  EXPECT_TRUE(error.empty());
}

TEST(ncpa_cpu, windows_core_names_build_the_same_tree) {
  fake_agent linux_agent, windows_agent;
  windows_agent.messages["check_cpu"] = "core 0=3/1/2/97,core 10=10/5/5/90,core 2=40/30/10/60";
  int status = 0;
  std::string error;
  EXPECT_EQ(walk(ncpa::build_section("cpu", windows_agent.sources(), nullptr, status, error)),
            walk(ncpa::build_section("cpu", linux_agent.sources(), nullptr, status, error)));
}

TEST(ncpa_cpu, percent_checks_like_the_real_agent) {
  fake_agent agent;
  walk_context ctx;
  ctx.opts = thresholds("80", "90");
  // golden cpu-percent-check.json
  check_result r = check(agent, {"cpu", "percent"}, ctx);
  EXPECT_EQ(r.returncode, 0);
  EXPECT_EQ(r.stdout_text, "OK: Percent was 3.00 %, 40.00 %, 10.00 % | 'percent_0'=3.00%;80;90; 'percent_1'=40.00%;80;90; 'percent_2'=10.00%;80;90;");
  // The thresholds went to check_cpu, which judged them.
  const std::list<std::string> &args = last_query(agent).arguments;
  EXPECT_NE(std::find(args.begin(), args.end(), "warning=load > 80"), args.end());
  EXPECT_NE(std::find(args.begin(), args.end(), "critical=load > 90"), args.end());
}

TEST(ncpa_cpu, the_checks_status_is_the_answer) {
  fake_agent agent;
  agent.status["check_cpu"] = 1;
  walk_context ctx;
  ctx.opts = thresholds("30", "90");
  const check_result r = check(agent, {"cpu", "percent"}, ctx);
  EXPECT_EQ(r.returncode, 1);
  EXPECT_EQ(r.stdout_text.compare(0, 8, "WARNING:"), 0) << r.stdout_text;
}

TEST(ncpa_cpu, avg_with_thresholds_is_judged_on_the_total_row) {
  fake_agent agent;
  // check_cpu renders its percentages as whole numbers on every platform.
  agent.messages["check_cpu"] = "total=18/12/6/82";
  walk_context ctx;
  ctx.opts = thresholds("80", "90");
  ctx.opts.aggregate = "avg";
  // The line of golden cpu-percent-check-avg.json, what the Nagios XI wizard sends.
  EXPECT_EQ(check(agent, {"cpu", "percent"}, ctx).stdout_text, "OK: Percent was 18.00 % | 'percent'=18.00%;80;90;");
  const std::list<std::string> &args = last_query(agent).arguments;
  EXPECT_NE(std::find(args.begin(), args.end(), "filter=core = 'total'"), args.end());
}

TEST(ncpa_cpu, aggregates_without_thresholds_are_computed_from_the_cores) {
  fake_agent agent;
  walk_context ctx;
  ctx.opts.aggregate = "sum";
  // golden cpu-percent-check-sum.json
  EXPECT_EQ(check(agent, {"cpu", "percent"}, ctx).stdout_text, "OK: Percent was 53.00 % | 'percent'=53.00%;;;");
}

TEST(ncpa_cpu, count_checks_like_the_real_agent) {
  fake_agent agent;
  // golden cpu-count-check.json: {"returncode": 0, "stdout": "OK: Count was 4 cores | 'count'=4;;;"}
  EXPECT_EQ(check(agent, {"cpu", "count"}, walk_context()).stdout_text, "OK: Count was 3 cores | 'count'=3;;;");
  // golden range-inside-check.json: check_cpu judged count inside 1..1000.
  agent.status["check_cpu"] = 1;
  walk_context ctx;
  ctx.opts = thresholds("@1:1000", "");
  const check_result r = check(agent, {"cpu", "count"}, ctx);
  EXPECT_EQ(r.stdout_text, "WARNING: Count was 3 cores | 'count'=3;@1:1000;;");
  const std::list<std::string> &args = last_query(agent).arguments;
  EXPECT_NE(std::find(args.begin(), args.end(), "warning=count >= 1 and count <= 1000"), args.end());
}

TEST(ncpa_cpu, the_node_itself_has_no_check) {
  fake_agent agent;
  // golden cpu-check.json
  const check_result r = check(agent, {"cpu"}, walk_context());
  EXPECT_EQ(r.returncode, 3);
  EXPECT_EQ(r.stdout_text, "UNKNOWN: Unable to run check on node without check method. Requested 'cpu' node.");
}

TEST(ncpa_cpu, a_check_that_does_not_answer_is_passed_on) {
  fake_agent agent;
  agent.messages["check_cpu"] = "No CPU data available yet (collector still initializing)";
  agent.status["check_cpu"] = 3;
  walk_context ctx;
  ctx.opts = thresholds("80", "90");
  const check_result r = check(agent, {"cpu", "percent"}, ctx);
  EXPECT_EQ(r.returncode, 3);
  EXPECT_EQ(r.stdout_text, "UNKNOWN: No CPU data available yet (collector still initializing)");
  // A walk leaves the node empty.
  int status = 0;
  std::string error;
  EXPECT_EQ(walk(ncpa::build_section("cpu", agent.sources(), nullptr, status, error)), R"({"cpu":{}})");
  EXPECT_EQ(error, "No CPU data available yet (collector still initializing)");
}

// --------------------------------------------------------------------------
// memory
// --------------------------------------------------------------------------

TEST(ncpa_memory, walks_like_the_real_agent) {
  fake_agent agent;
  int status = 0;
  std::string error;
  const node_ptr memory = ncpa::build_section("memory", agent.sources(), nullptr, status, error);
  // golden memory.json, with `default_units = Gi` as a stock agent has it.
  EXPECT_EQ(walk(memory, gi()),
            R"({"memory":{"virtual":{"available":[1.2E1,"GiB"],"total":[1.6E1,"GiB"],"percent":[2.5E1,"%"],"free":[1.2E1,"GiB"],"used":[4E0,"GiB"]},)"
            R"("swap":{"used":[1E0,"GiB"],"total":[4E0,"GiB"],"percent":[2.5E1,"%"],"free":[3E0,"GiB"]}}})");
  // Without units the values are whole bytes.
  EXPECT_EQ(walk(at(memory, {"virtual", "total"})), R"({"total":[17179869184,"B"]})");
}

TEST(ncpa_memory, virtual_checks_like_the_real_agent) {
  fake_agent agent;
  walk_context ctx = gi();
  ctx.opts.warning = "80";
  ctx.opts.critical = "90";
  // golden memory-virtual-check.json
  const check_result r = check(agent, {"memory", "virtual"}, ctx);
  EXPECT_EQ(r.returncode, 0);
  EXPECT_EQ(r.stdout_text,
            "OK: Memory usage was 25.00 % (Available: 12.00 GiB, Total: 16.00 GiB, Free: 12.00 GiB, Used: 4.00 GiB) | "
            "'available'=12.00GiB;;; 'total'=16.00GiB;;; 'percent'=25.00%;80;90; 'free'=12.00GiB;;; 'used'=4.00GiB;;;");
  // Only check_memory ran: the swap query is not needed for this check.
  ASSERT_EQ(agent.seen.size(), 1u);
  EXPECT_EQ(agent.seen[0].command, "check_memory");
}

TEST(ncpa_memory, swap_checks_like_the_real_agent) {
  fake_agent agent;
  walk_context ctx = gi();
  ctx.opts.warning = "50";
  ctx.opts.critical = "80";
  // golden memory-swap-check.json: the percentage is not in the perfdata.
  EXPECT_EQ(check(agent, {"memory", "swap"}, ctx).stdout_text,
            "OK: Swap usage was 25.00 % (Used: 1.00 GiB, Total: 4.00 GiB, Free: 3.00 GiB) | 'used'=1.00GiB;;; 'total'=4.00GiB;;; 'free'=3.00GiB;;;");
}

TEST(ncpa_memory, a_single_value_checks_like_the_real_agent) {
  fake_agent agent;
  // golden memory-virtual-total-check.json: "OK: Total was 15.71 GiB | 'total'=15.71GiB;;;"
  EXPECT_EQ(check(agent, {"memory", "virtual", "total"}, gi()).stdout_text, "OK: Total was 16.00 GiB | 'total'=16.00GiB;;;");
}

// The queries ask for whole numbers (bytes under decimals=0, seconds under
// max-unit=s), so anything else - a fraction, a locale's decimal comma, a
// scaled value - is an answer the tree does not understand, and it says so
// rather than reading "16,5" as 16.
TEST(ncpa_memory, an_answer_that_is_not_whole_numbers_is_refused) {
  ncpa::node_ptr out;
  EXPECT_TRUE(ncpa::parse_memory("virtual", "100B|40B|60B", out));
  EXPECT_FALSE(ncpa::parse_memory("virtual", "16,5B|4B|12B", out));
  EXPECT_FALSE(ncpa::parse_memory("virtual", "16.5B|4B|12B", out));
  EXPECT_FALSE(ncpa::parse_memory("virtual", "16GB|4GB|12GB", out));
  EXPECT_FALSE(ncpa::parse_memory("virtual", "-1B|4B|12B", out));
  double seconds = 0;
  EXPECT_TRUE(ncpa::parse_uptime("1325s", seconds));
  EXPECT_DOUBLE_EQ(seconds, 1325);
  EXPECT_FALSE(ncpa::parse_uptime("1325,5s", seconds));
}

// --------------------------------------------------------------------------
// system / user
// --------------------------------------------------------------------------

TEST(ncpa_system, walks_like_the_real_agent) {
  fake_agent agent;
  int status = 0;
  std::string error;
  // golden system.json, less what no source holds: the kernel build string
  // (`version` off Windows) and the time zone.
  EXPECT_EQ(walk(ncpa::build_section("system", agent.sources(), nullptr, status, error)),
            R"({"system":{"node":"vm","machine":"x86_64","uptime":[1.325E3,"s"],"time":1.7977511145E9,"release":"6.18.44",)"
            R"("agent_version":"0.30.0","system":"Linux","processor":"x86_64"}})");
}

TEST(ncpa_system, windows_reports_its_build_as_the_version) {
  fake_agent agent;
  agent.os = ncpa::os_facts{"windows", "10.0.20348", "x86_64"};
  int status = 0;
  std::string error;
  const json::object system = json::parse(walk(ncpa::build_section("system", agent.sources(), nullptr, status, error))).at("system").as_object();
  EXPECT_EQ(system.at("version").as_string(), "10.0.20348");
  EXPECT_FALSE(system.contains("release"));
  EXPECT_EQ(system.at("system").as_string(), "Windows");
}

TEST(ncpa_system, without_os_facts_only_what_the_agent_knows_is_reported) {
  fake_agent agent;
  agent.os = ncpa::os_facts();
  int status = 0;
  std::string error;
  EXPECT_EQ(walk(ncpa::build_section("system", agent.sources(), nullptr, status, error)),
            R"({"system":{"node":"vm","uptime":[1.325E3,"s"],"time":1.7977511145E9,"agent_version":"0.30.0"}})");
}

TEST(ncpa_system, uptime_checks_like_the_real_agent) {
  fake_agent agent;
  // golden system-uptime-check.json: "OK: Uptime was 22 minutes 5 seconds | 'uptime'=1325.00s;;;"
  EXPECT_EQ(check(agent, {"system", "uptime"}, walk_context()).stdout_text, "OK: Uptime was 22 minutes 5 seconds | 'uptime'=1325.00s;;;");
  // Units never rescale a duration.
  EXPECT_EQ(check(agent, {"system", "uptime"}, gi()).stdout_text, "OK: Uptime was 22 minutes 5 seconds | 'uptime'=1325.00s;;;");
  // golden system-uptime-check-warn.json: the range goes to check_uptime.
  walk_context ctx;
  ctx.opts.warning = "@60:120";
  EXPECT_EQ(check(agent, {"system", "uptime"}, ctx).stdout_text, "OK: Uptime was 22 minutes 5 seconds | 'uptime'=1325.00s;@60:120;;");
  const std::list<std::string> &args = last_query(agent).arguments;
  EXPECT_NE(std::find(args.begin(), args.end(), "warning=uptime >= 60 and uptime <= 120"), args.end());
}

TEST(ncpa_system, the_version_can_be_hidden_but_the_node_stays) {
  fake_agent agent;
  // golden system-agent-version-check.json
  EXPECT_EQ(check(agent, {"system", "agent_version"}, walk_context()).stdout_text, "OK: Agent_version was 0.30.0 | 'agent_version'=0.30.0;;;");
  ncpa::tree_sources src = agent.sources();
  src.options.expose_version = false;
  int status = 0;
  std::string error;
  EXPECT_EQ(walk(at(ncpa::build_section("system", src, nullptr, status, error), {"agent_version"})), R"({"agent_version":"hidden"})");
}

TEST(ncpa_system, a_threshold_on_a_text_node_is_unknown_as_in_ncpa) {
  fake_agent agent;
  walk_context ctx;
  ctx.opts.warning = "10";
  const check_result r = check(agent, {"system", "agent_version"}, ctx);
  EXPECT_EQ(r.returncode, 3);
  EXPECT_EQ(r.stdout_text, "could not convert string to float: '0.30.0'");
}

TEST(ncpa_system, without_an_uptime_the_node_is_left_out) {
  fake_agent agent;
  agent.messages["check_uptime"] = "";
  int status = 0;
  std::string error;
  const node_ptr system = ncpa::build_section("system", agent.sources(), nullptr, status, error);
  std::string failed;
  EXPECT_FALSE(ncpa::resolve(system, {"uptime"}, failed));
}

TEST(ncpa_user, walks_and_checks_like_the_real_agent) {
  fake_agent agent;
  agent.messages["check_users"] = "0:";
  int status = 0;
  std::string error;
  // golden user.json: {"user": {"count": [0, "users"], "list": [[], "users"], ...}}
  EXPECT_EQ(walk(ncpa::build_section("user", agent.sources(), nullptr, status, error)), R"({"user":{"count":[0,"users"],"list":[[],"users"]}})");
  agent.messages["check_users"] = "2:alice,bob";
  EXPECT_EQ(walk(ncpa::build_section("user", agent.sources(), nullptr, status, error)), R"({"user":{"count":[2,"users"],"list":[["alice","bob"],"users"]}})");
  walk_context ctx;
  ctx.opts = thresholds("5", "10");
  // golden user-count-check.json: "OK: Count was 0 users | 'count'=0;5;10;"
  EXPECT_EQ(check(agent, {"user", "count"}, ctx).stdout_text, "OK: Count was 2 users | 'count'=2;5;10;");
  const std::list<std::string> &args = last_query(agent).arguments;
  EXPECT_NE(std::find(args.begin(), args.end(), "warning=count > 5"), args.end());
}

TEST(ncpa_user, a_list_that_does_not_match_its_count_is_refused) {
  std::vector<std::string> users;
  EXPECT_FALSE(ncpa::parse_users("No users logged on", users));
  EXPECT_FALSE(ncpa::parse_users("3:alice,bob", users));
  EXPECT_TRUE(ncpa::parse_users("1:alice", users));
}

// --------------------------------------------------------------------------
// facts and the whole tree
// --------------------------------------------------------------------------

TEST(ncpa_facts, the_os_set_is_read_from_the_core_envelope) {
  PB::Facts::FactsResponseMessage message;
  PB::Facts::FactsResponseMessage::Response *payload = message.add_payload();
  PB::Facts::Object *os = payload->mutable_facts()->mutable_object_value();
  const auto add = [os](const std::string &key, const std::string &v) {
    PB::Facts::Field *f = os->add_fields();
    f->set_key(key);
    f->mutable_value()->set_string_value(v);
  };
  add("arch", "x86_64");
  add("family", "linux");
  add("name", "Ubuntu 24.04.1 LTS");
  add("version", "6.8.0-45-generic");
  const ncpa::os_facts facts = ncpa::parse_os_facts(message.SerializeAsString());
  EXPECT_EQ(facts.family, "linux");
  EXPECT_EQ(facts.version, "6.8.0-45-generic");
  EXPECT_EQ(facts.arch, "x86_64");
  // A core without facts, or with the set off.
  EXPECT_TRUE(ncpa::parse_os_facts("").family.empty());
  EXPECT_TRUE(ncpa::parse_os_facts(PB::Facts::FactsResponseMessage().SerializeAsString()).family.empty());
}

TEST(ncpa_root, holds_the_four_built_in_nodes) {
  fake_agent agent;
  const node_ptr root = ncpa::build_root(agent.sources());
  const json::object body = json::parse(walk(root)).at("root").as_object();
  EXPECT_TRUE(body.contains("cpu"));
  EXPECT_TRUE(body.contains("memory"));
  EXPECT_TRUE(body.contains("system"));
  EXPECT_TRUE(body.contains("user"));
  // golden root-check.json
  EXPECT_EQ(root->run_check(walk_context(), render_options()).stdout_text, "UNKNOWN: Unable to run check on node without check method. Requested 'root' node.");
  int status = 0;
  std::string error;
  EXPECT_EQ(ncpa::build_section("nosuchnode", agent.sources(), nullptr, status, error), nullptr);
}
