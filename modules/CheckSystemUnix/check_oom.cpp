// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_oom.h"

#include <algorithm>
#include <boost/program_options.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <str/format.hpp>
#include <str/no_locale.hpp>

namespace po = boost::program_options;

namespace oom_check {

// --- watching the counter ----------------------------------------------------

void kill_watch::observe(const long long total, const long long now) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (!started_) {
    started_ = true;
    since_ = now;
    total_ = total;
    last_reading_ = now;
    return;
  }
  const long long after = last_reading_;
  // Two callers may have read in one order and got here in the other.
  last_reading_ = std::max(last_reading_, now);
  if (total <= total_) return;
  const long long kills = total - total_;
  total_ = total;
  if (!increases_.empty() && now - increases_.back().first < 60) {
    increases_.back().last = std::max(increases_.back().last, now);
    increases_.back().kills += kills;
  } else {
    increases_.push_back({after, now, now, kills});
  }
  while (now - increases_.front().last > max_window) increases_.pop_front();
}

kill_watch::state kill_watch::get() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  state out;
  out.started = started_;
  out.since = since_;
  out.increases.assign(increases_.begin(), increases_.end());
  return out;
}

// --- the kernel log ----------------------------------------------------------

bool parse_kmsg_record(const std::string &record, log_kill &out) {
  // "<facility * 8 + level>,<sequence>,<microseconds>,<flags>;<text>\n KEY=value\n"
  const std::string::size_type semi = record.find(';');
  if (semi == std::string::npos) return false;
  const std::string::size_type seq = record.find(',');
  if (seq == std::string::npos || seq > semi) return false;
  const std::string::size_type stamp = record.find(',', seq + 1);
  if (stamp == std::string::npos || stamp > semi) return false;
  const std::string::size_type stamp_end = std::min(record.find(',', stamp + 1), semi);
  unsigned long long priority = 0, microseconds = 0;
  if (!str::no_locale::parse_unsigned(record.substr(0, seq), priority)) return false;
  if (!str::no_locale::parse_unsigned(record.substr(stamp + 1, stamp_end - stamp - 1), microseconds)) return false;
  // Facility 0 is the kernel; anything written to /dev/kmsg has another.
  if (priority >> 3 != 0) return false;

  // "Out of memory: Killed process 42 (java) total-vm:1234kB, ...", "Memory
  // cgroup out of memory: Killed process ...", or without the lead-in before
  // Linux 5.0. The name is the process's own choice and may hold anything,
  // brackets included, so it ends where the kernel's own text takes over.
  const std::string text = record.substr(semi + 1, record.find('\n', semi) - semi - 1);
  const std::string marker = "Killed process ";
  const std::string::size_type start = text.find(marker);
  if (start == std::string::npos) return false;
  const std::string::size_type pid = start + marker.size();
  const std::string::size_type pid_end = text.find_first_not_of("0123456789", pid);
  if (pid_end == std::string::npos) return false;
  unsigned long long id = 0;
  if (!str::no_locale::parse_unsigned(text.substr(pid, pid_end - pid), id)) return false;
  const std::string::size_type open = text.find('(', pid_end);
  const std::string::size_type close = text.rfind(") total-vm:");
  if (open == std::string::npos || close == std::string::npos || close < open) return false;

  out.at = static_cast<long long>(microseconds / 1000000);
  out.pid = static_cast<long long>(id);
  out.process = text.substr(open + 1, close - open - 1);
  // It ends up in the message, where a | would start the performance data.
  std::replace(out.process.begin(), out.process.end(), '|', '_');
  return true;
}

// --- the verdict -------------------------------------------------------------

filter_obj evaluate(const reading &data, const kill_watch::state &watched, const long long window) {
  const long long start = data.now - window;
  const std::size_t max_victims = 10;

  long long logged = 0, seen = 0, seen_recent = 0, seen_within = 0;
  for (const log_kill &k : data.log) {
    if (k.at >= start) logged++;
  }
  for (const kill_watch::increase &i : watched.increases) {
    seen += i.kills;
    if (i.last >= start) seen_recent += i.kills;
    if (i.after >= start) seen_within += i.kills;
  }
  const long long in_log = static_cast<long long>(data.log.size());

  filter_obj out;
  out.since_boot = data.total;
  out.log_readable = data.log_readable;
  if (start <= 0) {
    // Booted inside the window: every kill is in it.
    out.recent = data.total;
  } else if (in_log >= data.total) {
    // The log has them all, each with its time. Its clock drifts from ours, so
    // one it puts before the window still counts when the watch knows better.
    out.recent = std::max(logged, seen_within);
  } else {
    out.recent = std::max(logged, seen_recent);
    // Kills from before the watch began that the log does not have either:
    // they may or may not be in the window. Once the watch covers the whole
    // window they cannot be.
    if (!watched.started || watched.since > start) out.undated = std::max(0LL, data.total - std::max(in_log, seen));
  }

  // The newest first, as the ones an operator wants to see. The log is in order,
  // so the recent kills are its last ones.
  const std::size_t victims = static_cast<std::size_t>(std::min(out.recent, in_log));
  for (std::size_t i = 0; i < victims && i < max_victims; i++) {
    const log_kill &k = data.log[data.log.size() - 1 - i];
    str::format::append_list(out.victims, k.process + " (" + std::to_string(k.pid) + ")");
  }
  if (victims > max_victims) str::format::append_list(out.victims, std::string("..."));
  return out;
}

std::string filter_obj::get_message() const {
  std::string out;
  if (recent > 0) {
    out = std::to_string(recent) + " process(es) killed by the OOM killer in the last " + window;
    if (!victims.empty()) {
      out += ": " + victims;
    } else if (!log_readable) {
      out += " (the kernel log, which has their names, cannot be read)";
    }
  } else {
    out = "no process killed by the OOM killer in the last " + window;
    if (since_boot > 0) out += ", " + std::to_string(since_boot) + " since boot";
  }
  if (undated > 0) out += ", " + std::to_string(undated) + " at an unknown time before the agent started";
  return out;
}

// --- the check ---------------------------------------------------------------

filter_obj_handler::filter_obj_handler() {
  registry_.add_int_var("recent", &filter_obj::get_recent, "Number of processes the OOM killer killed within the window")
      .add_int_perf("", "", "_recent")
      .add_int_var("since_boot", &filter_obj::get_since_boot, "Number of processes the OOM killer has killed since the machine booted")
      .add_int_perf("", "", "_since_boot")
      .add_int_var("undated", &filter_obj::get_undated,
                   "Number of kills from before the agent started that may or may not be within the window, as the kernel log does not say when they "
                   "were (0 once the agent has run for the whole window)")
      .add_int_perf("", "", "_undated");
  registry_.add_string_var("window", &filter_obj::get_window, "The window, as given")
      .add_string_var("victims", &filter_obj::get_victims,
                      "The processes killed within the window, newest first, as name (pid) and at most ten; empty when there are none or the kernel log "
                      "cannot be read")
      .add_string_var("message", &filter_obj::get_message, "Full status sentence");
}

void check_from(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, kill_watch &watch,
                const std::function<reading()> &read) {
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);

  filter_type filter;
  std::string window = "1h";
  filter_helper.add_options("recent > 0", "", "", filter.get_filter_syntax(), "ignored");
  filter_helper.add_short_threshold("recent", modern_filter::shorthand::above, modern_filter::shorthand::unit_plain, "0", "");
  filter_helper.add_syntax("${status}: ${list}", "${message}", "oom", "", "");
  filter_helper.set_default_perf_config("extra(recent;since_boot)");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("window", po::value<std::string>(&window)->default_value("1h"),
     "How far back a kill counts as recent, e.g. 15m or 1h; at most 24h. Make it at least as long as the time between two checks.")
    ;
  // clang-format on

  if (!filter_helper.parse_options()) return;
  long long seconds = 0;
  try {
    seconds = str::format::stox_as_time_sec<long long>(window, "s");
  } catch (const std::exception &e) {
    return nscapi::protobuf::functions::set_response_bad(*response, "Invalid window '" + window + "': " + e.what());
  }
  if (seconds < 1 || seconds > max_window) {
    return nscapi::protobuf::functions::set_response_bad(*response, "Invalid window '" + window + "': it must be between 1s and 24h");
  }
  if (!filter_helper.build_filter(filter)) return;

  const reading now = read();
  if (!now.unavailable.empty()) return nscapi::protobuf::functions::set_response_bad(*response, now.unavailable);
  watch.observe(now.total, now.now);

  const auto record = std::make_shared<filter_obj>(evaluate(now, watch.get(), seconds));
  record->window = window;
  filter.match(record);
  filter_helper.post_process(filter);
}

void check_oom(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, kill_watch &watch) {
  check_from(request, response, watch, []() { return read_oom(true); });
}

}  // namespace oom_check
