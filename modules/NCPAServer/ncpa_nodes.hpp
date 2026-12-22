// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <functional>
#include <list>
#include <parsers/filter/threshold_shorthand.hpp>
#include <string>
#include <vector>

#include "ncpa_tree.hpp"

// The built-in NCPA nodes (cpu, memory, system, user), answered by the agent's
// own checks and facts, the way NSClientServer answers check_nt
// (check_nt_commands.cpp). The module reads nothing off the machine and judges
// no threshold itself:
//
// - every number comes from a check - check_cpu, check_memory, check_pagefile,
//   check_uptime and check_users - run with a detail syntax that lists the raw
//   values, and a check request hands its warning/critical to that check as
//   filter expressions (translated with the -w/-c shorthand every filter check
//   takes, threshold_shorthand.hpp), so the check decides the status;
// - what is only shown - the system/* text values - comes from the `os` fact
//   set CheckSystem collects.
//
// Only the NCPA rendering is done here, by the node renderer in ncpa_tree, so
// the output matches a real agent byte for byte. Everything is text in, text
// out: the queries are run through a callback, so the whole file is unit
// tested without a core (ncpa_nodes_test.cpp).
namespace ncpa {

struct query {
  std::string command;
  std::list<std::string> arguments;
};

// The `os` fact set, as far as the tree reads it. Empty strings when the set
// is not collected (it is opt-in: /settings/system/<windows|unix>/facts, os).
struct os_facts {
  std::string family;   // "linux", "windows", "darwin"
  std::string version;  // the kernel version: "6.8.0-45-generic", "10.0.20348"
  std::string arch;     // "x86_64"
};

// The `os` set out of a serialised PB::Facts::FactsResponseMessage, as
// core_wrapper::get_facts("os") returns it.
os_facts parse_os_facts(const std::string &envelope);

struct tree_options {
  // What `system/agent_version` reports while `expose version` is on.
  std::string agent_version;
  bool expose_version = true;
};

// What a request is answered from.
struct tree_sources {
  // Run a query with each argument as one token; the Nagios return code, and
  // the message in `message`.
  std::function<int(const query &, std::string &message)> run;
  std::function<os_facts()> os;
  std::string host_name;
  tree_options options;
  // Seconds since the epoch, for system/time.
  double now = 0;
};

// The answer NCPA gives for a range it does not accept.
extern const char *const kImproperRange;

// The thresholds of a check request, bound to the query that answers the
// node and the keyword it judges.
struct bound_check {
  // The query source: "cpu", "cpu_total", "virtual", "swap", "uptime", "user".
  std::string source;
  // Filter expressions, "none" when not given.
  std::string warning = "none";
  std::string critical = "none";
};

// Bind the thresholds of a check request on `path`. False, with `error` set to
// the line to answer with UNKNOWN, when NCPA would not accept the range
// (kImproperRange) or when no check can judge it the way NCPA means it: a
// threshold on a node no check measures (system/time), or on a value NCPA
// changes first (an `aggregate` other than avg, `delta`). A request without
// thresholds always binds; one on a node the tree does not serve binds too,
// and resolves to a missing node later.
bool bind_check(const std::vector<std::string> &path, const request_options &opts, bound_check &out, std::string &error);

// An NCPA range as a filter expression on the keyword `s` names, "none" for
// an empty range. NCPA's ":10" alerts where "10" does (outside 0..10), so it
// is passed on as "10". `factor` multiplies every bound first: a byte value
// is compared after `units` scaled it, and the check compares bytes.
bool range_expression(const std::string &range, const modern_filter::shorthand::spec &s, double factor, std::string &out);

// The query answering `source`, with the thresholds of `check` when it is
// bound to that source.
query source_query(const std::string &source, const bound_check *check);

// The top-level node `name` (cpu, memory, system or user), built from the
// checks and facts it is answered from. Null when `name` is none of them.
// `status` is the return code of the query `check` is bound to (0 when there
// is none). A query that does not answer with the list it asked for leaves
// its part of the node out; a check bound to it is UNKNOWN with the check's
// own message, in `error`.
node_ptr build_section(const std::string &name, const tree_sources &src, const bound_check *check, int &status, std::string &error);

// The root: the four built-in nodes. The `plugins` node is not part of it;
// the controller answers that one.
node_ptr build_root(const tree_sources &src);

// The node builders, from the messages the queries answer with, split out so
// they can be tested on their own. False when the message is not the list the
// query asked for.
bool parse_cpu(const std::string &message, node_ptr &out);
bool parse_memory(const std::string &name, const std::string &message, node_ptr &out);
bool parse_uptime(const std::string &message, double &seconds);
bool parse_users(const std::string &message, std::vector<std::string> &users);
node_ptr build_system(const os_facts &os, const std::string &host_name, const tree_options &options, double now, const double *uptime);
node_ptr build_user(const std::vector<std::string> &users);

// Whether `name` is a per-core row of check_cpu, and which core. Linux spells
// them `core_0`, Windows `core 0`, and the Windows PDH reader has named them by
// bare number (`0`); the aggregate row is `total`.
bool core_index(const std::string &name, long &index);

}  // namespace ncpa
