// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <nscapi/protobuf/command.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <string>
#include <utility>
#include <vector>

// check_oom: processes the kernel's OOM killer has killed.
//
// The kernel counts them since boot for anyone to read (oom_kill in
// /proc/vmstat), but says when and which only in its log, which an
// unprivileged agent often may not read. So the time comes from watching the
// counter (kill_watch), and the log is used for names and exact times where
// it can be read.
namespace oom_check {

// Times are seconds since boot (CLOCK_MONOTONIC), so a clock step moves nothing
// in or out of the window. The kernel stamps its log with a clock of its own
// that NTP does not adjust: after months of uptime the two can be minutes apart.

// The longest window the check takes, and so the history kill_watch keeps.
const long long max_window = 24 * 60 * 60;

// When the kill counter was seen to grow. Fed by whoever reads the counter:
// the module at load, every metrics round and the check itself. Keeps at most
// one entry a minute for max_window.
class kill_watch {
 public:
  struct increase {
    long long after;  // the last reading without them: none is older than this
    long long first;  // when the entry's first kill was seen
    long long last;   // when its last one was
    long long kills;
  };
  struct state {
    bool started = false;
    long long since = 0;  // when the watch began: older kills were not seen
    std::vector<increase> increases;
  };

  void observe(long long total, long long now);
  state get() const;

 private:
  mutable std::mutex mutex_;
  bool started_ = false;
  long long since_ = 0;
  long long total_ = 0;
  long long last_reading_ = 0;
  std::deque<increase> increases_;
};

struct log_kill {
  long long at = 0;
  long long pid = 0;
  std::string process;
};

// One /dev/kmsg record (`3,1234,5678901,-;Out of memory: Killed process 42
// (java) total-vm:...`). False for anything but the kernel's own report of a
// kill.
bool parse_kmsg_record(const std::string &record, log_kill &out);

struct reading {
  std::string unavailable;  // why there is no count; empty when there is one
  long long total = 0;
  long long now = 0;
  // The kills still in the kernel log, oldest first. Only read when the
  // count is not 0.
  bool log_readable = false;
  std::vector<log_kill> log;
};

struct filter_obj {
  long long recent = 0;
  long long since_boot = 0;
  long long undated = 0;
  std::string window;
  std::string victims;
  bool log_readable = false;

  long long get_recent() const { return recent; }
  long long get_since_boot() const { return since_boot; }
  long long get_undated() const { return undated; }
  std::string get_window() const { return window; }
  std::string get_victims() const { return victims; }
  std::string get_message() const;
  std::string show() const { return get_message(); }
};

// What a reading and the watch say about the last `window` seconds.
filter_obj evaluate(const reading &data, const kill_watch::state &watched, long long window);

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler();
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter_type;

// Testable core: `read` is called once the options have parsed.
void check_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, kill_watch &watch,
                const std::function<reading()> &read);

// Live check.
void check_oom(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, kill_watch &watch);

// The platform reader (oom_source_<platform>.cpp): the count, and the kernel
// log when there is something to look up in it and `with_log` asks for it.
reading read_oom(bool with_log);

}  // namespace oom_check
