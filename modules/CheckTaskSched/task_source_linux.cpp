// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// check_tasksched on Linux: the system manager's timers, read through
// systemctl. One `systemctl show` over every timer and one over the services
// they activate, whatever the number of timers (batched by 128 names).

#include <sys/stat.h>
#include <time.h>

#include <algorithm>
#include <ctime>
#include <nsclient/nsclient_exception.hpp>
#include <parsers/helpers.hpp>
#include <process/exec_command.hpp>
#include <set>
#include <str/format.hpp>

#include "systemd_timers.hpp"
#include "task_facts.hpp"
#include "task_source.hpp"

namespace po = boost::program_options;

namespace {

const char *const folder_name = "system";

[[noreturn]] void not_on_linux(const std::string &keyword) {
  throw nsclient::nsclient_exception(keyword + " is not available on Linux: systemd keeps no such property for a timer");
}

struct timer_filter_obj : public tasksched_filter::filter_obj {
  systemd_timers::timer t;

  explicit timer_filter_obj(systemd_timers::timer timer) : t(std::move(timer)) {}

  bool is_new() override { return true; }
  std::string show() override { return t.unit; }

  std::string get_folder() override { return folder_name; }
  std::string get_title() override { return systemd_timers::title_of(t); }
  std::string get_uri() override { return t.unit; }

  std::string get_account_name() override { not_on_linux("account_name"); }
  std::string get_application_name() override { return t.application; }
  std::string get_comment() override { return t.description; }
  std::string get_creator() override { not_on_linux("creator"); }
  std::string get_parameters() override { return t.parameters; }
  std::string get_working_directory() override { return t.working_directory; }

  long long get_exit_code() override { return systemd_timers::exit_code_of(t); }
  long long get_flags() override { not_on_linux("flags"); }
  long long get_max_run_time() override { not_on_linux("max_run_time"); }
  long long get_priority() override { not_on_linux("priority"); }

  long long is_enabled() override { return systemd_timers::is_enabled(t) ? 1 : 0; }
  long long get_status() override { return systemd_timers::status_of(t); }
  std::string get_status_s() override { return systemd_timers::status_name(get_status()); }
  long long get_most_recent_run_time() override { return t.last_trigger; }
  std::string get_most_recent_run_time_s() override { return str::format::format_date(static_cast<std::time_t>(t.last_trigger)); }
  bool get_has_run() override { return t.last_trigger != 0; }
  long long get_next_run_time() override { return t.next_elapse; }
  std::string get_next_run_time_s() override { return t.next_elapse == 0 ? "none" : str::format::format_date(static_cast<std::time_t>(t.next_elapse)); }
  long long get_number_of_missed_runs() override { not_on_linux("number_of_missed_runs"); }
  long long get_last_run_age() override {
    if (!get_has_run()) return -1;
    return parsers::where::constants::get_now() - t.last_trigger;
  }

  bool get_hidden() override { return t.transient; }
  std::string get_result() override { return t.service_result; }
  long long get_duration() override { return systemd_timers::duration_of(t, parsers::where::constants::get_now()); }
};

// systemctl in the C locale and UTC, so its timestamps parse the same on
// every host. Any failure throws: a timer list that could not be read must
// not look like a host without timers.
std::string systemctl(const std::vector<std::string> &args) {
  std::vector<std::string> argv = {"env", "TZ=UTC", "LC_ALL=C", "systemctl", "--no-pager"};
  argv.insert(argv.end(), args.begin(), args.end());
  const system_exec::exec_result r = system_exec::run(argv, 30000, 16 * 1024 * 1024, true);
  std::string what = "systemctl " + (args.empty() ? std::string() : args.front());
  if (!r.started) throw nsclient::nsclient_exception("Failed to run " + what + ": " + r.failure);
  if (r.timed_out) throw nsclient::nsclient_exception(what + " did not answer within 30 seconds");
  if (r.output_failed) throw nsclient::nsclient_exception("Failed to read the output of " + what + ": " + r.failure);
  if (r.exit_code != 0) {
    std::string detail = r.error_output;
    while (!detail.empty() && (detail.back() == '\n' || detail.back() == '\r')) detail.pop_back();
    throw nsclient::nsclient_exception(what + " failed (exit " + std::to_string(r.exit_code) + ")" + (detail.empty() ? "" : ": " + detail));
  }
  return r.output;
}

std::string show_batched(const std::vector<std::string> &units, const std::string &properties) {
  std::string output;
  for (std::size_t begin = 0; begin < units.size(); begin += 128) {
    const std::size_t end = std::min(begin + 128, units.size());
    std::vector<std::string> args = {"show", "--property=" + properties, "--"};
    args.insert(args.end(), units.begin() + begin, units.begin() + end);
    output += systemctl(args);
    output += "\n";
  }
  return output;
}

// sd_booted(): the system manager is systemd. Without it there are no timers
// to read, which is the documented empty result rather than an error.
bool systemd_running() {
  struct stat st{};
  return lstat("/run/systemd/system", &st) == 0 && S_ISDIR(st.st_mode);
}

long long monotonic_seconds() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<long long>(ts.tv_sec);
}

std::vector<systemd_timers::timer> read_timers(const bool include_transient) {
  if (!systemd_running()) return {};
  // Loaded timers (running, stopped, transient) and installed ones that are
  // not loaded (a disabled timer usually is not).
  std::set<std::string> names;
  for (const auto &n : systemd_timers::parse_unit_names(systemctl({"list-units", "--type=timer", "--all", "--no-legend", "--plain"}))) names.insert(n);
  for (const auto &n : systemd_timers::parse_unit_names(systemctl({"list-unit-files", "--type=timer", "--no-legend"}))) names.insert(n);
  if (names.empty()) return {};

  const std::vector<std::string> units(names.begin(), names.end());
  auto timers = systemd_timers::parse_timers(show_batched(units, systemd_timers::timer_properties()), std::time(nullptr), monotonic_seconds());
  if (!include_transient) timers.erase(std::remove_if(timers.begin(), timers.end(), [](const systemd_timers::timer &t) { return t.transient; }), timers.end());

  std::set<std::string> services;
  for (const auto &t : timers)
    if (!t.service.empty()) services.insert(t.service);
  if (!services.empty())
    systemd_timers::attach_services(timers, show_batched(std::vector<std::string>(services.begin(), services.end()), systemd_timers::service_properties()));
  return timers;
}

}  // namespace

bool tasksched_filter::status_from_name(filter_obj *, const std::string &name, long long &value) { return systemd_timers::status_value(name, value); }

void task_source::add_options(po::options_description &desc, options &opts) {
  // clang-format off
  desc.add_options()
    ("folder", po::value<std::string>(&opts.folder), "Which timers to read. Only 'system' (the system manager's timers, the default) on Linux.")
    ("recursive", po::value<bool>(&opts.recursive), "Accepted for portability; timers have no subfolders on Linux.")
    ("hidden", po::value<bool>(&opts.hidden)->implicit_value(true), "Include transient timers (systemd-run --on-*), which come and go with their job.")
    ;
  // clang-format on
}

void task_source::visit(const options &opts, const visitor &consume) {
  if (!opts.folder.empty() && opts.folder != folder_name)
    throw nsclient::nsclient_exception("folder=" + opts.folder + ": only the system manager's timers (folder=system) are read on Linux");
  try {
    for (auto &t : read_timers(opts.hidden)) consume(std::make_shared<timer_filter_obj>(std::move(t)));
  } catch (const nsclient::nsclient_exception &) {
    throw;
  } catch (const std::exception &e) {
    throw nsclient::nsclient_exception(e.what());
  }
}

std::string task_source::default_perf_config() { return "extra(task_status)"; }
// ExecMainStatus is the main process's: a service that failed before or
// without it (ExecStartPre=, a start limit, a timeout) reads exit_code 0.
std::string task_source::default_warning() { return "exit_code != 0 or task_status = 'failed'"; }
std::string task_source::default_detail_syntax() { return "${folder}/${title}: ${task_status} (${result}, exit_code ${exit_code})"; }

std::vector<task_facts::task> task_facts::gather() {
  std::vector<task> tasks;
  for (const auto &t : read_timers(true)) {
    task row;
    row.id = t.unit;
    row.name = systemd_timers::title_of(t);
    row.folder = folder_name;
    row.enabled = systemd_timers::is_enabled(t);
    row.hidden = t.transient ? 1 : 0;
    tasks.push_back(row);
  }
  return tasks;
}
