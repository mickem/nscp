// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/optional.hpp>
#include <functional>
#include <list>
#include <map>
#include <parsers/filter/threshold_shorthand.hpp>
#include <string>
#include <utility>
#include <vector>

#include "ncpa_tree.hpp"

// The built-in NCPA nodes (cpu, memory, disk, interface, services, processes,
// system, user), answered by the agent's own checks and facts, the way NSClientServer answers check_nt
// (check_nt_commands.cpp). The module reads nothing off the machine and judges
// no threshold itself:
//
// - every number comes from a check - check_cpu, check_memory, check_pagefile,
//   check_drivesize, check_disk_io, check_swap_io, check_network,
//   check_service, check_process, check_uptime and check_users - run with a detail syntax that lists the raw values, and a check request hands its
//   warning/critical to that check as filter expressions (translated with the -w/-c shorthand every filter check takes, threshold_shorthand.hpp), so the check
//   decides the status;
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
  std::string processor;  // Windows' PROCESSOR_IDENTIFIER, which is no fact: the controller reads it
  std::string name;     // "Ubuntu 24.04.1 LTS", "Windows Server 2025"
  std::string kernel_build;                                  // `uname -v`; empty on Windows
  std::string zone_standard, zone_daylight;                  // "CET", "CEST"
  std::vector<std::pair<std::string, std::string>> release;  // os-release as NCPA names and orders it, the fields that are set
};

// The `os` set out of a serialised PB::Facts::FactsResponseMessage, as
// core_wrapper::get_facts("os") returns it.
os_facts parse_os_facts(const std::string &envelope);

// What the tree reads of a record of the `storage.volumes` fact set (opt-in:
// /settings/disk/facts).
struct volume_facts {
  std::string type;                                    // "fixed", "remote", "cdrom"
  std::string options;                                 // "rw,relatime"
  long long max_file_length = 0, max_path_length = 0;  // 0 when not in the record
};
// The volumes, by the `drive` keyword check_drivesize has for each.
typedef std::map<std::string, volume_facts> volume_map;
// The list out of what core_wrapper::get_facts("storage.volumes") returns.
volume_map parse_volume_facts(const std::string &envelope);

struct tree_options {
  // What `system/agent_version` reports while `expose version` is on.
  std::string agent_version;
  bool expose_version = true;
};

// Whose checks answer: CheckSystem and CheckDisk on Windows have other keywords
// than their counterparts elsewhere. A value rather than an #ifdef, so the
// unit tests cover both on every platform.
enum class platform { windows, posix };
#ifdef WIN32
constexpr platform native_platform = platform::windows;
#else
constexpr platform native_platform = platform::posix;
#endif

// The request's own parameters, in order. services and processes are
// filtered by them (service=, status=, name=, match=), as in NCPA.
typedef std::vector<std::pair<std::string, std::string> > request_params;

// What a request is answered from.
struct tree_sources {
  // Run a query with each argument as one token; the Nagios return code, and
  // the message in `message`.
  std::function<int(const query &, std::string &message)> run;
  std::function<os_facts()> os;
  std::function<volume_map()> volumes;
  std::string host_name;
  tree_options options;
  // The path asked for, so the queries behind a part of the section it does
  // not reach are left out. Empty for all of it.
  std::vector<std::string> path;
  // Seconds since the epoch, for system/time.
  double now = 0;
  request_params params;
  // The request's `units`, or the configured default: what mem_rss= and
  // mem_vms= are given in.
  std::string units;
  // Measure the processes' CPU use, which takes a second off Windows. The
  // root walk leaves it out, where NCPA leaves out the processes altogether.
  bool process_cpu = true;
  // Look up the owners a walk shows. The root walk on Windows leaves them out:
  // each lookup of a domain account can block for seconds.
  bool process_owner = true;
  // Random text for every request, which the separators of the process list
  // are made with (process_scope::token).
  std::string separator_token;
  platform os_platform = native_platform;
};

// The answer NCPA gives for a range it does not accept.
extern const char *const kImproperRange;

// The thresholds of a check request, bound to the query that answers the
// node and the keyword it judges.
struct bound_check {
  // The query source: "cpu", "cpu_total", "virtual", "swap", "swap_io", "disk",
  // "disk_io", "interface", "service", "process", "uptime", "user".
  std::string source;
  // Filter expressions, "none" when not given.
  std::string warning = "none";
  std::string critical = "none";
  // What the check is about, for a source that lists several things: the NCPA
  // name of a disk (disk/logical/<subject>, disk/physical/<subject>) or an interface, or the
  // check_memory row (`type`) that judges memory/virtual off Windows. Empty
  // otherwise.
  std::string subject;
};

// Bind the thresholds of a check request on `path`. False, with `error` set to
// the line to answer with UNKNOWN, when NCPA would not accept the range
// (kImproperRange) or when no check can judge it the way NCPA means it: a
// threshold on a node no check measures (system/time), or on a value NCPA
// changes first (an `aggregate` other than avg, `delta` where the collector
// measures no rate). A request without
// thresholds always binds; one on a node the tree does not serve binds too,
// and resolves to a missing node later.
bool bind_check(const std::vector<std::string> &path, const request_options &opts, bound_check &out, std::string &error, platform os = native_platform);

// An NCPA range as a filter expression on the keyword `s` names, "none" for
// an empty range. NCPA's ":10" alerts where "10" does (outside 0..10), so it
// is passed on as "10". `factor` multiplies every bound first: a byte value
// is compared after `units` scaled it, and the check compares bytes. `whole`
// rounds every bound to a whole number, and `suffix` is appended to it ("B"
// on a keyword that reads a bare number as a percentage); a bound then has to
// be a plain number, as NCPA's float(warning) wants.
bool range_expression(const std::string &range, const modern_filter::shorthand::spec &s, double factor, std::string &out,
                      const std::string &suffix = std::string(), bool whole = false);

// The query answering `source`, with the thresholds of `check` when it is
// bound to that source. `select` narrows what the check lists: the filter
// expression a disk or interface check, the processes or the services of the
// request are selected by; empty lists everything.
query source_query(const std::string &source, const bound_check *check, const std::string &select = std::string(), platform os = native_platform);

// What check_process is asked to list for the processes node.
struct process_scope {
  // The paths and command lines, which a walk shows and a check does not.
  bool details = true;
  // The owners' names; looking them up can be slow.
  bool owner = true;
  // The CPU use over the last second (delta=true).
  bool cpu = true;
  // Goes into the separators between the fields and the processes. Any user
  // picks the name and command line of their processes, so a separator they
  // know could be put in one, to forge a path or a whole process.
  std::string token;
};
query process_query(const bound_check *check, const std::string &select, const process_scope &scope, platform os = native_platform);

// The top-level node `name` (cpu, memory, disk, interface, services,
// processes, system or user), built from the
// checks and facts it is answered from. Null when `name` is none of them.
// `status` is the return code of the query `check` is bound to (0 when there
// is none). A query that does not answer with the list it asked for leaves
// its part of the node out; a check bound to it is UNKNOWN with the check's
// own message, in `error`.
node_ptr build_section(const std::string &name, const tree_sources &src, const bound_check *check, int &status, std::string &error);

// The root: the built-in nodes. The `plugins` node is not part of it;
// the controller answers that one.
node_ptr build_root(const tree_sources &src);

// The names under NCPA's root, in its order, plugins included (the controller
// adds that one).
const std::vector<std::string> &root_section_names();

// The node builders, from the messages the queries answer with, split out so
// they can be tested on their own. False when the message is not the list the
// query asked for.
bool parse_cpu(const std::string &message, node_ptr &out);
// memory/swap: the bytes swapped in and out since boot, where there is a check
// that counts them.
struct swap_totals {
  double in = 0, out = 0;
};
bool parse_swap_io(const std::string &message, swap_totals &out);
bool parse_memory(const std::string &name, const std::string &message, node_ptr &out, const swap_totals *swapped = nullptr);
bool parse_uptime(const std::string &message, double &seconds);
bool parse_users(const std::string &message, std::vector<std::string> &users);
// disk: one row of check_drivesize. Counts are bytes; the inode counts are
// left at -1 where the platform has none (Windows).
struct disk_row {
  std::string drive;
  std::string device;
  std::string filesystem;
  double size = 0, used = 0, free = 0;
  double inodes = -1, inodes_used = -1, inodes_free = -1;
  // From the storage.volumes facts; empty and 0 where they have none.
  std::string opts;
  long long max_file_length = 0, max_path_length = 0;
};
bool parse_disks(const std::string &message, std::vector<disk_row> &rows, platform os = native_platform);

// A counter since boot and what it grew by per second, as the collector
// measured it.
struct counter {
  double total = 0, rate = 0;
};

// disk/physical: one row of check_disk_io. The times are milliseconds, without
// a rate; the busy time is -1 where the platform does not count it.
struct disk_io_row {
  std::string name;
  counter read_bytes, write_bytes, reads, writes;
  double read_ms = 0, write_ms = 0, busy_ms = -1;
};
bool parse_disk_io(const std::string &message, std::vector<disk_io_row> &rows);
// Fill in what the facts know of each disk. The options are psutil's: on
// Windows it writes `readonly` beside `ro`, and the drive type last.
void add_volume_facts(std::vector<disk_row> &rows, const volume_map &volumes, platform os = native_platform);
node_ptr build_disk(const std::vector<disk_row> &rows, const std::vector<disk_io_row> &physical = std::vector<disk_io_row>());
// NCPA's name for a mount point: every run of / and \ becomes |, so "/" is
// "|", "/var/lib" is "|var|lib" and "C:\" is "C:|".
std::string disk_name(const std::string &drive);
// NCPA's exclude_fs_types default, and whether it leaves a file system of
// this type out ("fuse.lxcfs" is matched as "fuse").
const std::vector<std::string> &excluded_filesystems();
bool excluded_filesystem(const std::string &filesystem);

// interface: one row of check_network.
struct interface_row {
  // id is check_network's name, name the one NCPA gives it.
  std::string id, name;
  counter sent, received, sent_packets, received_packets, rx_errors, tx_errors, rx_dropped, tx_dropped;
  std::string link_status;
};
bool parse_interfaces(const std::string &message, std::vector<interface_row> &rows, platform os = native_platform);
node_ptr build_interface(const std::vector<interface_row> &rows);
// NCPA's status of an interface: 0 up, 2 down, 3 when it is not known.
long long interface_status(const std::string &link_status);

// services: each service and whether NCPA would call it running or stopped.
typedef std::vector<std::pair<std::string, std::string> > service_states;
bool parse_services(const std::string &message, service_states &out, platform os = native_platform);
// The check_service filter selecting the services a request names (service=,
// with match= search or regex), and the critical expression for the states it
// asks for (status=, running when not given). False with `error` set for what
// cannot be expressed.
bool service_selection(const request_params &params, std::string &select, std::string &critical, std::string &error, platform os = native_platform);
node_ptr build_services(const service_states &services, const request_params &params, int status);

// processes: one row of check_process.
struct process_row {
  std::string name;
  long long pid = 0;
  std::string exe;
  // Empty when it was not asked for.
  std::string username;
  std::string cmd;
  // Percent of every core and of the installed memory, and bytes. Absent when
  // the check could not read them.
  boost::optional<double> cpu_percent, mem_percent, mem_vms, mem_rss;
};
// `scope` is what the query was made with. count, when given, is
// check_process's own count of the processes.
bool parse_processes(const std::string &message, std::vector<process_row> &rows, platform os = native_platform, std::size_t *count = nullptr,
                     const process_scope &scope = process_scope());
// The check_process filter selecting the processes a request asks for: name=,
// exe=, username= and cmd= (with match= search or regex), and the lowest
// cpu_percent=, mem_percent=, mem_rss= and mem_vms=, the last two in `units`.
// False with `error` set for what cannot be expressed.
bool process_selection(const request_params &params, std::string &select, std::string &error, const std::string &units = std::string(),
                       platform os = native_platform);
// A check reports `count` (rows.size() when negative), not the rows.
node_ptr build_processes(const std::vector<process_row> &rows, const request_params &params, platform os = native_platform, long long count = -1);

node_ptr build_system(const os_facts &os, const std::string &host_name, const tree_options &options, double now, const double *uptime);
node_ptr build_user(const std::vector<std::string> &users);

// Whether `name` is a per-core row of check_cpu, and which core. Linux spells
// them `core_0`, Windows `core 0`, and the Windows PDH reader has named them by
// bare number (`0`); the aggregate row is `total`.
bool core_index(const std::string &name, long &index);

}  // namespace ncpa
