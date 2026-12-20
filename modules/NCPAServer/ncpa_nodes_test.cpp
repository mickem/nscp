// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The built-in NCPA nodes as they are built from a metrics snapshot. The
// expected JSON shapes and check lines are those of a real NCPA 3.1.2 agent
// (tests/fixtures/ncpa-golden), with this machine's numbers replaced by the
// ones the snapshot below carries.

#include "ncpa_nodes.hpp"

#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <deque>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_metrics_helper.hpp>

nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

namespace json = boost::json;

namespace {

using ncpa::check_result;
using ncpa::metrics_snapshot;
using ncpa::node_ptr;
using ncpa::render_options;
using ncpa::walk_context;

const double kGiB = 1073741824.0;

PB::Metrics::MetricsBundle *child(PB::Metrics::MetricsBundle *parent, const std::string &key) {
  PB::Metrics::MetricsBundle *out = parent->add_children();
  out->set_key(key);
  return out;
}

void add_core(PB::Metrics::MetricsBundle *cpu, const std::string &name, const double user, const double kernel) {
  PB::Metrics::MetricsBundle *core = child(cpu, name);
  nscapi::metrics::metric(core, "idle").gauge(100.0 - user - kernel);
  nscapi::metrics::metric(core, "user").gauge(user);
  nscapi::metrics::metric(core, "kernel").gauge(kernel);
  nscapi::metrics::metric(core, "total").gauge(user + kernel);
}

void add_mem(PB::Metrics::MetricsBundle *mem, const std::string &section, const double total, const double avail) {
  PB::Metrics::MetricsBundle *s = child(mem, section);
  nscapi::metrics::metric(s, "total").gauge(total);
  nscapi::metrics::metric(s, "avail").gauge(avail);
  nscapi::metrics::metric(s, "used").gauge(total - avail);
}

// What the system module publishes at `full`. `core_name` is how it spells a
// per-core row: `core_` on Linux, `core ` on Windows.
PB::Metrics::MetricsMessage full_snapshot(const std::string &core_name = "core_") {
  PB::Metrics::MetricsMessage message;
  PB::Metrics::MetricsBundle *system = message.add_payload()->add_bundles();
  system->set_key("system");
  PB::Metrics::MetricsBundle *cpu = child(system, "cpu");
  // Out of order on purpose: core 10 must come after core 2.
  add_core(cpu, core_name + "10", 5, 5);
  add_core(cpu, core_name + "0", 1, 2);
  add_core(cpu, core_name + "2", 30, 10);
  add_core(cpu, "total", 12, 5.67);
  PB::Metrics::MetricsBundle *mem = child(system, "mem");
  add_mem(mem, "physical", 16 * kGiB, 12 * kGiB);
  add_mem(mem, "swap", 4 * kGiB, 3 * kGiB);
  PB::Metrics::MetricsBundle *uptime = child(system, "uptime");
  nscapi::metrics::metric(uptime, "ticks.raw").gauge(1325.4);
  return message;
}

// A snapshot holds a mutex and so cannot be returned by value: each one lives
// here for the rest of the test binary.
const metrics_snapshot &snapshot_of(const PB::Metrics::MetricsMessage &message) {
  static std::deque<metrics_snapshot> keep;
  keep.emplace_back();
  keep.back().set(message);
  return keep.back();
}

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

// --------------------------------------------------------------------------
// snapshot
// --------------------------------------------------------------------------

TEST(ncpa_snapshot, flattens_bundles_to_dotted_keys) {
  const metrics_snapshot &snapshot = snapshot_of(full_snapshot());
  double v = 0;
  ASSERT_TRUE(snapshot.get_number("system.mem.physical.total", v));
  EXPECT_DOUBLE_EQ(v, 16 * kGiB);
  ASSERT_TRUE(snapshot.get_number("system.uptime.ticks.raw", v));
  EXPECT_DOUBLE_EQ(v, 1325.4);
  EXPECT_FALSE(snapshot.get_number("system.mem.physical", v));
  EXPECT_FALSE(snapshot.empty());
  EXPECT_TRUE(metrics_snapshot().empty());
}

TEST(ncpa_snapshot, lists_the_instances_of_a_section) {
  const metrics_snapshot &snapshot = snapshot_of(full_snapshot());
  const std::vector<std::string> cpus = snapshot.instances("system.cpu.");
  EXPECT_EQ(cpus.size(), 4u);
  // `ticks.raw` is a metric whose key holds a dot, not an instance `ticks`
  // with a metric `raw` - which is what splitting on the last dot reads it
  // as, and why nothing enumerates the uptime section.
  EXPECT_TRUE(snapshot.instances("system.nosuch.").empty());
}

TEST(ncpa_snapshot, a_counter_is_read_like_a_gauge) {
  PB::Metrics::MetricsMessage message;
  PB::Metrics::MetricsBundle *b = message.add_payload()->add_bundles();
  b->set_key("x");
  nscapi::metrics::metric(b, "jobs").counter(7);
  double v = 0;
  ASSERT_TRUE(snapshot_of(message).get_number("x.jobs", v));
  EXPECT_DOUBLE_EQ(v, 7);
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

TEST(ncpa_cpu, lists_the_cores_in_order_and_leaves_the_total_row_out) {
  const node_ptr cpu = ncpa::build_cpu(snapshot_of(full_snapshot()));
  // golden cpu.json: {"cpu": {"count": [[4], "cores"], "idle": [[...], ...], "percent": ..., "system": ..., "user": ...}}
  EXPECT_EQ(walk(cpu), R"({"cpu":{"count":[[3],"cores"],"idle":[[9.7E1,6E1,9E1],"%"],"percent":[[3E0,4E1,1E1],"%"],"system":[[2E0,1E1,5E0],"%"],"user":[[1E0,3E1,5E0],"%"]}})");
}

TEST(ncpa_cpu, windows_core_names_build_the_same_tree) {
  EXPECT_EQ(walk(ncpa::build_cpu(snapshot_of(full_snapshot("core ")))), walk(ncpa::build_cpu(snapshot_of(full_snapshot("core_")))));
}

TEST(ncpa_cpu, percent_checks_like_the_real_agent) {
  const node_ptr percent = at(ncpa::build_cpu(snapshot_of(full_snapshot())), {"percent"});
  walk_context ctx;
  ctx.opts.warning = "80";
  ctx.opts.critical = "90";
  // golden cpu-percent-check.json
  check_result r = percent->run_check(ctx, render_options());
  EXPECT_EQ(r.returncode, 0);
  EXPECT_EQ(r.stdout_text, "OK: Percent was 3.00 %, 40.00 %, 10.00 % | 'percent_0'=3.00%;80;90; 'percent_1'=40.00%;80;90; 'percent_2'=10.00%;80;90;");
  // golden cpu-percent-check-avg.json: what the Nagios XI wizard sends.
  ctx.opts.aggregate = "avg";
  r = percent->run_check(ctx, render_options());
  EXPECT_EQ(r.stdout_text, "OK: Percent was 17.67 % | 'percent'=17.67%;80;90;");
  ctx.opts.warning = "10";
  r = percent->run_check(ctx, render_options());
  EXPECT_EQ(r.returncode, 1);
}

TEST(ncpa_cpu, count_checks_like_the_real_agent) {
  // golden cpu-count-check.json: {"returncode": 0, "stdout": "OK: Count was 4 cores | 'count'=4;;;"}
  const check_result r = at(ncpa::build_cpu(snapshot_of(full_snapshot())), {"count"})->run_check(walk_context(), render_options());
  EXPECT_EQ(r.stdout_text, "OK: Count was 3 cores | 'count'=3;;;");
}

TEST(ncpa_cpu, the_node_itself_has_no_check) {
  // golden cpu-check.json
  const check_result r = ncpa::build_cpu(snapshot_of(full_snapshot()))->run_check(walk_context(), render_options());
  EXPECT_EQ(r.returncode, 3);
  EXPECT_EQ(r.stdout_text, "UNKNOWN: Unable to run check on node without check method. Requested 'cpu' node.");
}

TEST(ncpa_cpu, without_per_core_rows_the_lists_are_empty) {
  // The `cpu` metrics section at `summary`: only the total row is published.
  PB::Metrics::MetricsMessage message;
  PB::Metrics::MetricsBundle *system = message.add_payload()->add_bundles();
  system->set_key("system");
  add_core(child(system, "cpu"), "total", 12, 5);
  EXPECT_EQ(walk(ncpa::build_cpu(snapshot_of(message))), R"({"cpu":{"count":[[0],"cores"],"idle":[[],"%"],"percent":[[],"%"],"system":[[],"%"],"user":[[],"%"]}})");
}

// --------------------------------------------------------------------------
// memory
// --------------------------------------------------------------------------

TEST(ncpa_memory, walks_like_the_real_agent) {
  const node_ptr memory = ncpa::build_memory(snapshot_of(full_snapshot()));
  // golden memory.json, with `default_units = Gi` as a stock agent has it.
  EXPECT_EQ(walk(memory, gi()),
            R"({"memory":{"virtual":{"available":[1.2E1,"GiB"],"total":[1.6E1,"GiB"],"percent":[2.5E1,"%"],"free":[1.2E1,"GiB"],"used":[4E0,"GiB"]},)"
            R"("swap":{"used":[1E0,"GiB"],"total":[4E0,"GiB"],"percent":[2.5E1,"%"],"free":[3E0,"GiB"]}}})");
  // Without units the values are whole bytes.
  EXPECT_EQ(walk(at(memory, {"virtual", "total"})), R"({"total":[17179869184,"B"]})");
}

TEST(ncpa_memory, virtual_checks_like_the_real_agent) {
  const node_ptr virt = at(ncpa::build_memory(snapshot_of(full_snapshot())), {"virtual"});
  walk_context ctx = gi();
  ctx.opts.warning = "80";
  ctx.opts.critical = "90";
  // golden memory-virtual-check.json
  check_result r = virt->run_check(ctx, render_options());
  EXPECT_EQ(r.returncode, 0);
  EXPECT_EQ(r.stdout_text,
            "OK: Memory usage was 25.00 % (Available: 12.00 GiB, Total: 16.00 GiB, Free: 12.00 GiB, Used: 4.00 GiB) | "
            "'available'=12.00GiB;;; 'total'=16.00GiB;;; 'percent'=25.00%;80;90; 'free'=12.00GiB;;; 'used'=4.00GiB;;;");
  ctx.opts.warning = "20";
  r = virt->run_check(ctx, render_options());
  EXPECT_EQ(r.returncode, 1);
  EXPECT_EQ(r.stdout_text.substr(0, 8), "WARNING:");
}

TEST(ncpa_memory, swap_checks_like_the_real_agent) {
  walk_context ctx = gi();
  ctx.opts.warning = "50";
  ctx.opts.critical = "80";
  // golden memory-swap-check.json: the percentage is not in the perfdata.
  const check_result r = at(ncpa::build_memory(snapshot_of(full_snapshot())), {"swap"})->run_check(ctx, render_options());
  EXPECT_EQ(r.stdout_text, "OK: Swap usage was 25.00 % (Used: 1.00 GiB, Total: 4.00 GiB, Free: 3.00 GiB) | 'used'=1.00GiB;;; 'total'=4.00GiB;;; 'free'=3.00GiB;;;");
}

TEST(ncpa_memory, a_single_value_checks_like_the_real_agent) {
  // golden memory-virtual-total-check.json: "OK: Total was 15.71 GiB | 'total'=15.71GiB;;;"
  const check_result r = at(ncpa::build_memory(snapshot_of(full_snapshot())), {"virtual", "total"})->run_check(gi(), render_options());
  EXPECT_EQ(r.stdout_text, "OK: Total was 16.00 GiB | 'total'=16.00GiB;;;");
}

TEST(ncpa_memory, the_windows_page_file_is_the_swap_node) {
  PB::Metrics::MetricsMessage message;
  PB::Metrics::MetricsBundle *system = message.add_payload()->add_bundles();
  system->set_key("system");
  PB::Metrics::MetricsBundle *mem = child(system, "mem");
  add_mem(mem, "physical", 8 * kGiB, 4 * kGiB);
  add_mem(mem, "page", 2 * kGiB, 1 * kGiB);
  EXPECT_EQ(walk(at(ncpa::build_memory(snapshot_of(message)), {"swap", "total"})), R"({"total":[2147483648,"B"]})");
}

TEST(ncpa_memory, without_the_section_the_node_has_no_children) {
  EXPECT_EQ(walk(ncpa::build_memory(metrics_snapshot())), R"({"memory":{}})");
}

// --------------------------------------------------------------------------
// system / user
// --------------------------------------------------------------------------

ncpa::system_info linux_box() {
  ncpa::system_info info;
  info.system = "Linux";
  info.node = "vm";
  info.release = "6.18.44";
  info.version = "#1 SMP";
  info.machine = "x86_64";
  info.processor = "x86_64";
  info.timezone = "UTC";
  info.timezone_dst = "UTC";
  return info;
}

ncpa::tree_options version(const std::string &v, const bool expose = true) {
  ncpa::tree_options out;
  out.agent_version = v;
  out.expose_version = expose;
  return out;
}

TEST(ncpa_system, walks_like_the_real_agent) {
  // golden system.json: strings and the time are bare, the uptime carries its
  // unit and the timezone is a pair.
  EXPECT_EQ(walk(ncpa::build_system(snapshot_of(full_snapshot()), linux_box(), version("0.30.0"), 1797751114.5)),
            R"({"system":{"node":"vm","machine":"x86_64","uptime":[1.325E3,"s"],"version":"#1 SMP","time":1.7977511145E9,"release":"6.18.44",)"
            R"("timezone":["UTC","UTC"],"agent_version":"0.30.0","system":"Linux","processor":"x86_64"}})");
}

TEST(ncpa_system, uptime_checks_like_the_real_agent) {
  const node_ptr system = ncpa::build_system(snapshot_of(full_snapshot()), linux_box(), version("0.30.0"), 0);
  walk_context ctx;
  // golden system-uptime-check.json: "OK: Uptime was 22 minutes 5 seconds | 'uptime'=1325.00s;;;"
  EXPECT_EQ(at(system, {"uptime"})->run_check(ctx, render_options()).stdout_text, "OK: Uptime was 22 minutes 5 seconds | 'uptime'=1325.00s;;;");
  // Units never rescale a duration.
  EXPECT_EQ(at(system, {"uptime"})->run_check(gi(), render_options()).stdout_text, "OK: Uptime was 22 minutes 5 seconds | 'uptime'=1325.00s;;;");
  ctx.opts.warning = "@60:1400";
  EXPECT_EQ(at(system, {"uptime"})->run_check(ctx, render_options()).returncode, 1);
}

TEST(ncpa_system, the_version_can_be_hidden_but_the_node_stays) {
  const node_ptr shown = ncpa::build_system(metrics_snapshot(), linux_box(), version("0.30.0"), 0);
  // golden system-agent-version-check.json
  EXPECT_EQ(at(shown, {"agent_version"})->run_check(walk_context(), render_options()).stdout_text, "OK: Agent_version was 0.30.0 | 'agent_version'=0.30.0;;;");
  const node_ptr hidden = ncpa::build_system(metrics_snapshot(), linux_box(), version("0.30.0", false), 0);
  EXPECT_EQ(walk(at(hidden, {"agent_version"})), R"({"agent_version":"hidden"})");
}

TEST(ncpa_system, without_an_uptime_metric_the_node_is_left_out) {
  const node_ptr system = ncpa::build_system(metrics_snapshot(), linux_box(), version("x"), 0);
  std::string failed;
  EXPECT_FALSE(ncpa::resolve(system, {"uptime"}, failed));
}

TEST(ncpa_user, walks_and_checks_like_the_real_agent) {
  // golden user.json: {"user": {"count": [0, "users"], "list": [[], "users"], ...}}
  EXPECT_EQ(walk(ncpa::build_user({})), R"({"user":{"count":[0,"users"],"list":[[],"users"]}})");
  const node_ptr user = ncpa::build_user({"alice", "bob"});
  EXPECT_EQ(walk(user), R"({"user":{"count":[2,"users"],"list":[["alice","bob"],"users"]}})");
  walk_context ctx;
  ctx.opts.warning = "5";
  ctx.opts.critical = "10";
  // golden user-count-check.json: "OK: Count was 0 users | 'count'=0;5;10;"
  EXPECT_EQ(at(user, {"count"})->run_check(ctx, render_options()).stdout_text, "OK: Count was 2 users | 'count'=2;5;10;");
}

// --------------------------------------------------------------------------
// the whole tree
// --------------------------------------------------------------------------

TEST(ncpa_root, holds_the_four_built_in_nodes) {
  const node_ptr root = ncpa::build_root(snapshot_of(full_snapshot()), version("0.30.0"));
  const json::object body = json::parse(walk(root)).at("root").as_object();
  EXPECT_TRUE(body.contains("cpu"));
  EXPECT_TRUE(body.contains("memory"));
  EXPECT_TRUE(body.contains("system"));
  EXPECT_TRUE(body.contains("user"));
  // golden root-check.json
  EXPECT_EQ(root->run_check(walk_context(), render_options()).stdout_text, "UNKNOWN: Unable to run check on node without check method. Requested 'root' node.");
  // The platform shim answered something for this machine.
  EXPECT_FALSE(body.at("system").as_object().at("node").as_string().empty());
  EXPECT_FALSE(body.at("system").as_object().at("system").as_string().empty());
}

TEST(ncpa_missing, a_full_snapshot_misses_nothing) { EXPECT_TRUE(ncpa::missing_sections(snapshot_of(full_snapshot())).empty()); }

TEST(ncpa_missing, names_each_section_the_tree_cannot_read) {
  EXPECT_EQ(ncpa::missing_sections(metrics_snapshot()).size(), 3u);
  // `cpu` at summary: the total row is there, the per-core rows are not.
  PB::Metrics::MetricsMessage message = full_snapshot();
  PB::Metrics::MetricsMessage summary;
  PB::Metrics::MetricsBundle *system = summary.add_payload()->add_bundles();
  system->set_key("system");
  add_core(child(system, "cpu"), "total", 1, 1);
  add_mem(child(system, "mem"), "physical", 2, 1);
  nscapi::metrics::metric(child(system, "uptime"), "ticks.raw").gauge(5);
  const std::vector<std::string> missing = ncpa::missing_sections(snapshot_of(summary));
  ASSERT_EQ(missing.size(), 1u);
  EXPECT_NE(missing[0].find("'cpu'"), std::string::npos);
}

}  // namespace
