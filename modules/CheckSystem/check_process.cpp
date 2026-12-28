// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "check_process.hpp"

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <boost/optional.hpp>
#include <cctype>
#include <check/check_mk_format.hpp>
#include <map>
#include <nscapi/protobuf/functions_query.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/filter/realtime_helper.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <parsers/where/node.hpp>
#include <str/no_locale.hpp>
#include <str/utf8.hpp>
#include <str/xtos.hpp>
#include <string>
#include <win/processes.hpp>
#include <win/windows.hpp>
// tlhelp32.h depends on windows.h types, so it must follow win/windows.hpp.
#include <tlhelp32.h>

namespace check_proc_filter {
typedef win_list_processes::process_info filter_obj;

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj>> native_context;
struct filter_obj_handler : public native_context {
  filter_obj_handler();
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter;

parsers::where::node_type parse_state(std::shared_ptr<filter_obj> object, parsers::where::evaluation_context context, parsers::where::node_type subject) {
  return parsers::where::factory::create_int(filter_obj::parse_state(subject->get_string_value(context)));
}

filter_obj_handler::filter_obj_handler() {
  static const parsers::where::value_type type_custom_state = parsers::where::type_custom_int_1;
  static const parsers::where::value_type type_custom_start_type = parsers::where::type_custom_int_2;

  registry_.add_string_var("filename", &filter_obj::get_filename, "Name of process (with path)")
      .add_string_var("exe", &filter_obj::get_exe, "The name of the executable")
      .add_string_var("error", &filter_obj::get_error, "Any error messages associated with fetching info")
      .add_string_var("command_line", &filter_obj::get_command_line, "Command line of process (not always available)")
      .add_string_var("username", &filter_obj::get_username,
                      "Process owner as DOMAIN\\name (empty unless resolve-owner=true, or when the token cannot be read)")
      .add_string_var("uid", &filter_obj::get_uid, "Process owner SID, the Windows analogue of a Unix uid (empty unless resolve-owner=true)")
      .add_string_var("legacy_state", &filter_obj::get_legacy_state_s, "Get process status (for legacy use via check_nt only)");
  registry_.add_int_var("pid", &filter_obj::get_pid, "Process id")
      .add_int_var("started", parsers::where::type_bool, &filter_obj::get_started, "Process is started")
      .add_int_var("hung", parsers::where::type_bool, &filter_obj::get_hung, "Process is hung")
      .add_int_var("stopped", parsers::where::type_bool, &filter_obj::get_stopped, "Process is stopped")
      .add_int_var("new", parsers::where::type_bool, &filter_obj::get_is_new, "Process is new (can inly be used for real-time filters)");
  registry_.add_int_var("limited", parsers::where::type_bool, &filter_obj::get_limited,
                        "The process could only be opened with limited query rights (protected processes such as csrss.exe or MsMpEng.exe, and other "
                        "users' processes when the agent is unprivileged): command_line is empty and any counter Windows refused reads unknown");

  // The counters below are optional numbers: a group describe_pid() could not
  // read (see process_info::has_memory and friends) renders "unknown", never
  // satisfies a threshold and emits no perf data, rather than a 0 that looks
  // like a reading. Perf data is unchanged for everything that was read.
  // clang-format off
  registry_.add_optional_int_var("handles", [](auto obj) { return boost::make_optional(obj->has_handles, obj->get_handleCount()); }, "unknown", "Number of handles")
      .add_int_perf("", "", " handle count")
      .add_optional_int_var("gdi_handles", [](auto obj) { return boost::make_optional(obj->has_gui_handles, obj->get_gdiHandleCount()); }, "unknown", "Number of GDI handles")
      .add_int_perf("", "", " GDI handle count")
      .add_optional_int_var("user_handles", [](auto obj) { return boost::make_optional(obj->has_gui_handles, obj->get_userHandleCount()); }, "unknown", "Number of USER handles")
      .add_int_perf("", "", " USER handle count");
  registry_.add_int_legacy()
    ("thread_count", [](auto obj, auto context) {return obj->get_threadCount(); }, "Number of threads").add_perf("", "", " threads");
  registry_.add_optional_int_var("peak_virtual", parsers::where::type_size, [](auto obj) { return boost::make_optional(obj->has_memory, obj->get_PeakVirtualSize()); }, "unknown", "Peak virtual size in bytes (g,m,k,b)")
      .add_scaled_byte_perf(std::string(""), " pv_size")
      .add_optional_int_var("virtual", parsers::where::type_size, [](auto obj) { return boost::make_optional(obj->has_memory, obj->get_VirtualSize()); }, "unknown", "Virtual size in bytes (g,m,k,b)")
      .add_scaled_byte_perf(std::string(""), " v_size")
      .add_optional_int_var("page_fault", [](auto obj) { return boost::make_optional(obj->has_memory, obj->get_PageFaultCount()); }, "unknown", "Page fault count")
      .add_int_perf("", "", " pf_count")
      .add_optional_int_var("peak_working_set", parsers::where::type_size, [](auto obj) { return boost::make_optional(obj->has_memory, obj->get_PeakWorkingSetSize()); }, "unknown", "Peak working set in bytes (g,m,k,b)")
      .add_scaled_byte_perf(std::string(""), " pws_size")
      .add_optional_int_var("working_set", parsers::where::type_size, [](auto obj) { return boost::make_optional(obj->has_memory, obj->get_WorkingSetSize()); }, "unknown", "Working set in bytes (g,m,k,b)")
      .add_scaled_byte_perf(std::string(""), " ws_size")
      .add_optional_int_var("rss", parsers::where::type_size, [](auto obj) { return boost::make_optional(obj->has_memory, obj->get_WorkingSetSize()); }, "unknown", "Resident set size; alias for working_set (g,m,k,b)")
      .add_scaled_byte_perf(std::string(""), " rss")
      .add_optional_int_var("working_set_pct", [](auto obj) { return boost::make_optional(obj->has_memory, obj->get_working_set_pct()); }, "unknown", "Working set as a percentage of total physical RAM")
      .add_int_perf("%", "", " ws_pct")
      .add_optional_float_var("memory_pct", [](auto obj) { return boost::make_optional(obj->has_memory && obj->total_physical_memory != 0, obj->get_memory_pct()); }, [](auto obj) { return str::no_locale::fixed(obj->get_memory_pct(), 2); }, "unknown", "Resident memory as a percentage of the installed memory, with two decimals")
      .add_float_perf("%", "", " mem_pct")
      .add_optional_int_var("peak_pagefile", parsers::where::type_size, [](auto obj) { return boost::make_optional(obj->has_memory, obj->get_PeakPageFileUsage()); }, "unknown", "Peak page file use in bytes (g,m,k,b)")
      .add_scaled_byte_perf(std::string(""), " ppf_use")
      .add_optional_int_var("pagefile", parsers::where::type_size, [](auto obj) { return boost::make_optional(obj->has_memory, obj->get_PageFileUsage()); }, "unknown", "Page file usage in bytes (g,m,k,b)")
      .add_scaled_byte_perf(std::string(""), " pf_use")
      .add_optional_int_var("pagefile_pct", [](auto obj) { return boost::make_optional(obj->has_memory, obj->get_pagefile_pct()); }, "unknown", "Page file usage as a percentage of the system commit limit")
      .add_int_perf("%", "", " pf_pct");

  // creation is read together with the CPU times (GetProcessTimes), so it is
  // unknown exactly when they are: an unread creation time rendered as 1970
  // made "creation < -7d" fire on every protected process.
  registry_.add_optional_int_var("creation", parsers::where::type_date, [](auto obj) { return boost::make_optional(obj->has_times, obj->get_creation_time()); }, "unknown", "Creation time")
      .add_int_perf("", "", " creation")
      .add_optional_int_var("kernel", [](auto obj) { return boost::make_optional(obj->has_times, obj->get_kernel_time()); }, "unknown", "Kernel CPU time: cumulative seconds, or % of total CPU with delta=true")
      .add_int_perf("", "", " kernel")
      .add_optional_int_var("user", [](auto obj) { return boost::make_optional(obj->has_times, obj->get_user_time()); }, "unknown", "User CPU time: cumulative seconds, or % of total CPU with delta=true")
      .add_int_perf("", "", " user")
      .add_optional_int_var("time", [](auto obj) { return boost::make_optional(obj->has_times, obj->get_total_time()); }, "unknown", "User+kernel CPU time: cumulative seconds, or % of total CPU with delta=true")
      .add_int_perf("", "", " total")
      .add_optional_float_var("cpu_pct", [](auto obj) { return boost::make_optional(obj->has_times && obj->has_cpu_share, obj->get_cpu_pct()); }, [](auto obj) { return str::no_locale::fixed(obj->get_cpu_pct(), 2); }, "unknown", "CPU use over the last second as a percentage of every core, with two decimals; unknown unless delta=true")
      .add_float_perf("%", "", " cpu_pct");

  registry_.add_int_legacy()
    ("state", type_custom_state, [](auto obj, auto context) {return obj->get_state_i(); }, "The current state (started, stopped, hung); 'running' is accepted as a synonym for started").add_perf("", "", " state")
    ;
  // clang-format on

  registry_.add_human_string("state", &filter_obj::get_state_s, "The current state (started, stopped, hung)");
  registry_.add_human_string_context("peak_virtual", &filter_obj::get_PeakVirtualSize_human, "");
  registry_.add_human_string_context("virtual", &filter_obj::get_VirtualSize_human, "");
  registry_.add_human_string_context("peak_working_set", &filter_obj::get_PeakWorkingSetSize_human, "");
  registry_.add_human_string_context("working_set", &filter_obj::get_WorkingSetSize_human, "");
  registry_.add_human_string_context("rss", &filter_obj::get_WorkingSetSize_human, "");
  registry_.add_human_string_context("peak_pagefile", &filter_obj::get_PeakPageFileUsage_human, "");
  registry_.add_human_string_context("pagefile", &filter_obj::get_PageFileUsage_human, "");

  registry_.add_converter(type_custom_state, &parse_state);
}

}  // namespace check_proc_filter

class NSC_error : public win_list_processes::error_reporter {
  void report_error(std::string error) { NSC_LOG_ERROR(error); }
  void report_warning(std::string error) { NSC_LOG_MESSAGE(error); }
  void report_debug(std::string error) { NSC_DEBUG_MSG_STD(error); }
};

namespace process_checks {

namespace realtime {

struct transient_data {
  win_list_processes::process_list list;

  transient_data(win_list_processes::process_list list) : list(list) {}
  const transient_data &operator=(const transient_data &other) {
    list = other.list;
    return *this;
  }

  std::string to_string() const { return str::xtos(list.size()) + " processes"; }
};

struct runtime_data {
  typedef check_proc_filter::filter filter_type;
  typedef std::shared_ptr<transient_data> transient_data_type;

  std::list<std::string> checks;
  bool has_check_all;

  runtime_data() : has_check_all(false) {}
  void boot() {}
  void touch(boost::posix_time::ptime now) {}
  bool has_changed(transient_data_type) const { return true; }
  modern_filter::match_result process_item(filter_type &filter, transient_data_type);
  void add(const std::string &data);
};

struct proc_filter_helper_wrapper {
  typedef parsers::where::realtime_filter_helper<runtime_data, filters::proc::filter_config_object> proc_filter_helper;
  proc_filter_helper helper;

  proc_filter_helper_wrapper(nscapi::core_wrapper *core, int plugin_id) : helper(core, plugin_id) {}
};

void runtime_data::add(const std::string &data) {
  if (data == "*") {
    has_check_all = true;
  } else {
    checks.push_back(data);
  }
}

bool process_name_matches_any(const std::list<std::string> &names, const std::string &candidate) {
  return std::any_of(names.begin(), names.end(), [&candidate](const std::string &name) { return boost::algorithm::iequals(name, candidate); });
}

modern_filter::match_result runtime_data::process_item(filter_type &filter, transient_data_type data) {
  modern_filter::match_result ret;

  if (has_check_all) {
    for (const win_list_processes::process_info &info : data->list) {
      std::shared_ptr<win_list_processes::process_info> record(new win_list_processes::process_info(info));
      ret.append(filter.match(record));
    }
  } else {
    for (const win_list_processes::process_info &info : data->list) {
      if (process_name_matches_any(checks, info.exe.get())) {
        std::shared_ptr<win_list_processes::process_info> record(new win_list_processes::process_info(info));
        ret.append(filter.match(record));
      }
    }
  }
  return ret;
}

helper::helper(nscapi::core_wrapper *core, int plugin_id) : proc_helper(new proc_filter_helper_wrapper(core, plugin_id)) {}

void helper::add_obj(std::shared_ptr<filters::proc::filter_config_object> object) {
  runtime_data data;
  for (const std::string &d : object->data) {
    data.add(d);
  }
  proc_helper->helper.add_item(object, data, "system.process");
}

void helper::boot() { proc_helper->helper.touch_all(); }

bool helper::process_startup() { return proc_helper->helper.process_startup(); }

void helper::check() {
  NSC_error err;

  runtime_data::transient_data_type data(new transient_data(win_list_processes::enumerate_processes_delta(true, &err)));
  for (win_list_processes::process_info &i : data->list) {
    if (known_processes_.find(i.exe.get()) == known_processes_.end()) {
      i.is_new = true;
      known_processes_.emplace(i.exe.get());
    }
  }
  proc_helper->helper.process_items(data);
}

std::set<std::string> helper::check_shared() {
  NSC_error err;
  std::set<std::string> running_exes;

  runtime_data::transient_data_type data(new transient_data(win_list_processes::enumerate_processes_delta(true, &err)));
  for (win_list_processes::process_info &i : data->list) {
    std::string exe_lower = boost::algorithm::to_lower_copy(i.exe.get());
    if (!exe_lower.empty()) {
      running_exes.insert(exe_lower);
    }
    if (known_processes_.find(i.exe.get()) == known_processes_.end()) {
      i.is_new = true;
      known_processes_.emplace(i.exe.get());
    }
  }
  proc_helper->helper.process_items(data);

  return running_exes;
}

std::map<std::string, long long> helper::get_counts() const { return proc_helper->helper.get_counts(); }

}  // namespace realtime

struct CaseBlindCompare {
  bool operator()(const std::string &a, const std::string &b) const { return _stricmp(a.c_str(), b.c_str()) < 0; }
};

namespace active {

namespace po = boost::program_options;

namespace {
// pid -> image name of every process, from a Toolhelp snapshot. Unlike
// describe_pid it needs no handle on the process, so it names the ones
// OpenProcess refuses even limited access to: System, Secure System and
// Registry for LocalSystem, and every other account's processes for an agent
// that does not run elevated. Empty on failure.
std::map<DWORD, std::string> snapshot_process_names() {
  std::map<DWORD, std::string> names;
  const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return names;
  PROCESSENTRY32W pe;
  pe.dwSize = sizeof(pe);
  try {
    if (Process32FirstW(snap, &pe)) {
      do {
        names[pe.th32ProcessID] = utf8::cvt<std::string>(std::wstring(pe.szExeFile));
      } while (Process32NextW(snap, &pe));
    }
  } catch (...) {
    // A name that does not convert costs the fallback, not the section.
  }
  CloseHandle(snap);
  return names;
}

// Gives every process the walk could not name the name the snapshot holds.
// A process with no image file (System, Registry, Memory Compression) has no
// path to read, whatever the agent's rights.
void name_from_snapshot(win_list_processes::process_list &list) {
  std::map<DWORD, std::string> names;
  bool taken = false;
  for (win_list_processes::process_info &p : list) {
    if (!p.exe.get().empty()) continue;
    if (!taken) {
      names = snapshot_process_names();
      taken = true;
    }
    const auto it = names.find(static_cast<DWORD>(p.pid.get()));
    if (it != names.end()) p.exe = it->second;
  }
}

// pid 0, which EnumProcesses lists but no handle opens. It has no counters
// to read, so they are unknown. Named as Task Manager and psutil name it.
win_list_processes::process_info idle_process() {
  win_list_processes::process_info idle("System Idle Process");
  idle.pid = 0;
  idle.started = true;
  idle.hung = false;
  idle.unreadable = false;
  idle.mark_counters_unread();
  return idle;
}

// The row idle_process() makes: the walk itself never lists pid 0.
bool is_idle_process(const win_list_processes::process_info &p) { return p.pid.get() == 0 && p.started; }
}  // namespace

void check(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, const cpu_delta_map &cpu_deltas,
           bool cpu_collector_enabled) {
  // `fetch-only` short-circuits the filter machinery and emits one line per
  // process in `<<<ps>>>` format: (user,vsz_kb,rss_kb,cputime,pid) cmdline.
  //
  // The owner is resolved here although check_process keeps resolve-owner off
  // by default: Checkmk's process discovery and rules match on the user.
  // fill_process_owner() caches SID -> name per thread, so only the first
  // fetch after a new account appears pays for LookupAccountSid. A process
  // whose token cannot be opened (protected/system) keeps an empty user; one
  // whose SID has no name reports the SID string instead.
  for (int i = 0; i < request.arguments_size(); i++) {
    const std::string &a = request.arguments(i);
    if (a == "fetch-only" || a == "--fetch-only") {
      NSC_error err;
      win_list_processes::process_list list = win_list_processes::enumerate_processes(false, false, true, &err, DEFAULT_BUFFER_SIZE, true);
      // Names for the processes the walk above could not open. Checkmk's
      // process rules match on the command, so a nameless line is a process
      // no rule can see.
      const std::map<DWORD, std::string> snapshot_names = snapshot_process_names();
      std::string body;
      for (const win_list_processes::process_info &p : list) {
        const long long vsz_kb = static_cast<long long>(p.VirtualSize.get() / 1024);
        const long long rss_kb = static_cast<long long>(p.WorkingSetSize.get() / 1024);
        const long long cputime = static_cast<long long>(p.total_time.get());
        std::string cmd = p.command_line.get().empty() ? p.exe.get() : p.command_line.get();
        // A command line may leave argv[0] out (` --vm-id {...}`); Checkmk
        // takes the first token as the program, so put the image name there.
        if (!cmd.empty() && std::isspace(static_cast<unsigned char>(cmd[0])) && !p.exe.get().empty()) cmd = p.exe.get() + cmd;
        if (cmd.empty()) {
          const auto it = snapshot_names.find(static_cast<DWORD>(p.pid.get()));
          if (it != snapshot_names.end()) cmd = it->second;
        }
        const std::string user = p.username.get().empty() ? p.sid.get() : p.username.get();
        if (!body.empty()) body += "\n";
        body += check_mk_format::ps_line(user, vsz_kb, rss_kb, cputime, static_cast<long long>(p.pid.get()), cmd);
      }
      nscapi::protobuf::functions::append_simple_query_response_payload(response, "check_process", NSCAPI::query_return_codes::returnOK, body, "");
      return;
    }
  }

  typedef check_proc_filter::filter filter_type;
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);
  std::vector<std::string> processes;
  bool deep_scan = true;
  bool vdm_scan = false;
  bool unreadable_scan = true;
  bool delta_scan = false;
  bool total = false;
  bool resolve_owner = false;
  bool idle_scan = false;

  NSC_error err;
  filter_type filter;
  filter_helper.add_filter_option("state != 'unreadable'");
  filter_helper.add_warn_option("state not in ('started')");
  filter_helper.add_crit_option("state = 'stopped'", "count = 0");

  filter_helper.add_options(filter.get_filter_syntax(), "unknown");
  filter_helper.add_short_threshold("count", modern_filter::shorthand::above);
  filter_helper.add_short_warning("state not in ('started')");
  filter_helper.add_short_warning("${count}");
  filter_helper.add_short_critical("state = 'stopped'");
  filter_helper.add_short_critical("count = 0");
  filter_helper.add_short_critical("${count}");
  filter_helper.add_syntax("${status}: ${problem_list}", "${exe}=${state}", "${exe}", "UNKNOWN: No processes found", "%(status): all processes are ok.");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("process", po::value<std::vector<std::string>>(&processes), "The service to check, set this to * to check all services")
    ("scan-info", po::value<bool>(&deep_scan), "If all process metrics should be fetched (otherwise only status is fetched)")
    ("scan-16bit", po::value<bool>(&vdm_scan), "If 16bit processes should be included")
    ("delta", po::value<bool>(&delta_scan)->implicit_value(true)->default_value(false), "Report CPU usage as a percentage of total CPU instead of cumulative seconds.\nWith delta=true the 'time' (and 'kernel'/'user') fields report the process CPU usage over a one second window as a whole percentage of total CPU. The reading is taken from the CheckSystem background collector (no per-check sleep), so it requires 'process cpu = true' under [/settings/system/windows]; without that the check returns UNKNOWN telling you to enable it.")
    ("scan-unreadable", po::value<bool>(&unreadable_scan), "If unreadable processes should be included (will not have information)")
    ("scan-idle", po::value<bool>(&idle_scan)->implicit_value(true)->default_value(false),
        "Include the System Idle Process (pid 0), as Task Manager and psutil list it. It has no counters to read.")
    ("total", po::value<bool>(&total)->implicit_value(true)->default_value(false), "Include the total of all matching files")
    ("resolve-owner", po::value<bool>(&resolve_owner)->implicit_value(true)->default_value(false),
        "Populate the username/uid keywords with the process owner. Off by default: resolving the owner name can block for seconds on domain / Azure-AD accounts.")
    ;
  // clang-format on

  if (!filter_helper.parse_options()) return;

  // delta=true reports CPU as a percentage sourced from the background
  // collector. It is only meaningful when that collector is running, so fail
  // fast (rather than silently reporting cumulative seconds or zeroes) when the
  // flag is off, naming the setting to switch on. Cumulative CPU seconds (delta
  // omitted) need no collector and are unaffected.
  if (delta_scan && !cpu_collector_enabled) {
    return nscapi::protobuf::functions::set_response_bad(
        *response,
        "check_process delta=true requires per-process CPU sampling, which is disabled by default. Set 'process cpu = true' under "
        "[/settings/system/windows] and restart to report kernel/user/time as CPU% over a 1 second window.");
  }

  if (processes.empty()) {
    processes.emplace_back("*");
  }
  if (!filter_helper.build_filter(filter)) return;

  // delta reporting matches the collector's CPU% to each process by PID and
  // creation time; the creation time is only captured during a deep scan, so a
  // delta request implies scan-info regardless of how it was set.
  if (delta_scan) deep_scan = true;

  // Overlay the collector's CPU% (guaranteed enabled past the guard above) onto
  // a freshly enumerated process, matched by PID + creation time. A process
  // missing from the snapshot (just started or already gone) reports 0% rather
  // than leaking its absolute cumulative-seconds value as though it were a
  // percentage.
  auto apply_cpu_delta = [&](win_list_processes::process_info &rec) {
    // A process whose CPU times could not be read has no creation time to
    // match on either; its kernel/user/time stay unknown rather than 0%.
    if (!delta_scan || !rec.has_times) return;
    long long kpct = 0, upct = 0, tpct = 0;
    double share = 0;
    const auto it = cpu_deltas.find(static_cast<long long>(rec.get_pid()));
    if (it != cpu_deltas.end() && it->second.creation_time == static_cast<unsigned long long>(rec.get_creation_time())) {
      kpct = it->second.kernel_pct;
      upct = it->second.user_pct;
      tpct = it->second.total_pct;
      share = it->second.total_share;
    }
    rec.kernel_time = kpct;
    rec.user_time = upct;
    rec.total_time = tpct;
    rec.cpu_share = share;
    rec.has_cpu_share = true;
  };

  std::set<std::string, CaseBlindCompare> procs;
  bool all = false;
  for (const std::string &process : processes) {
    if (process == "*")
      all = true;
    else if (procs.count(process) == 0)
      procs.insert(process);
  }

  std::shared_ptr<win_list_processes::process_info> total_obj;
  if (total) {
    total_obj = win_list_processes::process_info::get_total();
    total_obj->has_cpu_share = delta_scan;
  }

  std::vector<std::string> matched;
  win_list_processes::process_list list =
      win_list_processes::enumerate_processes(!unreadable_scan, vdm_scan, deep_scan, &err, DEFAULT_BUFFER_SIZE, resolve_owner);
  name_from_snapshot(list);
  if (idle_scan) list.push_front(idle_process());
  for (const win_list_processes::process_info &info : list) {
    bool wanted = procs.count(info.exe);
    if (all || wanted) {
      std::shared_ptr<win_list_processes::process_info> record(new win_list_processes::process_info(info));
      apply_cpu_delta(*record);
      modern_filter::match_result ret = filter.match(record);
      // The idle row has no counters and never will: summing it would make
      // every counter of the total unknown (operator+= ANDs what was read).
      if (total_obj && ret.matched_filter && !is_idle_process(*record)) total_obj->operator+=(*record);
    }
    if (wanted) {
      matched.push_back(info.exe);
    }
  }
  for (const std::string &proc : matched) {
    procs.erase(proc);
  }

  for (const std::string &proc : procs) {
    std::shared_ptr<win_list_processes::process_info> record(new win_list_processes::process_info(proc));
    apply_cpu_delta(*record);
    modern_filter::match_result ret = filter.match(record);
    if (total_obj && ret.matched_filter) total_obj->operator+=(*record);
  }
  if (total_obj) filter.match(total_obj);
  filter_helper.post_process(filter);
}
}  // namespace active
}  // namespace process_checks
