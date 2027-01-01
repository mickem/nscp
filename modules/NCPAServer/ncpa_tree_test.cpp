// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The node half of the NCPA bridge: the JSON shape a walk produces, how a path
// resolves, and how a RunnableParentNode folds its children into one line. The
// Nagios XI NCPA wizard reads the JSON shape, so these are a wire contract.

#include "ncpa_tree.hpp"

#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <chrono>
#include <memory>
#include <thread>

namespace json = boost::json;

namespace {

using ncpa::check_result;
using ncpa::leaf_node;
using ncpa::node_ptr;
using ncpa::parent_node;
using ncpa::render_options;
using ncpa::runnable_parent_node;
using ncpa::value;
using ncpa::values_type;
using ncpa::walk_context;

std::shared_ptr<leaf_node> leaf(const std::string &name, const values_type &vals, const std::string &unit, const bool scalar = true) {
  auto out = std::make_shared<leaf_node>(name, vals, unit);
  out->set_scalar(scalar);
  return out;
}

std::string walk(const node_ptr &node, const walk_context &ctx = walk_context()) { return json::serialize(node->walk(ctx)); }

// `text` as the Boost in use writes it: 1.5 is "1.5E0" up to Boost 1.92 and
// "1.5e+00" since. Everything else, the order of the keys included, is kept.
std::string golden(const char *text) { return json::serialize(json::parse(text)); }

// --------------------------------------------------------------------------
// path resolution
// --------------------------------------------------------------------------

TEST(ncpa_resolve, a_missing_child_resolves_to_nothing_and_names_the_segment) {
  const auto root = std::make_shared<parent_node>("root");
  const auto cpu = std::make_shared<parent_node>("cpu");
  cpu->add(leaf("count", values_type{value::from_int(4)}, "cores", false));
  root->add(cpu);

  std::string failed;
  EXPECT_FALSE(ncpa::resolve(root, {"cpu", "nosuchchild"}, failed));
  EXPECT_EQ(failed, "nosuchchild");
  failed.clear();
  EXPECT_FALSE(ncpa::resolve(root, {"nosuchnode", "count"}, failed));
  EXPECT_EQ(failed, "nosuchnode");
  // A leaf has no children: a segment below one is missing too.
  EXPECT_FALSE(ncpa::resolve(root, {"cpu", "count", "deeper"}, failed));
  EXPECT_EQ(failed, "deeper");
}

TEST(ncpa_resolve, a_missing_child_collects_what_ncpa_would_hint_from) {
  const auto root = std::make_shared<parent_node>("root");
  const auto cpu = std::make_shared<parent_node>("cpu");
  cpu->add(leaf("count", values_type{value::from_int(4)}, "cores", false));
  cpu->add(leaf("percent", values_type{value::from_int(4)}, "%", false));
  root->add(cpu);
  std::string failed;
  std::vector<std::string> seen;
  // Each segment found, then every child of the node the failed one was
  // looked for in.
  EXPECT_FALSE(ncpa::resolve(root, {"cpu", "nosuch"}, failed, &seen));
  EXPECT_EQ(seen, (std::vector<std::string>{"cpu", "count", "percent"}));
  seen.clear();
  // A leaf has no children to offer.
  EXPECT_FALSE(ncpa::resolve(root, {"cpu", "count", "deeper"}, failed, &seen));
  EXPECT_EQ(seen, (std::vector<std::string>{"cpu", "count"}));
}

TEST(ncpa_resolve, names_are_matched_with_their_case) {
  const auto root = std::make_shared<parent_node>("root");
  root->add(std::make_shared<parent_node>("cpu"));
  std::string failed;
  EXPECT_FALSE(ncpa::resolve(root, {"CPU"}, failed));
}

TEST(ncpa_resolve, an_empty_path_resolves_to_the_root) {
  const auto root = std::make_shared<parent_node>("root");
  std::string failed;
  const node_ptr node = ncpa::resolve(root, {}, failed);
  ASSERT_TRUE(node);
  EXPECT_EQ(node->name(), "root");
}

// --------------------------------------------------------------------------
// walk JSON
// --------------------------------------------------------------------------

TEST(ncpa_walk, a_scalar_leaf_is_value_then_unit) {
  EXPECT_EQ(walk(leaf("total", values_type{value::from_int(8589934592LL)}, "B")), R"({"total":[8589934592,"B"]})");
}

TEST(ncpa_walk, a_per_core_leaf_wraps_its_values_in_an_array) {
  const values_type cores{value::from_double(1.5), value::from_double(2.5)};
  EXPECT_EQ(walk(leaf("percent", cores, "%", false)), golden(R"({"percent":[[1.5E0,2.5E0],"%"]})"));
}

TEST(ncpa_walk, a_single_value_that_is_natively_a_list_stays_a_list) {
  // cpu/count answers [[8], "cores"], not [8, "cores"] - the wizard reads the
  // shape, so a one-core machine must not change it.
  EXPECT_EQ(walk(leaf("count", values_type{value::from_int(8)}, "cores", false)), R"({"count":[[8],"cores"]})");
}

TEST(ncpa_walk, a_unitless_leaf_has_no_unit_slot) {
  EXPECT_EQ(walk(leaf("device_name", values_type{value::from_string("/dev/sda1")}, "", false)), R"({"device_name":["/dev/sda1"]})");
}

TEST(ncpa_walk, a_parent_nests_its_children_under_its_own_name) {
  const auto memory = std::make_shared<parent_node>("memory");
  const auto swap = std::make_shared<parent_node>("swap");
  swap->add(leaf("total", values_type{value::from_int(1024)}, "B"));
  memory->add(swap);
  EXPECT_EQ(walk(memory), R"({"memory":{"swap":{"total":[1024,"B"]}}})");
}

TEST(ncpa_walk, the_unit_override_replaces_the_nodes_own) {
  walk_context ctx;
  ctx.opts.unit = "blocks";
  EXPECT_EQ(walk(leaf("total", values_type{value::from_int(1024)}, "B"), ctx), R"({"total":[1024,"blocks"]})");
}

TEST(ncpa_walk, units_scale_a_byte_leaf_in_the_walk_too) {
  walk_context ctx;
  ctx.opts.units = "Ki";
  EXPECT_EQ(walk(leaf("total", values_type{value::from_int(2048)}, "B"), ctx), golden(R"({"total":[2E0,"KiB"]})"));
}

TEST(ncpa_walk, aggregate_collapses_a_list_but_keeps_it_a_list) {
  walk_context ctx;
  ctx.opts.aggregate = "max";
  const values_type cores{value::from_double(1), value::from_double(9)};
  EXPECT_EQ(walk(leaf("percent", cores, "%", false), ctx), golden(R"({"percent":[[9E0],"%"]})"));
}

TEST(ncpa_walk, delta_on_a_counter_with_a_measured_rate_shows_the_rate) {
  // What the collector measured, not the difference to the last request.
  auto node = leaf("bytes_sent", values_type{value::from_int(6000000)}, "B");
  node->set_rates(values_type{value::from_int(2048)});
  walk_context ctx;
  EXPECT_EQ(walk(node, ctx), R"({"bytes_sent":[6000000,"B"]})");
  ctx.opts.units = "k";
  EXPECT_EQ(walk(node, ctx), golden(R"({"bytes_sent":[6E3,"kB"]})"));
  ctx.opts.delta = true;
  EXPECT_EQ(walk(node, ctx), golden(R"({"bytes_sent":[2.05E0,"kB/s"]})"));
}

TEST(ncpa_walk, delta_without_a_store_reports_zero_rather_than_a_raw_counter) {
  walk_context ctx;
  ctx.opts.delta = true;
  EXPECT_EQ(walk(leaf("read_bytes", values_type{value::from_int(50000)}, "B"), ctx), R"({"read_bytes":[0,"B/s"]})");
}

TEST(ncpa_walk, delta_does_not_mix_up_the_same_leaf_of_two_siblings) {
  // Every disk has a `read_time`; each is compared with its own last value.
  const auto disks = std::make_shared<parent_node>("physical");
  for (const int i : {1, 2}) {
    const auto d = std::make_shared<parent_node>("sd" + std::string(1, static_cast<char>('a' + i)));
    d->add(leaf("read_time", values_type{value::from_int(i * 1000)}, "ms"));
    disks->add(d);
  }
  ncpa::delta_store store;
  walk_context ctx;
  ctx.opts.delta = true;
  ctx.deltas = &store;
  ctx.accessor = "disk/physical";
  walk(disks, ctx);
  // The store counts whole seconds, and within one it reports 0 regardless.
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  EXPECT_EQ(walk(disks, ctx), golden(R"({"physical":{"sdb":{"read_time":[0E0,"ms/s"]},"sdc":{"read_time":[0E0,"ms/s"]}}})"));
}

TEST(ncpa_walk, a_failing_child_does_not_take_the_subtree_down) {
  // A leaf that throws is reported in its own key; a dashboard polling /api
  // still gets everything else.
  class throwing_node : public ncpa::node {
   public:
    throwing_node() : node("bad") {}
    json::value walk_body(const walk_context &) const override { throw std::runtime_error("nope"); }
  };
  const auto parent = std::make_shared<parent_node>("cpu");
  parent->add(std::make_shared<throwing_node>());
  parent->add(leaf("count", values_type{value::from_int(2)}, "cores", false));
  EXPECT_EQ(walk(parent), R"({"cpu":{"bad":"Error retrieving child: nope","count":[[2],"cores"]}})");
}

// --------------------------------------------------------------------------
// check mode
// --------------------------------------------------------------------------

TEST(ncpa_check_node, a_plain_parent_is_unknown) {
  const auto cpu = std::make_shared<parent_node>("cpu");
  const check_result result = cpu->run_check(walk_context(), render_options());
  EXPECT_EQ(result.returncode, 3);
  EXPECT_EQ(result.stdout_text, "UNKNOWN: Unable to run check on node without check method. Requested 'cpu' node.");
}

// memory/virtual as NCPA builds it: percentage primary, custom output, and the
// one node where the primary's own perfdata joins the line.
std::shared_ptr<runnable_parent_node> memory_virtual() {
  auto out = std::make_shared<runnable_parent_node>("virtual", "percent", "%");
  out->set_custom_output("Memory usage was");
  out->set_add_primary_to_perfdata(true);
  out->add(leaf("available", values_type{value::from_int(4294967296LL)}, "B"));
  out->add(leaf("total", values_type{value::from_int(8589934592LL)}, "B"));
  out->add(leaf("percent", values_type{value::from_double(50)}, "%"));
  out->add(leaf("free", values_type{value::from_int(4294967296LL)}, "B"));
  out->add(leaf("used", values_type{value::from_int(4294967296LL)}, "B"));
  return out;
}

TEST(ncpa_check_node, a_runnable_parent_folds_its_children_into_one_line) {
  walk_context ctx;
  ctx.opts.warning = "80";
  ctx.opts.critical = "90";

  const check_result result = memory_virtual()->run_check(ctx, render_options());
  EXPECT_EQ(result.returncode, 0);
  EXPECT_EQ(result.stdout_text,
            "OK: Memory usage was 50.00 % (Available: 4294967296 B, Total: 8589934592 B, Free: 4294967296 B, Used: 4294967296 B) | "
            "'available'=4294967296B;;; 'total'=8589934592B;;; 'percent'=50.00%;80;90; 'free'=4294967296B;;; 'used'=4294967296B;;;");
}

TEST(ncpa_check_node, the_checks_status_decides_the_return_code) {
  walk_context ctx;
  ctx.opts.warning = "40";
  ctx.opts.critical = "90";
  ctx.opts.status = 1;
  const check_result result = memory_virtual()->run_check(ctx, render_options());
  EXPECT_EQ(result.returncode, 1);
  EXPECT_EQ(result.stdout_text.compare(0, 8, "WARNING:"), 0) << result.stdout_text;
}

TEST(ncpa_check_node, units_reach_every_child_of_the_parent) {
  walk_context ctx;
  ctx.opts.units = "Gi";
  const check_result result = memory_virtual()->run_check(ctx, render_options());
  EXPECT_NE(result.stdout_text.find("Total: 8.00 GiB"), std::string::npos) << result.stdout_text;
  // The percentage is not a byte value, so it keeps its own unit.
  EXPECT_NE(result.stdout_text.find("Memory usage was 50.00 %"), std::string::npos) << result.stdout_text;
}

TEST(ncpa_check_node, include_limits_which_children_take_part_in_the_check) {
  auto swap = std::make_shared<runnable_parent_node>("swap", "percent", "%");
  swap->set_custom_output("Swap usage was");
  swap->set_include({"total", "used", "free", "percent"});
  swap->add(leaf("used", values_type{value::from_int(100)}, "B"));
  swap->add(leaf("swapped_in", values_type{value::from_int(7)}, "B"));
  swap->add(leaf("total", values_type{value::from_int(1000)}, "B"));
  swap->add(leaf("percent", values_type{value::from_double(10)}, "%"));
  swap->add(leaf("free", values_type{value::from_int(900)}, "B"));

  const check_result result = swap->run_check(walk_context(), render_options());
  EXPECT_EQ(result.stdout_text.find("Swapped_in"), std::string::npos) << result.stdout_text;
  // And, as in NCPA, a percentage primary that did not opt in has its own
  // perfdata dropped: the line carries the three secondary labels only.
  EXPECT_EQ(result.stdout_text, "OK: Swap usage was 10.00 % (Used: 100 B, Total: 1000 B, Free: 900 B) | 'used'=100B;;; 'total'=1000B;;; 'free'=900B;;;");
}

TEST(ncpa_check_node, a_non_percentage_primary_keeps_its_perfdata_first) {
  auto nic = std::make_shared<runnable_parent_node>("eth0", "bytes_sent", "");
  nic->add(leaf("bytes_recv", values_type{value::from_double(100)}, "B"));
  nic->add(leaf("bytes_sent", values_type{value::from_double(200)}, "B"));

  walk_context ctx;
  ctx.opts.warning = "1000";
  const check_result result = nic->run_check(ctx, render_options());
  EXPECT_EQ(result.stdout_text, "OK: Bytes_sent was 200.00 B (Bytes_recv: 100.00 B) | 'bytes_sent'=200.00B;1000;; 'bytes_recv'=100.00B;;;");
}

// Swap on a host without any, where NCPA repeats the thresholds.
TEST(ncpa_check_node, a_percentage_of_nothing_repeats_the_thresholds) {
  auto swap = std::make_shared<runnable_parent_node>("swap", "percent", "%");
  swap->add(leaf("percent", values_type{value::from_double(0)}, "%"));
  swap->add(leaf("total", values_type{value::from_int(0)}, "B"));

  walk_context ctx;
  ctx.opts.warning = "80";
  EXPECT_EQ(swap->run_check(ctx, render_options()).stdout_text, "OK: Percent was 0.00 % (Total: 0 B) | 'total'=0B;80;;");
}

TEST(ncpa_check_node, a_runnable_parent_without_its_primary_child_is_unknown) {
  auto broken = std::make_shared<runnable_parent_node>("virtual", "percent", "%");
  broken->add(leaf("total", values_type{value::from_int(1)}, "B"));
  EXPECT_EQ(broken->run_check(walk_context(), render_options()).returncode, 3);
}

}  // namespace
