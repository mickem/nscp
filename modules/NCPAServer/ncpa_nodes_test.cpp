// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The built-in NCPA nodes as the agent's checks and facts answer them. The
// queries run against a stand-in that answers with what check_cpu,
// check_memory, check_pagefile, check_uptime, check_users and the rest print for the
// arguments the tree sends; the expected JSON shapes and check lines are those
// of a real NCPA 3.1.2 agent (tests/fixtures/ncpa-golden), with that host's
// numbers replaced by the ones below.

#include "ncpa_nodes.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/algorithm/string/join.hpp>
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
using ncpa::platform;
using ncpa::render_options;
using ncpa::walk_context;

const long long kGiB = 1073741824LL;

std::string bytes(const long long v) { return std::to_string(v) + "B"; }

// A check_process record as the server asks for it off Windows: pid, username,
// cpu_pct, memory_pct, virtual (pagefile on Windows), rss, uid, exe, and for a
// walk filename and command_line.
std::string process_record(const std::string &pid, const std::string &user, const std::string &name, const std::string &exe, const std::string &cmd,
                           const std::string &cpu = "0.00", const std::string &memory = "0.10", const std::string &vms = "2147483648B",
                           const std::string &rss = "1073741824B") {
  const std::string sep = "\x1f";
  return pid + sep + user + sep + cpu + sep + memory + sep + vms + sep + rss + sep + "0" + sep + name + sep + exe + sep + cmd;
}

// The same without the paths and command lines, which a check does not ask for.
std::string checked_process(const std::string &pid, const std::string &user, const std::string &name, const std::string &cpu, const std::string &memory,
                            const std::string &vms, const std::string &rss, const std::string &uid = "0") {
  const std::string sep = "\x1f";
  return pid + sep + user + sep + cpu + sep + memory + sep + vms + sep + rss + sep + uid + sep + name;
}

// The fields of a record, separated.
std::string record_of(const std::vector<std::string> &fields) { return boost::algorithm::join(fields, "\x1f"); }

ncpa::os_facts os_of(const std::string &family, const std::string &version, const std::string &arch) {
  ncpa::os_facts out;
  out.family = family;
  out.version = version;
  out.arch = arch;
  return out;
}

// What the checks print for the queries the tree sends. Out of order on
// purpose: check_cpu lists core_10 before core_2.
struct fake_agent {
  std::map<std::string, std::string> messages = {
      {"check_cpu", "core_0=3/1/2/97,core_10=10/5/5/90,core_2=40/30/10/60"},
      // type, size, used, free: the available row (MemAvailable), then the
      // physical one (MemFree), which counts the page cache as used.
      {"check_memory", "available|" + bytes(16 * kGiB) + "|" + bytes(4 * kGiB) + "|" + bytes(12 * kGiB) + ",physical|" + bytes(16 * kGiB) + "|" +
                           bytes(14 * kGiB) + "|" + bytes(2 * kGiB)},
      {"check_pagefile", bytes(4 * kGiB) + "|" + bytes(1 * kGiB) + "|" + bytes(3 * kGiB)},
      {"check_uptime", "1325s"},
      {"check_users", "2:alice,bob"},
      // drive, device, filesystem, size, used, user_free, inodes: /run is a
      // tmpfs, which NCPA leaves out.
      {"check_drivesize",
       "3:/\x1f/dev/sda1\x1f"
       "ext4\x1f"
       "8350298112B\x1f"
       "1150050304B\x1f"
       "6770000000B\x1f"
       "524288\x1f"
       "60000\x1f"
       "464288\x1e"
       "/run\x1ftmpfs\x1ftmpfs\x1f"
       "104857600B\x1f"
       "1048576B\x1f"
       "103809024B\x1f"
       "1000\x1f"
       "10\x1f"
       "990\x1e"
       "/boot/efi\x1f/dev/sda15\x1fvfat\x1f"
       "535805952B\x1f"
       "6291456B\x1f"
       "529514496B\x1f"
       "0\x1f"
       "0\x1f"
       "0"},
      // name; bytes sent and received, packets sent and received, errors in and
      // out, drops in and out since boot; the same per second; link status
      {"check_network", "2:" +
                            record_of({"eth0", "9000000", "500000", "7000", "3000", "5", "1", "9", "2",  //
                                       "61440", "2048", "40", "12", "3", "0", "4", "0", "up"}) +
                            "\x1e" + record_of({"lo", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "unknown"})},
      // name; bytes read and written, reads, writes, time reading, writing and
      // busy since boot; bytes and operations per second
      {"check_disk_io", "1:" + record_of({"sda", "4096000", "8192000", "100", "200", "30", "40", "50", "1024", "2048", "3", "4"})},
      {"check_swap_io", "409600|20480"},
      // name, active, sub state: a oneshot that exited counts as running.
      {"check_service",
       "4:cron\x1f"
       "active\x1frunning\x1e"
       "ssh\x1f"
       "active\x1frunning\x1e"
       "apt-daily\x1finactive\x1f"
       "dead\x1e"
       "e2scrub_reap\x1f"
       "active\x1f"
       "exited"},
      // See process_record().
      {"check_process", "2:" + process_record("110", "root", "sshd", "/usr/sbin/sshd", "/usr/sbin/sshd -D", "0.5", "0.21", "17179869184B", "536870912B") +
                            "\x1e" + process_record("46", "root", "systemd-journal", "/usr/lib/systemd/systemd-journald", "/usr/lib/systemd/systemd-journald")},
  };
  std::map<std::string, int> status;
  std::vector<ncpa::query> seen;
  ncpa::request_params params;
  // The messages above are what the checks print off Windows.
  platform os_platform = platform::posix;
  ncpa::os_facts os = os_of("linux", "6.18.44", "x86_64");
  ncpa::volume_map volumes;

  ncpa::tree_sources sources() {
    ncpa::tree_sources src;
    src.run = [this](const ncpa::query &q, std::string &message) {
      seen.push_back(q);
      message = messages[q.command];
      return status[q.command];
    };
    src.os = [this]() { return os; };
    src.volumes = [this]() { return volumes; };
    src.host_name = "vm";
    src.options.agent_version = "0.30.0";
    src.now = 1797751114.5;
    src.params = params;
    src.os_platform = os_platform;
    return src;
  }
};

// The same nodes answered by the Windows checks, which have other keywords.
fake_agent windows_agent() {
  fake_agent agent;
  agent.os_platform = platform::windows;
  // One row: Windows' free physical memory is what psutil calls available.
  agent.messages["check_memory"] = bytes(16 * kGiB) + "|" + bytes(4 * kGiB) + "|" + bytes(12 * kGiB);
  // drive, file system, size, used, free
  agent.messages["check_drivesize"] =
      "1:C:\\\x1f"
      "NTFS\x1f"
      "1000B\x1f"
      "600B\x1f"
      "400B";
  // As elsewhere, with Win32_NetworkAdapter's NetConnectionStatus for the link
  // status, and the connection.
  agent.messages["check_network"] = "2:" +
                                    record_of({"Intel(R) PRO/1000 MT Desktop Adapter", "9000000", "500000", "7000", "3000", "5", "1", "9", "2",  //
                                               "61440", "2048", "40", "12", "3", "0", "4", "0", "2", "Ethernet"}) +
                                    "\x1e" + record_of({"vEthernet", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "", ""});
  agent.messages.erase("check_disk_io");
  agent.messages.erase("check_swap_io");
  agent.messages["check_service"] =
      "2:Dnscache\x1frunning\x1e"
      "Spooler\x1fstopped";
  agent.messages["check_process"] =
      "1:110\x1fNT AUTHORITY\\SYSTEM\x1f"
      "1.50\x1f"
      "0.10\x1f"
      "2048B\x1f"
      "1024B\x1fnscp.exe\x1f"
      "C:\\nscp\\nscp.exe\x1f";
  return agent;
}

walk_context gi() {
  walk_context ctx;
  ctx.opts.units = "Gi";
  return ctx;
}

std::string walk(const node_ptr &node, const walk_context &ctx = walk_context()) { return json::serialize(node->walk(ctx)); }

// `text` as the Boost in use writes it: 1.5 is "1.5E0" up to Boost 1.92 and
// "1.5e+00" since. Everything else, the order of the keys included, is kept.
std::string golden(const char *text) { return json::serialize(json::parse(text)); }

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
  if (!ncpa::bind_check(path, ctx.opts, bound, error, agent.os_platform)) {
    check_result r;
    r.returncode = 3;
    r.stdout_text = error;
    return r;
  }
  int status = 0;
  ncpa::tree_sources src = agent.sources();
  src.path = path;
  const node_ptr section = ncpa::build_section(path.front(), src, &bound, status, error);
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

std::string expression(const std::string &range, const sh::spec &s, const double factor = 1.0, const std::string &suffix = std::string(),
                       const bool whole = false) {
  std::string out;
  if (!ncpa::range_expression(range, s, factor, out, suffix, whole)) return "<invalid>";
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
  // A size keyword reads a bare number as a percentage: the bytes say so.
  EXPECT_EQ(expression("8", sh::spec("used", sh::above), 1073741824.0, "B"), "used > 8589934592B");
  EXPECT_EQ(expression("1000:", sh::spec("user_free", sh::above), 1.0, "B"), "user_free < 1000B");
  EXPECT_EQ(expression("~:10", sh::spec("size", sh::above), 1.0, "B"), "size > 10B");
  // NCPA's float(warning) refuses a bound with a unit.
  EXPECT_EQ(expression("10%", sh::spec("used", sh::above), 1.0, "B"), "<invalid>");
  // A byte bound is a whole number of bytes.
  EXPECT_EQ(expression("0.0001", sh::spec("size", sh::above), 1073741824.0, "", true), "size > 107374");
  EXPECT_EQ(expression("@0.5:1.5", sh::spec("free", sh::above), 3.0, "B", true), "free >= 2B and free <= 5B");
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
      {{"memory", "virtual"}, "virtual", "type = 'available' and (used > 80%)"},
      {{"memory", "virtual", "percent"}, "virtual", "type = 'available' and (used > 80%)"},
      {{"memory", "swap"}, "swap", "used > 80%"},
      {{"system", "uptime"}, "uptime", "uptime > 80"},
      {{"user", "count"}, "user", "count > 80"},
  };
  for (const sample &s : samples) {
    ncpa::bound_check bound;
    std::string error;
    ASSERT_TRUE(ncpa::bind_check(s.path, thresholds("80", ""), bound, error, platform::posix)) << error;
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
  ASSERT_TRUE(ncpa::bind_check({"memory", "virtual", "total"}, opts, bound, error, platform::windows));
  EXPECT_EQ(bound.warning, "size > 8589934592");
  // used and free read a bare number as a percentage; size does not.
  ASSERT_TRUE(ncpa::bind_check({"memory", "virtual", "used"}, opts, bound, error, platform::windows));
  EXPECT_EQ(bound.warning, "used > 8589934592B");
  ASSERT_TRUE(ncpa::bind_check({"memory", "swap", "free"}, opts, bound, error));
  EXPECT_EQ(bound.warning, "free > 8589934592B");
  ASSERT_TRUE(ncpa::bind_check({"disk", "logical", "|", "total"}, opts, bound, error));
  EXPECT_EQ(bound.warning, "size > 8589934592B");
  opts.unit = "B";
  ASSERT_TRUE(ncpa::bind_check({"memory", "virtual", "total"}, opts, bound, error, platform::windows));
  EXPECT_EQ(bound.warning, "size > 8");
  // check_network's byte rates are plain numbers.
  opts.unit.clear();
  opts.units = "k";
  ASSERT_TRUE(ncpa::bind_check({"interface", "eth0", "bytes_sent"}, opts, bound, error, ncpa::platform::posix));
  EXPECT_EQ(bound.warning, "sent_total > 8000");
  opts.delta = true;
  ASSERT_TRUE(ncpa::bind_check({"interface", "eth0", "bytes_sent"}, opts, bound, error, ncpa::platform::posix));
  EXPECT_EQ(bound.warning, "sent > 8000");
}

// memory/virtual reads one check_memory row on Windows and two elsewhere,
// where only the row a node reads may decide its status: `free` is MemFree
// (the physical row), everything else is measured against MemAvailable.
TEST(ncpa_thresholds, virtual_memory_is_judged_on_the_row_it_reads) {
  struct sample {
    std::vector<std::string> path;
    platform os;
    const char *warning;
  } samples[] = {
      {{"memory", "virtual"}, platform::windows, "used > 80%"},
      {{"memory", "virtual", "percent"}, platform::windows, "used > 80%"},
      {{"memory", "virtual", "free"}, platform::windows, "free > 80B"},
      {{"memory", "virtual"}, platform::posix, "type = 'available' and (used > 80%)"},
      {{"memory", "virtual", "percent"}, platform::posix, "type = 'available' and (used > 80%)"},
      {{"memory", "virtual", "used"}, platform::posix, "type = 'available' and (used > 80B)"},
      {{"memory", "virtual", "available"}, platform::posix, "type = 'available' and (free > 80B)"},
      {{"memory", "virtual", "total"}, platform::posix, "type = 'available' and (size > 80)"},
      {{"memory", "virtual", "free"}, platform::posix, "type = 'physical' and (free > 80B)"},
  };
  for (const sample &s : samples) {
    ncpa::request_options opts = thresholds("80", "");
    opts.unit = "B";
    ncpa::bound_check bound;
    std::string error;
    ASSERT_TRUE(ncpa::bind_check(s.path, opts, bound, error, s.os)) << error;
    EXPECT_EQ(bound.source, "virtual");
    EXPECT_EQ(bound.warning, s.warning) << boost::algorithm::join(s.path, "/");
    // A threshold not given stays "none", which the check reads as no threshold.
    EXPECT_EQ(bound.critical, "none");
  }
  // A range keeps its own grouping inside the row's.
  ncpa::bound_check bound;
  std::string error;
  ASSERT_TRUE(ncpa::bind_check({"memory", "virtual"}, thresholds("", "10:20"), bound, error, platform::posix));
  EXPECT_EQ(bound.critical, "type = 'available' and (used < 10% or used > 20%)");
  // swap has one row on every platform.
  ASSERT_TRUE(ncpa::bind_check({"memory", "swap"}, thresholds("80", ""), bound, error, platform::posix));
  EXPECT_EQ(bound.warning, "used > 80%");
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
  EXPECT_EQ(ncpa::source_query("virtual", nullptr, "", platform::posix).arguments,
            (std::list<std::string>{"type=available", "type=physical", "warning=none", "critical=none", "top-syntax=%(list)",
                                    "detail-syntax=%(type)|%(size)|%(used)|%(free)", "list-separator=,", "byte-unit=B", "decimals=0"}));
  EXPECT_EQ(ncpa::source_query("virtual", nullptr, "", platform::windows).arguments,
            (std::list<std::string>{"type=physical", "warning=none", "critical=none", "top-syntax=%(list)", "detail-syntax=%(size)|%(used)|%(free)",
                                    "list-separator=,", "byte-unit=B", "decimals=0"}));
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
      golden(
          R"({"cpu":{"count":[[3],"cores"],"idle":[[9.7E1,6E1,9E1],"%"],"percent":[[3E0,4E1,1E1],"%"],"system":[[2E0,1E1,5E0],"%"],"user":[[1E0,3E1,5E0],"%"]}})"));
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
  EXPECT_EQ(
      walk(memory, gi()),
      golden(
          R"({"memory":{"virtual":{"available":[1.2E1,"GiB"],"total":[1.6E1,"GiB"],"percent":[2.5E1,"%"],"free":[2E0,"GiB"],"used":[4E0,"GiB"]},)"
          R"("swap":{"used":[1E0,"GiB"],"swapped_out":[0E0,"GiB"],"swapped_in":[0E0,"GiB"],"total":[4E0,"GiB"],"percent":[2.5E1,"%"],"free":[3E0,"GiB"]}}})"));
  // Without units the values are whole bytes.
  EXPECT_EQ(walk(at(memory, {"virtual", "total"})), R"({"total":[17179869184,"B"]})");
  // Off Windows both rows are asked for in one query.
  ASSERT_FALSE(agent.seen.empty());
  EXPECT_EQ(agent.seen[0].arguments.front(), "type=available");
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
            "OK: Memory usage was 25.00 % (Available: 12.00 GiB, Total: 16.00 GiB, Free: 2.00 GiB, Used: 4.00 GiB) | "
            "'available'=12.00GiB;;; 'total'=16.00GiB;;; 'percent'=25.00%;80;90; 'free'=2.00GiB;;; 'used'=4.00GiB;;;");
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
  EXPECT_TRUE(ncpa::parse_memory("virtual", "available|100B|40B|60B,physical|100B|90B|10B", out));
  // Both rows are needed, and each has a type and three whole numbers.
  EXPECT_FALSE(ncpa::parse_memory("virtual", "available|100B|40B|60B", out));
  EXPECT_FALSE(ncpa::parse_memory("virtual", "available|100B|40B|60B,cached|100B|50B|50B", out));
  EXPECT_FALSE(ncpa::parse_memory("virtual", "available|100B|40B|60B,physical|100B|90B", out));
  EXPECT_FALSE(ncpa::parse_memory("virtual", "available|100B|40B|60B,physical|100B|9.5B|10B", out));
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
  agent.os.name = "Ubuntu 24.04.1 LTS";
  agent.os.kernel_build = "#1 SMP PREEMPT_DYNAMIC";
  agent.os.zone_standard = "CET";
  agent.os.zone_daylight = "CEST";
  agent.os.release = {{"name", "Ubuntu"}, {"id", "ubuntu"}, {"version_codename", "noble"}};
  // golden system.json, and os_release as NCPA 3.5 adds it at the end.
  EXPECT_EQ(walk(ncpa::build_section("system", agent.sources(), nullptr, status, error)),
            golden(R"({"system":{"node":"vm","machine":"x86_64","uptime":[1.325E3,"s"],"version":"#1 SMP PREEMPT_DYNAMIC","time":1.7977511145E9,)"
                   R"("release":"6.18.44","timezone":["CET","CEST"],"agent_version":"0.30.0","system":"Linux","processor":"x86_64",)"
                   R"("os_release":{"name":"Ubuntu","id":"ubuntu","version_codename":"noble"}}})"));
  EXPECT_EQ(check(agent, {"system", "os_release", "id"}, walk_context()).stdout_text, "OK: Id was ubuntu | 'id'=ubuntu;;;");

  // tzname has two names in a zone without daylight time too.
  agent.os.zone_standard = "UTC";
  agent.os.zone_daylight = "";
  const json::object utc = json::parse(walk(ncpa::build_section("system", agent.sources(), nullptr, status, error))).at("system").as_object();
  EXPECT_EQ(json::serialize(utc.at("timezone")), R"(["UTC","UTC"])");

  // No os-release file on a Mac, whatever the fact says.
  agent.os.family = "darwin";
  const json::object mac = json::parse(walk(ncpa::build_section("system", agent.sources(), nullptr, status, error))).at("system").as_object();
  EXPECT_FALSE(mac.contains("os_release"));
  EXPECT_EQ(mac.at("version").as_string(), "#1 SMP PREEMPT_DYNAMIC");
}

TEST(ncpa_system, windows_release_is_pythons_name_for_the_product) {
  const auto release = [](const std::string &name, const std::string &version) -> std::string {
    fake_agent agent;
    agent.os = os_of("windows", version, "x86_64");
    agent.os.name = name;
    int status = 0;
    std::string error;
    const json::object system = json::parse(walk(ncpa::build_section("system", agent.sources(), nullptr, status, error))).at("system").as_object();
    return system.contains("release") ? std::string(system.at("release").as_string().c_str()) : "(none)";
  };
  EXPECT_EQ(release("Windows Server 2025", "10.0.26100"), "2025Server");
  EXPECT_EQ(release("Windows Server 2022", "10.0.20348"), "2022Server");
  EXPECT_EQ(release("Windows Server 2016", "10.0.14393"), "2016Server");
  EXPECT_EQ(release("Windows Server 2012 R2", "6.3.9600"), "2012ServerR2");
  EXPECT_EQ(release("Windows 11", "10.0.26100"), "11");
  EXPECT_EQ(release("Windows 10", "10.0.19045"), "10");
  EXPECT_EQ(release("Windows XP", "5.1.2600"), "XP");
  EXPECT_EQ(release("Windows", "4.0.1381"), "(none)");
  EXPECT_EQ(release("Windows", "unknown"), "(none)");
}

TEST(ncpa_system, windows_reports_its_build_as_the_version) {
  fake_agent agent;
  agent.os = os_of("windows", "10.0.20348", "x86_64");
  int status = 0;
  std::string error;
  const json::object system = json::parse(walk(ncpa::build_section("system", agent.sources(), nullptr, status, error))).at("system").as_object();
  EXPECT_EQ(system.at("version").as_string(), "10.0.20348");
  EXPECT_EQ(system.at("release").as_string(), "10");
  EXPECT_FALSE(system.contains("os_release"));
  EXPECT_EQ(system.at("system").as_string(), "Windows");
  // platform.machine() on Windows.
  EXPECT_EQ(system.at("machine").as_string(), "AMD64");
}

TEST(ncpa_system, machine_is_spelled_as_each_platform_spells_it) {
  const auto machine = [](const std::string &family, const std::string &arch) {
    fake_agent agent;
    agent.os = os_of(family, "1", arch);
    int status = 0;
    std::string error;
    return json::parse(walk(ncpa::build_section("system", agent.sources(), nullptr, status, error))).at("system").at("machine").as_string();
  };
  EXPECT_EQ(machine("windows", "x86_64"), "AMD64");
  EXPECT_EQ(machine("windows", "arm64"), "ARM64");
  EXPECT_EQ(machine("windows", "x86"), "x86");
  EXPECT_EQ(machine("linux", "x86_64"), "x86_64");
  EXPECT_EQ(machine("linux", "arm64"), "aarch64");
  EXPECT_EQ(machine("darwin", "arm64"), "arm64");
}

TEST(ncpa_system, processor_is_what_python_answers) {
  const auto processor = [](const std::string &family, const std::string &arch, const std::string &identifier) {
    fake_agent agent;
    agent.os = os_of(family, "1", arch);
    agent.os.processor = identifier;
    int status = 0;
    std::string error;
    return json::parse(walk(ncpa::build_section("system", agent.sources(), nullptr, status, error))).at("system").at("processor").as_string();
  };
  const std::string intel = "Intel64 Family 15 Model 107 Stepping 1, GenuineIntel";
  EXPECT_EQ(processor("windows", "x86_64", intel), intel);
  EXPECT_EQ(processor("windows", "x86_64", ""), "AMD64");
  EXPECT_EQ(processor("linux", "x86_64", ""), "x86_64");
  EXPECT_EQ(processor("linux", "arm64", ""), "aarch64");
  EXPECT_EQ(processor("darwin", "arm64", ""), "arm");
  EXPECT_EQ(processor("darwin", "x86_64", ""), "i386");
}

TEST(ncpa_system, without_os_facts_only_what_the_agent_knows_is_reported) {
  fake_agent agent;
  agent.os = ncpa::os_facts();
  int status = 0;
  std::string error;
  EXPECT_EQ(walk(ncpa::build_section("system", agent.sources(), nullptr, status, error)),
            golden(R"({"system":{"node":"vm","uptime":[1.325E3,"s"],"time":1.7977511145E9,"agent_version":"0.30.0"}})"));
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
  EXPECT_EQ(walk(ncpa::build_section("user", agent.sources(), nullptr, status, error)),
            R"({"user":{"count":[0,"users"],"list":[[],"users"],"countlist":[0,"[] users"]}})");
  agent.messages["check_users"] = "2:alice,bob";
  EXPECT_EQ(walk(ncpa::build_section("user", agent.sources(), nullptr, status, error)),
            R"({"user":{"count":[2,"users"],"list":[["alice","bob"],"users"],"countlist":[2,"[alice,bob] users"]}})");
  walk_context ctx;
  ctx.opts = thresholds("5", "10");
  // golden user-count-check.json: "OK: Count was 0 users | 'count'=0;5;10;"
  EXPECT_EQ(check(agent, {"user", "count"}, ctx).stdout_text, "OK: Count was 2 users | 'count'=2;5;10;");
  EXPECT_EQ(check(agent, {"user", "countlist"}, ctx).stdout_text, "OK: Countlist was 2 [alice,bob] users | 'countlist'=2;5;10;");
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
  add("kernel_build", "#45-Ubuntu SMP");
  const auto nested = [os](const std::string &object, const std::vector<std::pair<std::string, std::string>> &values) {
    PB::Facts::Field *f = os->add_fields();
    f->set_key(object);
    for (const auto &v : values) {
      PB::Facts::Field *inner = f->mutable_value()->mutable_object_value()->add_fields();
      inner->set_key(v.first);
      inner->mutable_value()->set_string_value(v.second);
    }
  };
  nested("timezone", {{"daylight", "CEST"}, {"name", "Europe/Stockholm"}, {"standard", "CET"}});
  nested("release", {{"id", "ubuntu"}, {"name", "Ubuntu"}, {"version_codename", "noble"}});
  const ncpa::os_facts facts = ncpa::parse_os_facts(message.SerializeAsString());
  EXPECT_EQ(facts.name, "Ubuntu 24.04.1 LTS");
  EXPECT_EQ(facts.kernel_build, "#45-Ubuntu SMP");
  EXPECT_EQ(facts.zone_standard, "CET");
  EXPECT_EQ(facts.zone_daylight, "CEST");
  const std::vector<std::pair<std::string, std::string>> release = {{"name", "Ubuntu"}, {"id", "ubuntu"}, {"version_codename", "noble"}};
  EXPECT_EQ(facts.release, release);
  EXPECT_EQ(facts.family, "linux");
  EXPECT_EQ(facts.version, "6.8.0-45-generic");
  EXPECT_EQ(facts.arch, "x86_64");
  // A core without facts, or with the set off.
  EXPECT_TRUE(ncpa::parse_os_facts("").family.empty());
  EXPECT_TRUE(ncpa::parse_os_facts(PB::Facts::FactsResponseMessage().SerializeAsString()).family.empty());
}

TEST(ncpa_root, holds_the_built_in_nodes) {
  fake_agent agent;
  const node_ptr root = ncpa::build_root(agent.sources());
  const json::object body = json::parse(walk(root)).at("root").as_object();
  EXPECT_TRUE(body.contains("cpu"));
  EXPECT_TRUE(body.contains("memory"));
  EXPECT_TRUE(body.contains("system"));
  EXPECT_TRUE(body.contains("user"));
  EXPECT_TRUE(body.contains("disk"));
  EXPECT_TRUE(body.contains("interface"));
  EXPECT_TRUE(body.contains("services"));
  EXPECT_TRUE(body.contains("processes"));
  // golden root-check.json
  EXPECT_EQ(root->run_check(walk_context(), render_options()).stdout_text, "UNKNOWN: Unable to run check on node without check method. Requested 'root' node.");
  int status = 0;
  std::string error;
  EXPECT_EQ(ncpa::build_section("nosuchnode", agent.sources(), nullptr, status, error), nullptr);
}

// --------------------------------------------------------------------------
// disk, interface, services, processes: the nodes the Nagios XI NCPA wizard
// reads, and the checks it generates. NCPA 3.1.2 has no recording of these in
// tests/fixtures/ncpa-golden; the shapes and lines follow its source
// (agent/listener/psapi.py, services.py, processes.py).
// --------------------------------------------------------------------------

namespace {
std::string arg(const ncpa::query &q, const std::string &prefix) {
  for (const std::string &a : q.arguments) {
    if (a.compare(0, prefix.size(), prefix) == 0) return a.substr(prefix.size());
  }
  return "<none>";
}
}  // namespace

TEST(ncpa_disk, names_follow_ncpa) {
  EXPECT_EQ(ncpa::disk_name("/"), "|");
  EXPECT_EQ(ncpa::disk_name("/var/lib"), "|var|lib");
  EXPECT_EQ(ncpa::disk_name("C:\\"), "C:|");
  EXPECT_EQ(ncpa::disk_name("//srv//data/"), "|srv|data|");
  EXPECT_TRUE(ncpa::excluded_filesystem("tmpfs"));
  EXPECT_TRUE(ncpa::excluded_filesystem("fuse.lxcfs"));
  EXPECT_FALSE(ncpa::excluded_filesystem("ext4"));
  EXPECT_FALSE(ncpa::excluded_filesystem(""));
}

TEST(ncpa_disk, walks_like_the_real_agent) {
  fake_agent agent;
  int status = 0;
  std::string error;
  const node_ptr disk = ncpa::build_section("disk", agent.sources(), nullptr, status, error);
  EXPECT_EQ(error, "");
  const json::object body = json::parse(walk(disk)).at("disk").as_object();
  // The wizard reads disk.logical; tmpfs is left out.
  const json::object logical = body.at("logical").as_object();
  ASSERT_EQ(logical.size(), 2u);
  EXPECT_TRUE(body.contains("mount"));
  EXPECT_TRUE(body.contains("physical"));
  EXPECT_EQ(walk(at(disk, {"logical", "|"})),
            golden(R"({"|":{"used_percent":[1.38E1,"%"],"used":[1150050304,"B"],"inodes_used":[60000,"inodes"],"free":[6770000000,"B"],)"
                   R"("device_name":["/dev/sda1"],"inodes_free":[464288,"inodes"],"inodes":[524288,"inodes"],"fstype":"ext4","total":[8350298112,"B"],)"
                   R"("inodes_used_percent":[12,"%"]}})"));
  EXPECT_TRUE(logical.contains("|boot|efi"));
  // The list query asks check_drivesize for every mount, in bytes, less the
  // types NCPA leaves out, which check_drivesize then never looks into.
  const ncpa::query &q = last_query(agent);
  EXPECT_EQ(q.command, "check_drivesize");
  EXPECT_EQ(arg(q, "drive="), "all-mounts");
  std::vector<std::string> types;
  for (const std::string &a : q.arguments) {
    if (a.rfind("exclude-type=", 0) == 0) types.push_back(a.substr(13));
  }
  EXPECT_EQ(types, ncpa::excluded_filesystems());
  EXPECT_NE(std::find(types.begin(), types.end(), "autofs"), types.end());
  // check_drivesize's own default, kept: an empty DVD drive is not a disk.
  EXPECT_EQ(arg(q, "filter="), "mounted = 1");
  EXPECT_EQ(arg(q, "byte-unit="), "B");
}

TEST(ncpa_disk, the_facts_add_the_options_and_the_limits) {
  fake_agent agent;
  ncpa::volume_facts root;
  root.type = "fixed";
  root.options = "rw,relatime";
  root.max_file_length = 255;
  root.max_path_length = 4096;
  agent.volumes["/"] = root;
  int status = 0;
  std::string error;
  const node_ptr disk = ncpa::build_section("disk", agent.sources(), nullptr, status, error);
  // Where NCPA has them in its order.
  EXPECT_EQ(walk(at(disk, {"logical", "|"})),
            golden(R"({"|":{"used_percent":[1.38E1,"%"],"used":[1150050304,"B"],"max_file_length":255,"inodes_used":[60000,"inodes"],)"
                   R"("free":[6770000000,"B"],"device_name":["/dev/sda1"],"inodes_free":[464288,"inodes"],"inodes":[524288,"inodes"],"fstype":"ext4",)"
                   R"("total":[8350298112,"B"],"max_path_length":4096,"opts":"rw,relatime","inodes_used_percent":[12,"%"]}})"));
  // A mount the facts do not list goes without.
  EXPECT_EQ(walk(at(disk, {"logical", "|boot|efi"})).find("opts"), std::string::npos);
}

TEST(ncpa_disk, windows_options_are_spelled_as_psutil_spells_them) {
  const auto opts = [](const std::string &drive, const std::string &type, const std::string &options, const platform os) {
    std::vector<ncpa::disk_row> rows(1);
    rows[0].drive = drive;
    ncpa::volume_facts v;
    v.type = type;
    v.options = options;
    ncpa::add_volume_facts(rows, {{drive, v}}, os);
    return rows[0].opts;
  };
  EXPECT_EQ(opts("C:\\", "fixed", "rw", platform::windows), "rw,fixed");
  EXPECT_EQ(opts("D:\\", "cdrom", "ro", platform::windows), "ro,readonly,cdrom");
  EXPECT_EQ(opts("E:\\", "fixed", "ro,compressed", platform::windows), "ro,compressed,readonly,fixed");
  // Mounted in a folder; and a network drive, whose options are not read.
  EXPECT_EQ(opts("C:\\data\\", "fixed", "rw", platform::windows), "rw");
  EXPECT_EQ(opts("Z:\\", "remote", "", platform::windows), "");
  EXPECT_EQ(opts("/mnt", "fixed", "ro", platform::posix), "ro");
}

TEST(ncpa_disk, reads_the_volume_facts) {
  PB::Facts::FactsResponseMessage message;
  PB::Facts::List *list = message.add_payload()->mutable_facts()->mutable_list_value();
  const auto text = [](PB::Facts::Object *o, const std::string &key, const std::string &v) {
    PB::Facts::Field *f = o->add_fields();
    f->set_key(key);
    f->mutable_value()->set_string_value(v);
  };
  PB::Facts::Object *root = list->add_values()->mutable_object_value();
  text(root, "id", "/");
  text(root, "type", "fixed");
  text(root, "options", "rw,relatime");
  PB::Facts::Field *file = root->add_fields();
  file->set_key("max_file_length");
  file->mutable_value()->set_int_value(255);
  PB::Facts::Field *path = root->add_fields();
  path->set_key("max_path_length");
  path->mutable_value()->set_uint_value(4096);
  text(list->add_values()->mutable_object_value(), "type", "a record without an id");
  list->add_values()->set_string_value("not a record");

  const ncpa::volume_map volumes = ncpa::parse_volume_facts(message.SerializeAsString());
  ASSERT_EQ(volumes.size(), 1u);
  const ncpa::volume_facts &v = volumes.at("/");
  EXPECT_EQ(v.type, "fixed");
  EXPECT_EQ(v.options, "rw,relatime");
  EXPECT_EQ(v.max_file_length, 255);
  EXPECT_EQ(v.max_path_length, 4096);
  // A core without facts, or with the set off.
  EXPECT_TRUE(ncpa::parse_volume_facts("").empty());
  EXPECT_TRUE(ncpa::parse_volume_facts("junk").empty());
  EXPECT_TRUE(ncpa::parse_volume_facts(PB::Facts::FactsResponseMessage().SerializeAsString()).empty());
}

TEST(ncpa_disk, a_mount_without_a_device_has_an_empty_device_name) {
  fake_agent agent;
  agent.messages["check_drivesize"] =
      "1:/sys/fs/cgroup\x1f"
      "none\x1f"
      "cgroup2\x1f"
      "0B\x1f"
      "0B\x1f"
      "0B\x1f"
      "0\x1f"
      "0\x1f"
      "0";
  int status = 0;
  std::string error;
  const node_ptr disk = ncpa::build_section("disk", agent.sources(), nullptr, status, error);
  EXPECT_NE(walk(at(disk, {"logical", "|sys|fs|cgroup"})).find(R"("device_name":[""])"), std::string::npos);
}

TEST(ncpa_disk, inode_counts_that_make_no_sense_are_left_out) {
  fake_agent agent;
  agent.messages["check_drivesize"] =
      "1:/mnt/c\x1f"
      "C:\\\x1f"
      "9p\x1f"
      "1000B\x1f"
      "600B\x1f"
      "400B\x1f"
      "999\x1f-999001\x1f"
      "1000000";
  int status = 0;
  std::string error;
  const node_ptr disk = ncpa::build_section("disk", agent.sources(), nullptr, status, error);
  EXPECT_EQ(walk(at(disk, {"logical", "|mnt|c"})),
            golden(R"({"|mnt|c":{"used_percent":[6E1,"%"],"used":[600,"B"],"free":[400,"B"],"device_name":["C:\\"],"fstype":"9p","total":[1000,"B"]}})"));
  // A size that is not a number is not a disk this can read: it is left out,
  // and the others are listed.
  agent.messages["check_drivesize"] =
      "2:/\x1f/dev/sda\x1f"
      "ext4\x1f"
      "big\x1f"
      "1B\x1f"
      "1B\x1f"
      "1\x1f"
      "1\x1f"
      "1\x1e"
      "/home\x1f/dev/sdb\x1f"
      "ext4\x1f"
      "2B\x1f"
      "1B\x1f"
      "1B\x1f"
      "1\x1f"
      "1\x1f"
      "1";
  error.clear();
  const node_ptr two = ncpa::build_section("disk", agent.sources(), nullptr, status, error);
  EXPECT_EQ(error, "");
  EXPECT_EQ(walk(at(two, {"logical"})).find("\"|\":"), std::string::npos);
  EXPECT_NE(walk(at(two, {"logical"})).find("\"|home\":"), std::string::npos);
}

TEST(ncpa_disk, checks_like_the_real_agent) {
  fake_agent agent;
  walk_context ctx = gi();
  ctx.opts.warning = "70";
  ctx.opts.critical = "90";
  // The wizard's -M 'disk/logical/|' -w 70 -c 90.
  const check_result r = check(agent, {"disk", "logical", "|"}, ctx);
  EXPECT_EQ(r.returncode, 0);
  EXPECT_EQ(r.stdout_text,
            "OK: Used disk space was 13.80 % (Used: 1.07 GiB, Free: 6.31 GiB, Total: 7.78 GiB) | 'used'=1.07GiB;;; 'free'=6.31GiB;;; 'total'=7.78GiB;;;");
  // Listed first, then judged by check_drivesize on that drive alone.
  ASSERT_EQ(agent.seen.size(), 2u);
  EXPECT_EQ(arg(agent.seen[1], "filter="), "mounted = 1 and drive = '/'");
  EXPECT_EQ(arg(agent.seen[1], "warning="), "used > 70%");
  EXPECT_EQ(arg(agent.seen[1], "critical="), "used > 90%");
}

TEST(ncpa_disk, the_checks_status_is_the_answer) {
  fake_agent agent;
  agent.status["check_drivesize"] = 2;
  walk_context ctx = gi();
  ctx.opts.critical = "10";
  EXPECT_EQ(check(agent, {"disk", "logical", "|"}, ctx).returncode, 2);
}

TEST(ncpa_disk, a_byte_threshold_is_scaled_to_bytes) {
  fake_agent agent;
  walk_context ctx = gi();
  ctx.opts.warning = "5";
  check(agent, {"disk", "logical", "|", "free"}, ctx);
  EXPECT_EQ(arg(agent.seen.back(), "warning="), "user_free > 5368709120B");
}

TEST(ncpa_disk, a_disk_that_is_not_there_is_a_missing_node) {
  fake_agent agent;
  ncpa::bound_check bound;
  std::string error;
  ASSERT_TRUE(ncpa::bind_check({"disk", "logical", "|nosuch"}, thresholds("70", "90"), bound, error));
  int status = 0;
  const node_ptr disk = ncpa::build_section("disk", agent.sources(), &bound, status, error);
  std::string failed;
  std::vector<std::string> seen;
  EXPECT_FALSE(ncpa::resolve(disk, {"logical", "|nosuch"}, failed, &seen));
  EXPECT_EQ(failed, "|nosuch");
  // What NCPA 3.5's hint is taken from: the mounts, the root file system
  // among them, whose name the failed one holds.
  ASSERT_GE(seen.size(), 3u);
  EXPECT_EQ(seen[0], "logical");
  EXPECT_NE(std::find(seen.begin(), seen.end(), "|"), seen.end());
  // Only the list ran: nothing was judged.
  EXPECT_EQ(agent.seen.size(), 1u);
  // tmpfs is not a disk to NCPA, so not one to check either.
  ASSERT_TRUE(ncpa::bind_check({"disk", "logical", "|run"}, thresholds("70", "90"), bound, error));
  EXPECT_FALSE(ncpa::resolve(ncpa::build_section("disk", agent.sources(), &bound, status, error), {"logical", "|run"}, failed));
}

TEST(ncpa_disk, an_answer_that_is_not_the_list_is_passed_on) {
  fake_agent agent;
  agent.messages["check_drivesize"] = "check_drivesize is not available: load the module that provides it";
  agent.status["check_drivesize"] = 3;
  walk_context ctx = gi();
  ctx.opts.warning = "70";
  const check_result r = check(agent, {"disk", "logical", "|"}, ctx);
  EXPECT_EQ(r.returncode, 3);
  EXPECT_EQ(r.stdout_text, "UNKNOWN: check_drivesize is not available: load the module that provides it");
}

// --------------------------------------------------------------------------
// disk/physical and memory/swap/swapped_*: counters since boot
// --------------------------------------------------------------------------

namespace {
std::vector<std::string> commands(const fake_agent &agent) {
  std::vector<std::string> out;
  for (const ncpa::query &q : agent.seen) out.push_back(q.command);
  return out;
}
node_ptr walk_section(fake_agent &agent, const std::vector<std::string> &path) {
  ncpa::tree_sources src = agent.sources();
  src.path = path;
  int status = 0;
  std::string error;
  return ncpa::build_section(path.front(), src, nullptr, status, error);
}
}  // namespace

TEST(ncpa_physical, walks_like_the_real_agent) {
  fake_agent agent;
  // NCPA's order and units; busy_time last, which only Linux has.
  EXPECT_EQ(walk(at(walk_section(agent, {"disk", "physical"}), {"physical"})),
            R"({"physical":{"sda":{"read_time":[30,"ms"],"read_bytes":[4096000,"B"],"write_count":[200,"c"],"write_time":[40,"ms"],)"
            R"("write_bytes":[8192000,"B"],"read_count":[100,"c"],"busy_time":[50,"ms"]}}})");
  // The volumes are not asked for.
  EXPECT_EQ(commands(agent), std::vector<std::string>{"check_disk_io"});
  EXPECT_EQ(arg(last_query(agent), "filter="), "name != '_Total'");
}

TEST(ncpa_physical, a_platform_without_the_busy_time_leaves_it_out) {
  fake_agent agent;
  agent.messages["check_disk_io"] = "1:" + record_of({"disk0", "1", "2", "3", "4", "5", "6", "unknown", "7", "8", "9", "10"});
  EXPECT_EQ(walk(at(walk_section(agent, {"disk", "physical"}), {"physical"})),
            R"({"physical":{"disk0":{"read_time":[5,"ms"],"read_bytes":[1,"B"],"write_count":[4,"c"],"write_time":[6,"ms"],)"
            R"("write_bytes":[2,"B"],"read_count":[3,"c"]}}})");
}

// check_disk_io gives operations with decimals; NCPA's node is a count.
TEST(ncpa_physical, a_rate_with_decimals_is_shown_as_a_whole_number) {
  fake_agent agent;
  agent.messages["check_disk_io"] = "1:" + record_of({"sda", "1", "2", "3", "4", "5", "6", "7", "8", "9", "0.8", "3.4"});
  walk_context ctx;
  ctx.opts.delta = true;
  EXPECT_EQ(check(agent, {"disk", "physical", "sda", "read_count"}, ctx).stdout_text, "OK: Read_count was 1 c/s | 'read_count'=1c/s;;;");
  EXPECT_EQ(check(agent, {"disk", "physical", "sda", "write_count"}, ctx).stdout_text, "OK: Write_count was 3 c/s | 'write_count'=3c/s;;;");
}

TEST(ncpa_physical, a_walk_of_the_disks_has_both_and_one_of_the_volumes_only_them) {
  fake_agent agent;
  const std::string both = walk(walk_section(agent, {"disk"}));
  EXPECT_NE(both.find("\"used_percent\""), std::string::npos) << both;
  EXPECT_NE(both.find("\"read_bytes\""), std::string::npos) << both;
  agent.seen.clear();
  walk_section(agent, {"disk", "logical", "|"});
  EXPECT_EQ(commands(agent), std::vector<std::string>{"check_drivesize"});
  // The I/O check not answering costs the volumes nothing.
  agent.messages["check_disk_io"] = "The disk collector is not running";
  const std::string rest = walk(walk_section(agent, {"disk"}));
  EXPECT_NE(rest.find("\"used_percent\""), std::string::npos) << rest;
  EXPECT_NE(rest.find("\"physical\":{}"), std::string::npos) << rest;
  // Nor the volumes not being listed the disks.
  fake_agent no_volumes;
  no_volumes.messages["check_drivesize"] = "check_drivesize is not available";
  const std::string disks = walk(walk_section(no_volumes, {"disk"}));
  EXPECT_NE(disks.find("\"logical\":{}"), std::string::npos) << disks;
  EXPECT_NE(disks.find("\"read_bytes\""), std::string::npos) << disks;
}

TEST(ncpa_physical, a_check_is_judged_by_check_disk_io) {
  fake_agent agent;
  agent.status["check_disk_io"] = 1;
  walk_context ctx;
  ctx.opts.warning = "4";
  ctx.opts.units = "M";
  check_result r = check(agent, {"disk", "physical", "sda", "read_bytes"}, ctx);
  EXPECT_EQ(r.returncode, 1);
  EXPECT_EQ(r.stdout_text, "WARNING: Read_bytes was 4.10 MB | 'read_bytes'=4.10MB;4;;");
  EXPECT_EQ(arg(last_query(agent), "warning="), "read_bytes_total > 4000000");
  EXPECT_EQ(arg(last_query(agent), "filter="), "name != '_Total' and name = 'sda'");
  EXPECT_EQ(commands(agent), (std::vector<std::string>{"check_disk_io", "check_disk_io"}));

  // With delta, on the rate.
  ctx.opts.delta = true;
  ctx.opts.units.clear();
  r = check(agent, {"disk", "physical", "sda", "write_count"}, ctx);
  EXPECT_EQ(arg(last_query(agent), "warning="), "writes_per_sec > 4");
  EXPECT_EQ(r.stdout_text, "WARNING: Write_count was 4 c/s | 'write_count'=4c/s;4;;");
  // Nothing measures the rate of the time.
  r = check(agent, {"disk", "physical", "sda", "read_time"}, ctx);
  EXPECT_EQ(r.returncode, 3);
  EXPECT_NE(r.stdout_text.find("delta"), std::string::npos) << r.stdout_text;
  ctx.opts.delta = false;
  check(agent, {"disk", "physical", "sda", "read_time"}, ctx);
  EXPECT_EQ(arg(last_query(agent), "warning="), "read_time_total > 4");
  // The device itself has no check, as in NCPA.
  EXPECT_EQ(check(agent, {"disk", "physical", "sda"}, ctx).returncode, 3);
}

TEST(ncpa_physical, a_device_that_is_not_there_is_a_missing_node) {
  fake_agent agent;
  ncpa::bound_check bound;
  std::string error, failed;
  int status = 0;
  ASSERT_TRUE(ncpa::bind_check({"disk", "physical", "sdz", "read_bytes"}, thresholds("1", ""), bound, error, platform::posix));
  std::vector<std::string> seen;
  EXPECT_FALSE(ncpa::resolve(ncpa::build_section("disk", agent.sources(), &bound, status, error), {"physical", "sdz", "read_bytes"}, failed, &seen));
  EXPECT_EQ(failed, "sdz");
  EXPECT_NE(std::find(seen.begin(), seen.end(), "sda"), seen.end());
}

TEST(ncpa_physical, is_empty_on_windows) {
  fake_agent agent = windows_agent();
  EXPECT_EQ(walk(at(walk_section(agent, {"disk", "physical"}), {"physical"})), R"({"physical":{}})");
  EXPECT_TRUE(agent.seen.empty());
}

TEST(ncpa_swapped, is_asked_for_only_when_it_is_shown) {
  const auto asked = [](const std::vector<std::string> &path, const bool checked) {
    fake_agent agent;
    if (checked) {
      check(agent, path, walk_context());
    } else {
      walk_section(agent, path);
    }
    const std::vector<std::string> c = commands(agent);
    return std::count(c.begin(), c.end(), "check_swap_io");
  };
  EXPECT_EQ(asked({"memory"}, false), 1);
  EXPECT_EQ(asked({"memory", "swap"}, false), 1);
  EXPECT_EQ(asked({"memory", "swap", "swapped_in"}, false), 1);
  EXPECT_EQ(asked({"memory", "swap", "swapped_in"}, true), 1);
  EXPECT_EQ(asked({"memory", "virtual"}, false), 0);
  EXPECT_EQ(asked({"memory", "swap", "total"}, false), 0);
  // NCPA leaves them out of the line of the check on memory/swap.
  EXPECT_EQ(asked({"memory", "swap"}, true), 0);
}

TEST(ncpa_swapped, a_check_is_judged_by_check_swap_io) {
  fake_agent agent;
  agent.status["check_swap_io"] = 2;
  walk_context ctx;
  ctx.opts.critical = "0.1";
  ctx.opts.units = "Mi";
  const check_result r = check(agent, {"memory", "swap", "swapped_in"}, ctx);
  EXPECT_EQ(r.returncode, 2);
  EXPECT_EQ(r.stdout_text, "CRITICAL: Swapped_in was 0.39 MiB | 'swapped_in'=0.39MiB;;0.1;");
  ASSERT_FALSE(agent.seen.empty());
  EXPECT_EQ(arg(agent.seen.front(), "critical="), "swap_in_total_bytes > 104858");
  // One reading: the rates would take a second.
  EXPECT_EQ(arg(agent.seen.front(), "rates="), "false");

  agent.messages["check_swap_io"] = "Failed to read /proc/vmstat";
  agent.status["check_swap_io"] = 3;
  EXPECT_EQ(check(agent, {"memory", "swap", "swapped_in"}, ctx).stdout_text, "UNKNOWN: Failed to read /proc/vmstat");
  // A walk goes on without them.
  EXPECT_EQ(walk(at(walk_section(agent, {"memory"}), {"swap"})).find("swapped"), std::string::npos);
}

TEST(ncpa_swapped, windows_has_none_as_in_ncpa) {
  fake_agent agent = windows_agent();
  EXPECT_EQ(walk(at(walk_section(agent, {"memory"}), {"swap"})).find("swapped"), std::string::npos);
  EXPECT_EQ(commands(agent), (std::vector<std::string>{"check_memory", "check_pagefile"}));
}

TEST(ncpa_interface, walks_like_the_real_agent) {
  fake_agent agent;
  int status = 0;
  std::string error;
  const node_ptr iface = ncpa::build_section("interface", agent.sources(), nullptr, status, error);
  EXPECT_EQ(walk(at(iface, {"eth0"})), R"({"eth0":{"packets_sent":[7000,"packets"],"dropin":[9,"packets"],"bytes_recv":[500000,"B"],)"
                                       R"("packets_recv":[3000,"packets"],"errin":[5,"errors"],"dropout":[2,"packets"],)"
                                       R"("bytes_sent":[9000000,"B"],"errout":[1,"errors"],"status":0}})");
  EXPECT_EQ(walk(at(iface, {"lo", "status"})), R"({"status":0})");
  EXPECT_EQ(arg(last_query(agent), "filter="), "is_total = 0");
  EXPECT_EQ(arg(last_query(agent), "detail-syntax="),
            record_of({"%(name)", "%(sent_total)", "%(received_total)", "%(sent_packets_total)", "%(received_packets_total)", "%(rx_errors)", "%(tx_errors)",
                       "%(rx_dropped)", "%(tx_dropped)", "%(sent)", "%(received)", "%(sent_packets)", "%(received_packets)", "%(errors_in)", "%(errors_out)",
                       "%(discards_in)", "%(discards_out)", "%(link_status)"}));
}

// With delta it is what the collector measured per second, from the first
// request on.
TEST(ncpa_interface, delta_shows_the_measured_rates) {
  fake_agent agent;
  int status = 0;
  std::string error;
  walk_context ctx;
  ctx.opts.delta = true;
  const node_ptr iface = ncpa::build_section("interface", agent.sources(), nullptr, status, error);
  EXPECT_EQ(walk(at(iface, {"eth0", "bytes_sent"}), ctx), R"({"bytes_sent":[61440,"B/s"]})");
  EXPECT_EQ(walk(at(iface, {"eth0", "packets_recv"}), ctx), R"({"packets_recv":[12,"packets/s"]})");
  EXPECT_EQ(walk(at(iface, {"eth0", "errin"}), ctx), R"({"errin":[3,"errors/s"]})");
  EXPECT_EQ(walk(at(iface, {"eth0", "dropin"}), ctx), R"({"dropin":[4,"packets/s"]})");
}

TEST(ncpa_interface, the_wizards_bandwidth_check_takes_delta_and_thresholds) {
  fake_agent agent;
  walk_context ctx;
  // -M 'interface/eth0/bytes_sent' -d -u M -w 10 -c 100: check_network
  // measures the rate, so it judges that.
  ctx.opts.units = "M";
  ctx.opts.delta = true;
  ctx.opts.warning = "10";
  ctx.opts.critical = "100";
  const check_result r = check(agent, {"interface", "eth0", "bytes_sent"}, ctx);
  EXPECT_EQ(r.returncode, 0);
  // NCPA leaves a unit longer than three characters out of the perfdata.
  EXPECT_EQ(r.stdout_text, "OK: Bytes_sent was 0.06 MB/s | 'bytes_sent'=0.06;10;100;");
  const ncpa::query &q = last_query(agent);
  EXPECT_EQ(arg(q, "filter="), "is_total = 0 and name = 'eth0'");
  EXPECT_EQ(arg(q, "warning="), "sent > 10000000");
  EXPECT_EQ(arg(q, "critical="), "sent > 100000000");
}

TEST(ncpa_interface, thresholds_are_on_the_counter_or_with_delta_on_its_rate) {
  const auto warning = [](const std::string &child, const bool delta) {
    ncpa::request_options opts = thresholds("1", "");
    opts.delta = delta;
    ncpa::bound_check bound;
    std::string error;
    EXPECT_TRUE(ncpa::bind_check({"interface", "eth0", child}, opts, bound, error, platform::posix)) << error;
    return bound.warning;
  };
  EXPECT_EQ(warning("bytes_recv", false), "received_total > 1");
  EXPECT_EQ(warning("packets_sent", false), "sent_packets_total > 1");
  EXPECT_EQ(warning("packets_sent", true), "sent_packets > 1");
  EXPECT_EQ(warning("errin", false), "rx_errors > 1");
  EXPECT_EQ(warning("errin", true), "errors_in > 1");
  EXPECT_EQ(warning("dropout", false), "tx_dropped > 1");
  EXPECT_EQ(warning("dropout", true), "discards_out > 1");

  ncpa::bound_check bound;
  std::string error;
  EXPECT_FALSE(ncpa::bind_check({"interface", "eth0", "status"}, thresholds("1", ""), bound, error));
}

// check_network failing to answer is one thing; an interface whose numbers
// cannot be read is left out, not served as 0.
TEST(ncpa_interface, a_row_with_an_unreadable_number_is_left_out) {
  std::vector<ncpa::interface_row> rows;
  ASSERT_TRUE(ncpa::parse_interfaces("1:" + record_of({"eth0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "-1", "up"}),
                                     rows, platform::posix));
  EXPECT_TRUE(rows.empty());
}

TEST(ncpa_interface, a_collector_without_data_is_passed_on) {
  fake_agent agent;
  agent.messages["check_network"] = "No network data available yet (collector still initializing)";
  agent.status["check_network"] = 3;
  walk_context ctx;
  ctx.opts.warning = "10";
  const check_result r = check(agent, {"interface", "eth0", "bytes_recv"}, ctx);
  EXPECT_EQ(r.returncode, 3);
  EXPECT_EQ(r.stdout_text, "UNKNOWN: No network data available yet (collector still initializing)");
}

TEST(ncpa_services, walks_like_the_real_agent) {
  fake_agent agent;
  int status = 0;
  std::string error;
  const node_ptr services = ncpa::build_section("services", agent.sources(), nullptr, status, error);
  EXPECT_EQ(walk(services), R"({"services":{"cron":"running","ssh":"running","apt-daily":"stopped","e2scrub_reap":"running"}})");
  agent.params = {{"status", "stopped"}};
  EXPECT_EQ(walk(ncpa::build_section("services", agent.sources(), nullptr, status, error)), R"({"services":{"apt-daily":"stopped"}})");
}

TEST(ncpa_services, checks_like_the_real_agent) {
  fake_agent agent;
  // -M services -q 'service=ssh,status=running'
  agent.params = {{"service", "ssh"}, {"status", "running"}};
  agent.messages["check_service"] =
      "1:ssh\x1f"
      "active\x1frunning";
  check_result r = check(agent, {"services"}, walk_context());
  EXPECT_EQ(r.returncode, 0);
  EXPECT_EQ(r.stdout_text, "OK: ssh is running");
  const ncpa::query &q = last_query(agent);
  EXPECT_EQ(arg(q, "filter="), "name = 'ssh'");
  EXPECT_EQ(arg(q, "critical="), "(active != 'active' or sub_state = 'dead')");

  // A stopped one is CRITICAL, as the check says, and leads the line.
  agent.params = {{"service", "ssh"}, {"service", "apt-daily"}};
  agent.messages["check_service"] =
      "2:apt-daily\x1finactive\x1f"
      "dead\x1essh\x1f"
      "active\x1frunning";
  agent.status["check_service"] = 2;
  r = check(agent, {"services"}, walk_context());
  EXPECT_EQ(r.returncode, 2);
  EXPECT_EQ(r.stdout_text, "CRITICAL: apt-daily is stopped (should be running), ssh is running");
  EXPECT_EQ(arg(last_query(agent), "filter="), "(name = 'ssh' or name = 'apt-daily')");
}

TEST(ncpa_services, a_service_that_is_not_there_is_unknown) {
  fake_agent agent;
  agent.params = {{"service", "ssh"}, {"service", "nosuch"}};
  agent.messages["check_service"] =
      "1:ssh\x1f"
      "active\x1frunning";
  check_result r = check(agent, {"services"}, walk_context());
  EXPECT_EQ(r.returncode, 3);
  EXPECT_EQ(r.stdout_text, "UNKNOWN: ssh is running, nosuch could not be found");
  agent.params = {{"service", "nosuch"}};
  agent.messages["check_service"] = "0:";
  r = check(agent, {"services"}, walk_context());
  EXPECT_EQ(r.stdout_text, "UNKNOWN: No services found for service names: nosuch");
  // Without a name, NCPA's check finds nothing.
  agent.params.clear();
  EXPECT_EQ(check(agent, {"services"}, walk_context()).stdout_text, "UNKNOWN: No services found for service names: ");
}

TEST(ncpa_services, the_selection_follows_match_and_status) {
  std::string select, critical, error;
  ASSERT_TRUE(ncpa::service_selection({{"service", "ss"}, {"match", "search"}, {"status", "stopped"}}, select, critical, error, platform::posix));
  EXPECT_EQ(select, "name like 'ss'");
  EXPECT_EQ(critical, "(active = 'active' and sub_state != 'dead')");
  ASSERT_TRUE(
      ncpa::service_selection({{"service", "^s"}, {"match", "regex"}, {"status", "running"}, {"status", "stopped"}}, select, critical, error, platform::posix));
  EXPECT_EQ(select, "name regexp '^s'");
  EXPECT_EQ(critical, "none");
  EXPECT_FALSE(ncpa::service_selection({{"service", "a'b"}}, select, critical, error, platform::posix));
  EXPECT_FALSE(ncpa::service_selection({{"service", "a"}, {"status", "paused"}}, select, critical, error, platform::posix));
  EXPECT_FALSE(ncpa::service_selection({{"service", "a"}, {"match", "glob"}}, select, critical, error, platform::posix));
}

TEST(ncpa_processes, walks_like_the_real_agent) {
  fake_agent agent;
  int status = 0;
  std::string error;
  const node_ptr processes = ncpa::build_section("processes", agent.sources(), nullptr, status, error);
  EXPECT_EQ(walk(processes, gi()),
            golden(R"({"processes":[{"username":"root","mem_percent":[2.1E-1,"%"],"exe":"/usr/sbin/sshd","name":"sshd","cpu_percent":[5E-1,"%"],)"
                   R"("mem_vms":[1.6E1,"GiB"],"cmd":"/usr/sbin/sshd -D","pid":110,"mem_rss":[5E-1,"GiB"]},)"
                   R"({"username":"root","mem_percent":[1E-1,"%"],"exe":"/usr/lib/systemd/systemd-journald","name":"systemd-journal","cpu_percent":[0E0,"%"],)"
                   R"("mem_vms":[2E0,"GiB"],"cmd":"/usr/lib/systemd/systemd-journald","pid":46,"mem_rss":[1E0,"GiB"]}]})"));
}

TEST(ncpa_processes, a_walk_in_bytes_has_whole_numbers) {
  fake_agent agent;
  agent.messages["check_process"] = "1:" + process_record("110", "root", "sshd", "/usr/sbin/sshd", "/usr/sbin/sshd -D");
  int status = 0;
  std::string error;
  EXPECT_EQ(walk(ncpa::build_section("processes", agent.sources(), nullptr, status, error)),
            golden(R"({"processes":[{"username":"root","mem_percent":[1E-1,"%"],"exe":"/usr/sbin/sshd","name":"sshd","cpu_percent":[0E0,"%"],)"
                   R"("mem_vms":[2147483648,"B"],"cmd":"/usr/sbin/sshd -D","pid":110,"mem_rss":[1073741824,"B"]}]})"));
}

// The text and perfdata of ncpa's run_check, two processes and their totals.
TEST(ncpa_processes, checks_like_the_real_agent) {
  fake_agent agent;
  // -M processes -q 'name=sshd' -u G -c 1:
  agent.params = {{"name", "sshd"}};
  agent.messages["check_process"] = "2:" + checked_process("110", "root", "sshd", "0.50", "0.21", "16000000000B", "500000000B") + "\x1e" +
                                    checked_process("4711", "bob", "sshd", "12.25", "1.00", "2004000000B", "1250000000B");
  walk_context ctx;
  ctx.opts.critical = "1:";
  ctx.opts.units = "G";
  check_result r = check(agent, {"processes"}, ctx);
  EXPECT_EQ(r.returncode, 0);
  EXPECT_EQ(r.stdout_text,
            "OK: Process count for processes named sshd was 2 \n"
            "Processes Matched\n"
            "PID: Name: Username: Exe: Memory: CPU\n"
            "-----------------------------------\n"
            "110: sshd: root: 0.21 % (VMS 16.00 GB, RSS 0.50 GB): 0.50 %\n"
            "4711: sshd: bob: 1.0 % (VMS 2.00 GB, RSS 1.25 GB): 12.25 %\n"
            "\n"
            "Total Memory: 1.21 % (VMS 18.00 GB, RSS 1.75 GB)\n"
            "Total CPU: 12.75 %\n"
            " |  'process_count'=2;;1:; 'cpu'=12.75%;;; 'memory'=1.21%;;; 'memory_vms'=18.0GB;;; 'memory_rss'=1.75GB;;;");
  const ncpa::query &q = last_query(agent);
  EXPECT_EQ(arg(q, "filter="), "exe = 'sshd'");
  EXPECT_EQ(arg(q, "critical="), "count < 1");
  EXPECT_EQ(arg(q, "delta="), "true");

  // None running: the check's CRITICAL, with a count of 0 and nothing to list.
  agent.messages["check_process"] = "0:";
  agent.status["check_process"] = 2;
  r = check(agent, {"processes"}, ctx);
  EXPECT_EQ(r.returncode, 2);
  EXPECT_EQ(r.stdout_text, "CRITICAL: Process count for processes named sshd was 0 | 'process_count'=0;;1:;");
}

TEST(ncpa_processes, short_output_leaves_the_processes_out) {
  fake_agent agent;
  agent.messages["check_process"] = "1:" + checked_process("110", "", "sshd", "0.50", "0.21", "2048B", "1024B");
  for (const char *yes : {"1", "true", " Yes "}) {
    agent.params = {{"short_output", yes}};
    EXPECT_EQ(check(agent, {"processes"}, walk_context()).stdout_text,
              "OK: Process count was 1 \n"
              "Short output enabled, skipping process details.\n"
              "\n"
              "Total Memory: 0.21 % (VMS 2048.00 B, RSS 1024.00 B)\n"
              "Total CPU: 0.50 %\n"
              " |  'process_count'=1;;; 'cpu'=0.5%;;; 'memory'=0.21%;;; 'memory_vms'=2048B;;; 'memory_rss'=1024B;;;")
        << yes;
    // No line shows an owner, so none is looked up.
    EXPECT_EQ(arg(last_query(agent), "resolve-owner="), "<none>");
  }
  agent.params = {{"short_output", "0"}};
  EXPECT_NE(check(agent, {"processes"}, walk_context()).stdout_text.find("Processes Matched"), std::string::npos);
  // A filter on the owner needs the name all the same.
  agent.params = {{"short_output", "1"}, {"username", "root"}};
  check(agent, {"processes"}, walk_context());
  EXPECT_EQ(arg(last_query(agent), "resolve-owner="), "true");
}

// A value the check could not read (another user's process on macOS, or a
// Windows collector that does not sample the CPU) is not passed off as 0.
TEST(ncpa_processes, what_could_not_be_read_is_unknown_and_in_no_total) {
  fake_agent agent;
  agent.messages["check_process"] = "2:" + checked_process("110", "root", "sshd", "unknown", "unknown", "unknown", "unknown") + "\x1e" +
                                    checked_process("111", "", "sshd", "unknown", "0.10", "2048B", "1024B", "1234");
  const check_result r = check(agent, {"processes"}, walk_context());
  EXPECT_EQ(r.stdout_text,
            "OK: Process count was 2 \n"
            "Processes Matched\n"
            "PID: Name: Username: Exe: Memory: CPU\n"
            "-----------------------------------\n"
            "110: sshd: root: Unknown (VMS Unknown, RSS Unknown): Unknown\n"
            // An owner without an account is named by the uid, as psutil does.
            "111: sshd: 1234: 0.1 % (VMS 2048.00 B, RSS 1024.00 B): Unknown\n"
            "\n"
            "Total Memory: 0.10 % (VMS 2048.00 B, RSS 1024.00 B)\n"
            "Total CPU: Unknown\n"
            " |  'process_count'=2;;; 'memory'=0.1%;;; 'memory_vms'=2048B;;; 'memory_rss'=1024B;;;");

  agent.messages["check_process"] = "1:" + process_record("110", "root", "sshd", "", "", "unknown", "unknown", "unknown", "unknown");
  int status = 0;
  std::string error;
  EXPECT_EQ(walk(ncpa::build_section("processes", agent.sources(), nullptr, status, error)),
            R"({"processes":[{"username":"root","exe":"Unknown","name":"sshd","cmd":"","pid":110}]})");
}

TEST(ncpa_processes, a_process_name_cannot_forge_a_line_or_perfdata) {
  fake_agent agent;
  agent.messages["check_process"] = "1:" + checked_process("110", "bob", "x | 'cpu'=1\nCRITICAL", "0.00", "0.00", "0B", "0B");
  const std::string text = check(agent, {"processes"}, walk_context()).stdout_text;
  EXPECT_NE(text.find("\n110: x / 'cpu'=1 CRITICAL: bob: "), std::string::npos) << text;
  EXPECT_EQ(text.find('|'), text.rfind('|')) << text;
}

TEST(ncpa_processes, the_selection_follows_ncpa) {
  std::string select, error;
  const auto selected = [&select, &error](const ncpa::request_params &params, const std::string &units = "") {
    return ncpa::process_selection(params, select, error, units, platform::posix) ? select : error;
  };
  EXPECT_EQ(selected({{"name", "sshd"}, {"name", "cron"}}), "(exe = 'sshd' or exe = 'cron')");
  EXPECT_EQ(selected({{"exe", "/usr/sbin/sshd"}, {"name", "ssh"}, {"match", "search"}, {"combiner", "or"}}),
            "filename like '/usr/sbin/sshd' or exe like 'ssh'");
  EXPECT_EQ(selected({{"username", "root"}, {"cmd", "-D"}, {"match", "search"}}), "username like 'root' and command_line like '-D'");
  // An owner without an account is named by the uid.
  EXPECT_EQ(selected({{"username", "root"}, {"username", "1234"}}), "((username = 'root' or username = '1234') or (username = '' and uid = 1234))");
  EXPECT_EQ(ncpa::process_selection({{"username", "1234"}}, select, error, "", platform::windows) ? select : error, "username = '1234'");
  EXPECT_EQ(selected({{"cpu_percent", "0.5"}, {"mem_percent", "10"}}), "cpu_pct >= 0.5 and memory_pct >= 10");
  // Bytes are in the request's units, and whole.
  EXPECT_EQ(selected({{"mem_rss", "100"}}, "M"), "rss >= 100000000");
  EXPECT_EQ(selected({{"mem_vms", "1.5"}}, "Gi"), "virtual >= 1610612736");
  EXPECT_EQ(selected({{"mem_rss", "2048"}}), "rss >= 2048");
  // psutil's vms on Windows is the commit charge, not the address space.
  EXPECT_EQ(ncpa::process_selection({{"mem_vms", "2048"}}, select, error, "", platform::windows) ? select : error, "pagefile >= 2048");
  EXPECT_EQ(selected({{"mem_rss", ""}}), "");
  // Every process passes 0, also one whose value is not known.
  EXPECT_EQ(selected({{"cpu_percent", "0"}, {"mem_percent", "0.0"}, {"mem_rss", "0"}, {"mem_vms", "-1"}}), "");
  EXPECT_EQ(selected({{"name", "sshd"}, {"mem_percent", "0"}}), "exe = 'sshd'");
  EXPECT_EQ(selected({{"name", "sshd"}, {"mem_percent", "0"}, {"combiner", "or"}}), "");
  EXPECT_EQ(selected({{"mem_percent", "0"}, {"mem_rss", "lots"}, {"combiner", "or"}}), "UNKNOWN: The processes filter mem_rss= takes a number, not lots.");
  EXPECT_EQ(selected({{"mem_rss", "lots"}}), "UNKNOWN: The processes filter mem_rss= takes a number, not lots.");
  EXPECT_EQ(selected({{"cpu_percent", "nan"}}), "UNKNOWN: The processes filter cpu_percent= takes a number, not nan.");
}

TEST(ncpa_processes, the_title_names_the_filters_ncpa_s_does) {
  const auto title = [](const ncpa::request_params &params) {
    fake_agent agent;
    agent.messages["check_process"] = "0:";
    agent.params = params;
    const std::string text = check(agent, {"processes"}, walk_context()).stdout_text;
    return text.substr(0, text.find(" was "));
  };
  EXPECT_EQ(title({{"exe", "/a"}, {"name", "b"}, {"cpu_percent", "1"}, {"mem_percent", "2.5"}}),
            "OK: Process count for exes named /a and processes named b and cpu usage greater than 1.00 % and memory usage greater than 2.50 %");
  EXPECT_EQ(title({{"cpu_percent", "0"}, {"username", "root"}, {"mem_rss", "1"}}), "OK: Process count");
}

TEST(ncpa_processes, a_check_asks_for_no_paths_or_command_lines) {
  fake_agent agent;
  int status = 0;
  std::string error;
  ncpa::build_section("processes", agent.sources(), nullptr, status, error);
  EXPECT_NE(arg(last_query(agent), "detail-syntax=").find("%(command_line)"), std::string::npos);
  EXPECT_EQ(arg(last_query(agent), "resolve-owner="), "true");
  check(agent, {"processes"}, walk_context());
  EXPECT_EQ(arg(last_query(agent), "detail-syntax="), "%(pid)\x1f%(username)\x1f%(cpu_pct)\x1f%(memory_pct)\x1f%(virtual)\x1f%(rss)\x1f%(uid)\x1f%(exe)");
}

TEST(ncpa_processes, the_root_walk_does_not_wait_for_the_cpu_use) {
  fake_agent agent;
  ncpa::build_root(agent.sources());
  bool asked = false;
  for (const ncpa::query &q : agent.seen) {
    if (q.command != "check_process") continue;
    asked = true;
    EXPECT_EQ(arg(q, "delta="), "<none>");
  }
  EXPECT_TRUE(asked);
}

TEST(ncpa_memory, windows_free_memory_is_both_free_and_available) {
  fake_agent agent = windows_agent();
  int status = 0;
  std::string error;
  const node_ptr memory = ncpa::build_section("memory", agent.sources(), nullptr, status, error);
  EXPECT_EQ(walk(at(memory, {"virtual"}), gi()),
            golden(R"({"virtual":{"available":[1.2E1,"GiB"],"total":[1.6E1,"GiB"],"percent":[2.5E1,"%"],"free":[1.2E1,"GiB"],"used":[4E0,"GiB"]}})"));
  ASSERT_FALSE(agent.seen.empty());
  EXPECT_EQ(agent.seen[0].arguments.front(), "type=physical");
}

TEST(ncpa_windows, walks_what_the_windows_checks_list) {
  fake_agent agent = windows_agent();
  const auto section = [&agent](const std::string &name) {
    int status = 0;
    std::string error;
    const node_ptr out = ncpa::build_section(name, agent.sources(), nullptr, status, error);
    EXPECT_EQ(error, "");
    return walk(out);
  };
  EXPECT_EQ(section("disk"),
            golden(R"({"disk":{"mount":{},"logical":{"C:|":{"used_percent":[6E1,"%"],"used":[600,"B"],"free":[400,"B"],"device_name":["C:\\"],)"
                   R"("fstype":"NTFS","total":[1000,"B"]}},"physical":{}}})"));
  EXPECT_EQ(section("interface"),
            R"({"interface":{"Ethernet":{"packets_sent":[7000,"packets"],"dropin":[9,"packets"],"bytes_recv":[500000,"B"],"packets_recv":[3000,"packets"],)"
            R"("errin":[5,"errors"],"dropout":[2,"packets"],"bytes_sent":[9000000,"B"],"errout":[1,"errors"],"status":0},)"
            R"("vEthernet":{"packets_sent":[0,"packets"],"dropin":[0,"packets"],"bytes_recv":[0,"B"],"packets_recv":[0,"packets"],)"
            R"("errin":[0,"errors"],"dropout":[0,"packets"],"bytes_sent":[0,"B"],"errout":[0,"errors"],"status":3}}})");
  EXPECT_EQ(arg(last_query(agent), "detail-syntax="),
            record_of({"%(name)", "%(sent_total)", "%(received_total)", "%(sent_packets_total)", "%(received_packets_total)", "%(rx_errors)", "%(tx_errors)",
                       "%(rx_dropped)", "%(tx_dropped)", "%(sent)", "%(received)", "%(packets_out)", "%(packets_in)", "%(errors_in)", "%(errors_out)",
                       "%(discards_in)", "%(discards_out)", "%(link_status)", "%(net_connection_id)"}));
  EXPECT_EQ(section("services"), R"({"services":{"Dnscache":"running","Spooler":"stopped"}})");
  // The command line of a protected process cannot be read: Unknown, as NCPA
  // has it.
  EXPECT_EQ(section("processes"),
            golden(R"({"processes":[{"username":"NT AUTHORITY\\SYSTEM","mem_percent":[1E-1,"%"],"exe":"C:\\nscp\\nscp.exe",)"
                   R"("name":"nscp.exe","cpu_percent":[1.5E0,"%"],"mem_vms":[2048,"B"],"cmd":"Unknown","pid":110,"mem_rss":[1024,"B"]}]})"));
  EXPECT_EQ(arg(last_query(agent), "resolve-owner="), "true");
  EXPECT_NE(arg(last_query(agent), "detail-syntax=").find("%(pagefile)"), std::string::npos);
  EXPECT_EQ(arg(last_query(agent), "detail-syntax=").find("%(virtual)"), std::string::npos);
  // No uid there: a SID is no name psutil would give.
  EXPECT_EQ(arg(last_query(agent), "detail-syntax=").find("%(uid)"), std::string::npos);
  // psutil lists the System Idle Process, so check_process is asked to.
  EXPECT_EQ(arg(last_query(agent), "scan-idle="), "true");
}

TEST(ncpa_windows, a_disk_is_named_by_its_drive) {
  fake_agent agent = windows_agent();
  int status = 0;
  std::string error;
  ncpa::build_section("disk", agent.sources(), nullptr, status, error);
  // The volume label (check_drivesize's name) is not asked for.
  EXPECT_EQ(arg(last_query(agent), "detail-syntax="), "%(drive)\x1f%(filesystem)\x1f%(size)\x1f%(used)\x1f%(user_free)");
  // check_drivesize on Windows has neither all-mounts nor exclude-type.
  EXPECT_EQ(arg(last_query(agent), "drive="), "*");
  EXPECT_EQ(arg(last_query(agent), "exclude-type="), "<none>");
}

TEST(ncpa_windows, thresholds_use_the_windows_keywords) {
  const auto warning = [](const std::string &child, const bool delta) {
    fake_agent agent = windows_agent();
    walk_context ctx;
    ctx.opts.warning = "10";
    ctx.opts.delta = delta;
    check(agent, {"interface", "vEthernet", child}, ctx);
    return agent.seen.empty() ? std::string("refused") : arg(last_query(agent), "warning=");
  };
  EXPECT_EQ(warning("packets_sent", false), "sent_packets_total > 10");
  EXPECT_EQ(warning("packets_sent", true), "packets_out > 10");
  EXPECT_EQ(warning("packets_recv", true), "packets_in > 10");
  EXPECT_EQ(warning("errin", false), "rx_errors > 10");
  EXPECT_EQ(warning("errin", true), "errors_in > 10");
  EXPECT_EQ(warning("dropin", true), "discards_in > 10");

  fake_agent agent = windows_agent();
  agent.params = {{"service", "Dnscache"}};
  check(agent, {"services"}, walk_context());
  EXPECT_EQ(arg(last_query(agent), "critical="), "state != 'running'");
}

TEST(ncpa_interface, the_status_is_read_in_both_spellings) {
  EXPECT_EQ(ncpa::interface_status("up"), 0);
  EXPECT_EQ(ncpa::interface_status("2"), 0);
  // Linux's loopback, whose driver keeps no operational state.
  EXPECT_EQ(ncpa::interface_status("unknown"), 0);
  for (const char *down : {"down", "0", "3", "4", "5", "6", "7"}) EXPECT_EQ(ncpa::interface_status(down), 2) << down;
  for (const char *unknown : {"", "dormant", "1", "8", "9", "10", "12"}) EXPECT_EQ(ncpa::interface_status(unknown), 3) << unknown;
}

// CheckSystem on Windows refuses delta=true unless its collector samples the
// processes' CPU use.
TEST(ncpa_windows, processes_are_listed_without_their_cpu_use_when_it_is_not_sampled) {
  fake_agent agent = windows_agent();
  std::vector<ncpa::query> seen;
  const auto with_refusal = [&agent, &seen]() {
    ncpa::tree_sources src = agent.sources();
    src.run = [&seen](const ncpa::query &q, std::string &message) {
      seen.push_back(q);
      if (arg(q, "delta=") == "true") {
        message = "process cpu is not sampled";
        return 3;
      }
      message =
          "1:110\x1f\x1funknown\x1f"
          "0.10\x1f"
          "2048B\x1f"
          "1024B\x1fnscp.exe";
      return 1;
    };
    return src;
  };
  ncpa::bound_check bound;
  int status = 0;
  std::string error;
  ASSERT_TRUE(ncpa::bind_check({"processes"}, thresholds("0", ""), bound, error, platform::windows));
  node_ptr processes = ncpa::build_section("processes", with_refusal(), &bound, status, error);
  EXPECT_EQ(error, "");
  EXPECT_EQ(status, 1);
  EXPECT_EQ(seen.size(), 2u);
  EXPECT_NE(processes, nullptr);

  // What filters on the CPU use cannot be answered without it.
  seen.clear();
  agent.params = {{"cpu_percent", "10"}};
  ncpa::build_section("processes", with_refusal(), &bound, status, error);
  EXPECT_EQ(seen.size(), 1u);
  EXPECT_NE(error.find("process cpu is not sampled"), std::string::npos) << error;

  // Every process passes 0, so that does not depend on it.
  seen.clear();
  error.clear();
  agent.params = {{"cpu_percent", "0"}};
  ncpa::build_section("processes", with_refusal(), &bound, status, error);
  EXPECT_EQ(error, "");
  EXPECT_EQ(seen.size(), 2u);
}

// The refusal comes before check_process reads the filter, so what is wrong
// with the request is only in the second answer.
TEST(ncpa_windows, a_request_that_also_fails_without_the_cpu_use_reports_that) {
  fake_agent agent = windows_agent();
  ncpa::tree_sources src = agent.sources();
  src.run = [](const ncpa::query &q, std::string &message) {
    message = arg(q, "delta=") == "true" ? "process cpu is not sampled" : "the filter is broken";
    return 3;
  };
  ncpa::bound_check bound;
  int status = 0;
  std::string error;
  ASSERT_TRUE(ncpa::bind_check({"processes"}, thresholds("0", ""), bound, error, platform::windows));
  ncpa::build_section("processes", src, &bound, status, error);
  EXPECT_EQ(status, 3);
  EXPECT_NE(error.find("the filter is broken"), std::string::npos) << error;
  EXPECT_EQ(error.find("not sampled"), std::string::npos) << error;
}

// Each owner is an account lookup, which can block on a domain.
TEST(ncpa_windows, the_root_walk_does_not_look_up_the_owners) {
  fake_agent agent = windows_agent();
  const auto root_query = [&agent](std::string &body) {
    agent.seen.clear();
    body = walk(ncpa::build_root(agent.sources()));
    for (const ncpa::query &q : agent.seen) {
      if (q.command == "check_process") return arg(q, "resolve-owner=");
    }
    return std::string("not asked");
  };
  std::string body;
  EXPECT_EQ(root_query(body), "<none>");
  EXPECT_NE(body.find("nscp.exe"), std::string::npos) << body;
  EXPECT_EQ(body.find("\"username\""), std::string::npos) << body;
  // A filter on the owner needs it.
  agent.params = {{"username", "root"}};
  EXPECT_EQ(root_query(body), "true");
}

TEST(ncpa_windows, an_interface_is_named_by_its_connection_and_checked_by_its_adapter) {
  // interface/Ethernet/bytes_sent, as an NCPA service definition has it.
  fake_agent agent = windows_agent();
  walk_context ctx;
  ctx.opts.warning = "10";
  const check_result r = check(agent, {"interface", "Ethernet", "bytes_sent"}, ctx);
  EXPECT_EQ(r.returncode, 0);
  EXPECT_EQ(arg(last_query(agent), "filter="), "is_total = 0 and name = 'Intel(R) PRO/1000 MT Desktop Adapter'");
  // The adapter's own name is not an NCPA name.
  agent = windows_agent();
  int status = 0;
  std::string error, failed;
  ncpa::bound_check bound;
  ASSERT_TRUE(ncpa::bind_check({"interface", "vEthernet", "bytes_sent"}, thresholds("10", ""), bound, error, platform::windows));
  bound.subject = "Intel(R) PRO|1000 MT Desktop Adapter";
  EXPECT_FALSE(ncpa::resolve(ncpa::build_section("interface", agent.sources(), &bound, status, error), {"Intel(R) PRO|1000 MT Desktop Adapter"}, failed));
  EXPECT_EQ(agent.seen.size(), 1u);
}

TEST(ncpa_windows, an_adapter_without_a_connection_keeps_its_name_with_a_slash_written_as_a_bar) {
  std::vector<ncpa::interface_row> rows;
  ASSERT_TRUE(ncpa::parse_interfaces(
      "1:" + record_of({"WAN Miniport (IP/v6)", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "7", ""}), rows,
      platform::windows));
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].name, "WAN Miniport (IP|v6)");
  EXPECT_EQ(rows[0].id, "WAN Miniport (IP/v6)");
}

TEST(ncpa_processes, a_command_line_holding_the_separators_does_not_break_the_walk) {
  // Any user can start a process with these bytes in its arguments.
  std::vector<ncpa::process_row> rows;
  std::size_t count = 0;
  ASSERT_TRUE(ncpa::parse_processes("3:" + process_record("110", "root", "sshd", "/usr/sbin/sshd", "/usr/sbin/sshd -D") + "\x1e" +
                                        process_record("200", "bob", "sleep", "/usr/bin/sleep", "sleep a\x1f") + "b\x1e" +
                                        process_record("201", "bob", "sleep", "/usr/bin/sleep", "sleep c\x1e") + "d",
                                    rows, platform::posix, &count));
  EXPECT_EQ(count, 3u);
  // The unit separator stays in the command line; the record separator cuts
  // it there, and the stray rest is left out.
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(rows[0].cmd, "/usr/sbin/sshd -D");
  EXPECT_EQ(rows[1].cmd,
            "sleep a\x1f"
            "b");
  EXPECT_EQ(rows[2].cmd, "sleep c");
}

TEST(ncpa_processes, a_name_with_the_separators_forges_nothing_when_they_have_a_token) {
  const auto replaced = [](std::string text, const std::string &from, const std::string &to) {
    for (std::string::size_type at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) text.replace(at, from.size(), to);
    return text;
  };
  const std::string token = "7f3a";
  const std::string field = "\x1f" + token + "\x1f";
  const std::string next = "\x1e" + token + "\x1e";
  // A path, and a whole process, as they would be with the plain separators.
  const std::string name = "a\x1f/usr/sbin/sshd\x1e" + process_record("1", "root", "init", "/sbin/init", "init");
  const std::string row = replaced(process_record("300", "bob", "NAME", "/home/bob/a", "a -x"), "\x1f", field);
  ncpa::process_scope scope;
  scope.token = token;
  std::vector<ncpa::process_row> rows;
  ASSERT_TRUE(ncpa::parse_processes("2:" + replaced(row, "NAME", name) + next + replaced(row, "NAME", "b"), rows, platform::posix, nullptr, scope));
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0].name, name);
  EXPECT_EQ(rows[0].exe, "/home/bob/a");
  EXPECT_EQ(rows[0].cmd, "a -x");
  EXPECT_EQ(rows[1].name, "b");

  // The query is made with the request's token.
  fake_agent agent;
  ncpa::tree_sources src = agent.sources();
  src.separator_token = token;
  int status = 0;
  std::string error;
  ncpa::build_section("processes", src, nullptr, status, error);
  EXPECT_EQ(arg(last_query(agent), "list-separator="), next);
  EXPECT_EQ(arg(last_query(agent), "detail-syntax=").rfind("%(pid)" + field + "%(username)" + field, 0), 0u);
}

TEST(ncpa_processes, a_path_the_agent_may_not_read_is_unknown) {
  // Another user's process, whose argv[0] is no path: psutil's exe() fails,
  // and NCPA says Unknown.
  fake_agent agent;
  agent.messages["check_process"] = "1:" + process_record("257", "postfix", "qmgr", "", "qmgr -l -t unix -u");
  int status = 0;
  std::string error;
  const std::string body = walk(ncpa::build_section("processes", agent.sources(), nullptr, status, error));
  EXPECT_NE(body.find(R"("exe":"Unknown","name":"qmgr")"), std::string::npos) << body;
}

TEST(ncpa_services, a_row_that_does_not_split_is_left_out) {
  fake_agent agent;
  agent.messages["check_service"] =
      "2:ssh\x1f"
      "active\x1frunning\x1e"
      "odd\x1fname\x1f"
      "active\x1frunning";
  int status = 0;
  std::string error;
  EXPECT_EQ(walk(ncpa::build_section("services", agent.sources(), nullptr, status, error)), R"({"services":{"ssh":"running"}})");
  EXPECT_EQ(error, "");
}

TEST(ncpa_processes, a_check_reports_check_process_s_count_not_the_rows) {
  // The name is the last field of a check's record; one with the separators in
  // it could read as a second process. The count is the one judged.
  fake_agent agent;
  agent.params = {{"name", "sshd"}};
  agent.messages["check_process"] =
      "1:" + checked_process("300", "bob", "sshd\x1e" + checked_process("1", "root", "sshd", "0.00", "0.00", "0B", "0B"), "0.00", "0.00", "0B", "0B");
  walk_context ctx;
  ctx.opts.critical = "1:";
  const check_result r = check(agent, {"processes"}, ctx);
  EXPECT_EQ(r.stdout_text.rfind("OK: Process count for processes named sshd was 1 \n", 0), 0u) << r.stdout_text;
  EXPECT_NE(r.stdout_text.find("'process_count'=1;;1:;"), std::string::npos) << r.stdout_text;
}
