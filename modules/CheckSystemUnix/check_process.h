// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#ifndef NSCP_CHECK_PROCESS_H
#define NSCP_CHECK_PROCESS_H
#include <boost/optional.hpp>
#include <cmath>
#include <memory>
#include <nscapi/protobuf/command.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <str/format.hpp>
#include <string>
#include <vector>

namespace check_proc {

namespace check_proc_filter {

struct filter_obj {
  std::string filename;
  std::string exe;
  std::string command_line;
  int pid = 0;
  // Parent pid from /proc/[pid]/stat. 0 for the synthetic "not found" and
  // "total" rows, and genuinely 0 for the init process itself.
  int ppid = 0;
  bool started = false;
  std::string error;

  // Process owner. `uid` is the real uid from /proc/[pid]/status and is always
  // populated (it is a plain read); `username` is resolved through NSS and is
  // therefore only populated with resolve-owner=true. -1 means "not known"
  // (the synthetic not-found / total rows).
  long long uid = -1;
  std::string username;

  // Raw process state character from /proc/[pid]/stat (R, S, D, Z, T, ...).
  // This is the Linux state, exposed as the `proc_state` keyword; the
  // cross-platform `state` keyword keeps its started/stopped meaning. The
  // Darwin reader maps the BSD process states onto the same letters.
  char proc_state = '?';

  // Whether the memory, fault and CPU-time counters below were readable.
  // Always true on Linux. macOS hands a process's task info only to its owner
  // and root, so for other users' processes an unprivileged agent knows the
  // pid, owner, state and start time but not these; they then render as
  // "unknown" and never satisfy a threshold, rather than reading as 0.
  bool has_task_info = true;
  // Whether the peak sizes were readable: macOS keeps no peak virtual size or
  // high-water resident size per process.
  bool has_peaks = true;

  // Memory counters
  unsigned long long virtual_size = 0;
  unsigned long long peak_virtual_size = 0;
  unsigned long long working_set = 0;
  unsigned long long peak_working_set = 0;
  unsigned long long page_faults = 0;

  // Time counters. Normally cumulative CPU seconds; with delta=true
  // make_cpu_delta() re-populates them as whole percentages of total CPU
  // capacity consumed over the one second sample window.
  unsigned long long user_time = 0;
  unsigned long long kernel_time = 0;
  unsigned long long total_time = 0;

  // Installed memory, the base of the memory_pct keyword. The same for every
  // process; 0 when it could not be read (and on a synthetic row).
  unsigned long long total_memory = 0;

  // CPU use over the delta=true sample window as an exact share of every
  // core, in percent: what user_time + kernel_time round to whole percents.
  // Only a delta scan measures it.
  double cpu_share = 0;
  bool has_cpu_share = false;
  // Whether the CPU times above were readable. False for a process whose
  // counters could not be turned into a share of the sample window: it runs,
  // only its usage is unknown.
  bool has_cpu_times = true;

  // Raw cumulative CPU jiffies from /proc/[pid]/stat, kept absolute so
  // make_cpu_delta() can compute the delta between two snapshots.
  unsigned long long user_time_raw = 0;
  unsigned long long kernel_time_raw = 0;

  // Process start: starttime from /proc/[pid]/stat (jiffies since boot, which
  // uniquely identifies the PID incarnation) and the derived absolute unix
  // timestamp exposed as the `creation` keyword.
  unsigned long long start_time_jiffies = 0;
  unsigned long long creation_time = 0;
  // Wall-clock seconds since the process started, derived from creation_time
  // when it could be established. 0 when unknown.
  unsigned long long elapsed = 0;

  filter_obj() {}

  filter_obj(const std::string &exe_name) : exe(exe_name) {}

  filter_obj(const filter_obj &other) = default;

  std::string show() const { return filename + ", " + command_line + ", pid: " + std::to_string(pid) + ", state: " + get_state_s(); }

  std::string get_filename() const { return filename; }
  std::string get_exe() const { return exe; }
  std::string get_command_line() const { return command_line; }
  std::string get_error() const { return error; }
  long long get_pid() const { return pid; }
  long long get_ppid() const { return ppid; }
  long long get_uid() const { return uid; }
  std::string get_username() const { return username; }

  bool get_started() const { return started; }
  bool get_stopped() const { return !started; }
  bool get_has_error() const { return !error.empty(); }

  std::string get_state_s() const {
    if (!error.empty()) return "error";
    if (started) return "started";
    return "stopped";
  }

  static constexpr long long state_started = 1;
  static constexpr long long state_stopped = 0;
  static constexpr long long state_unknown = -10;

  long long get_state_i() const {
    if (started) return state_started;
    return state_stopped;
  }

  static long long parse_state(const std::string &s) {
    // "running" is accepted as a synonym for "started" (as on Windows).
    // The rendered state string stays "started" for backward compatibility.
    if (s == "started" || s == "running") return state_started;
    if (s == "stopped") return state_stopped;
    return state_unknown;
  }

  // The raw Linux process state, exposed as `proc_state`. This is deliberately
  // a separate keyword from `state`: `state` is the cross-platform
  // started/stopped verdict (and a zombie counts as stopped there), whereas
  // `proc_state` is the scheduler state `ps` prints in its STAT column, which
  // is what "alert on a zombie" or "alert on uninterruptible sleep" needs.
  static constexpr long long proc_state_unknown = 0;
  static constexpr long long proc_state_running = 1;       // R
  static constexpr long long proc_state_sleeping = 2;      // S
  static constexpr long long proc_state_disk_sleep = 3;    // D
  static constexpr long long proc_state_zombie = 4;        // Z
  static constexpr long long proc_state_stopped = 5;       // T
  static constexpr long long proc_state_tracing_stop = 6;  // t
  static constexpr long long proc_state_dead = 7;          // X / x
  static constexpr long long proc_state_idle = 8;          // I
  static constexpr long long proc_state_parked = 9;        // P

  static long long proc_state_from_char(const char state) {
    switch (state) {
      case 'R':
        return proc_state_running;
      case 'S':
        return proc_state_sleeping;
      case 'D':
        return proc_state_disk_sleep;
      case 'Z':
        return proc_state_zombie;
      case 'T':
        return proc_state_stopped;
      case 't':
        return proc_state_tracing_stop;
      case 'X':
      case 'x':
        return proc_state_dead;
      case 'I':
        return proc_state_idle;
      case 'P':
        return proc_state_parked;
      default:
        return proc_state_unknown;
    }
  }

  long long get_proc_state_i() const { return proc_state_from_char(proc_state); }

  std::string get_proc_state_s() const {
    switch (get_proc_state_i()) {
      case proc_state_running:
        return "running";
      case proc_state_sleeping:
        return "sleeping";
      case proc_state_disk_sleep:
        return "disk_sleep";
      case proc_state_zombie:
        return "zombie";
      case proc_state_stopped:
        return "stopped";
      case proc_state_tracing_stop:
        return "tracing_stop";
      case proc_state_dead:
        return "dead";
      case proc_state_idle:
        return "idle";
      case proc_state_parked:
        return "parked";
      default:
        return "unknown";
    }
  }

  static long long parse_proc_state(const std::string &s) {
    if (s == "running") return proc_state_running;
    if (s == "sleeping") return proc_state_sleeping;
    // "uninterruptible" is accepted for D since that is how the state is
    // usually described when people go looking for an I/O hang.
    if (s == "disk_sleep" || s == "uninterruptible") return proc_state_disk_sleep;
    if (s == "zombie" || s == "defunct") return proc_state_zombie;
    if (s == "stopped") return proc_state_stopped;
    if (s == "tracing_stop" || s == "traced") return proc_state_tracing_stop;
    if (s == "dead") return proc_state_dead;
    if (s == "idle") return proc_state_idle;
    if (s == "parked") return proc_state_parked;
    return proc_state_unknown;
  }

  // Memory and time counters as optional values: absent when the counters
  // could not be read (see has_task_info / has_peaks).
  boost::optional<long long> task_value(const unsigned long long v) const {
    return has_task_info ? boost::optional<long long>(static_cast<long long>(v)) : boost::none;
  }
  boost::optional<long long> peak_value(const unsigned long long v) const {
    return has_task_info && has_peaks ? boost::optional<long long>(static_cast<long long>(v)) : boost::none;
  }
  boost::optional<long long> cpu_value(const unsigned long long v) const { return has_cpu_times ? task_value(v) : boost::none; }
  // Decimal percentages, rounded to two decimals so that what is shown is what
  // a threshold compares.
  static double round_percent(const double v) { return std::round(v * 100.0) / 100.0; }
  boost::optional<double> get_memory_pct() const {
    if (!has_task_info || total_memory == 0) return boost::none;
    return round_percent(100.0 * static_cast<double>(working_set) / static_cast<double>(total_memory));
  }
  boost::optional<double> get_cpu_pct() const { return has_cpu_share ? boost::optional<double>(round_percent(cpu_share)) : boost::none; }
  std::string task_bytes_human(const unsigned long long v, const bool known, parsers::where::evaluation_context context) const {
    return known ? str::format::format_byte_units(v, context->get_number_format()) : "unknown";
  }

  // Memory getters
  long long get_virtual_size() const { return virtual_size; }
  long long get_peak_virtual_size() const { return peak_virtual_size; }
  long long get_working_set() const { return working_set; }
  long long get_peak_working_set() const { return peak_working_set; }
  long long get_page_faults() const { return page_faults; }

  std::string get_virtual_size_human(parsers::where::evaluation_context context) const {
    return task_bytes_human(virtual_size, has_task_info, context);
  }
  std::string get_peak_virtual_size_human(parsers::where::evaluation_context context) const {
    return task_bytes_human(peak_virtual_size, has_task_info && has_peaks, context);
  }
  std::string get_working_set_human(parsers::where::evaluation_context context) const {
    return task_bytes_human(working_set, has_task_info, context);
  }
  std::string get_peak_working_set_human(parsers::where::evaluation_context context) const {
    return task_bytes_human(peak_working_set, has_task_info && has_peaks, context);
  }

  // Time getters
  long long get_user_time() const { return user_time; }
  long long get_kernel_time() const { return kernel_time; }
  long long get_total_time() const { return total_time; }
  long long get_creation_time() const { return creation_time; }
  long long get_elapsed() const { return elapsed; }

  // Compute `part * 100 / whole` rounded to the nearest whole percent rather
  // than truncated, so small-but-real usage stays visible (same rounding as
  // the Windows check after the delta=true reliability fix).
  static unsigned long long to_percent(const unsigned long long part, const unsigned long long whole) {
    if (whole == 0) return 0;
    return (part * 100ull + whole / 2ull) / whole;
  }

  // Turn this snapshot into per-process CPU usage over the sampling interval,
  // using `previous` as the earlier snapshot of the SAME process.
  // `capacity_jiffies` is the total system CPU time consumed over the same
  // interval (every field of the aggregate cpu line of /proc/stat, i.e. all
  // cores including idle), so a single-threaded busy process reads
  // 100/ncores % — the same all-cores normalization Windows gets from
  // GetSystemTimes().
  //
  // On success kernel_time, user_time and total_time hold whole-percent CPU
  // usage and the function returns true. It returns false - and zeroes the
  // fields - when the delta is not meaningful and the CPU use is unknown:
  // when a raw counter moved backwards (the PID was recycled to a
  // different process mid-interval) or when no capacity was measured.
  //
  // A process whose counters were unreadable in either snapshot (see
  // has_task_info) is kept, with its CPU fields unknown: it is running, only
  // its usage cannot be measured.
  bool make_cpu_delta(const filter_obj &previous, const unsigned long long capacity_jiffies) {
    if (!has_task_info || !previous.has_task_info) {
      has_task_info = false;
      return true;
    }
    if (capacity_jiffies == 0 || kernel_time_raw < previous.kernel_time_raw || user_time_raw < previous.user_time_raw) {
      kernel_time = 0;
      user_time = 0;
      total_time = 0;
      return false;
    }
    const unsigned long long kernel_delta = kernel_time_raw - previous.kernel_time_raw;
    const unsigned long long user_delta = user_time_raw - previous.user_time_raw;
    kernel_time = to_percent(kernel_delta, capacity_jiffies);
    user_time = to_percent(user_delta, capacity_jiffies);
    total_time = to_percent(kernel_delta + user_delta, capacity_jiffies);
    cpu_share = 100.0 * static_cast<double>(kernel_delta + user_delta) / static_cast<double>(capacity_jiffies);
    has_cpu_share = true;
    return true;
  }

  // For aggregation
  filter_obj &operator+=(const filter_obj &other) {
    // State: the total row reports "started" if any aggregated process is.
    // Without this the total is always "stopped", which trips the default
    // critical filter `state = 'stopped'`.
    started = started || other.started;
    // A total over processes some of whose counters were unreadable is not a
    // total; it renders unknown rather than a silent undercount.
    has_task_info = has_task_info && other.has_task_info;
    has_peaks = has_peaks && other.has_peaks;
    has_cpu_times = has_cpu_times && other.has_cpu_times;
    has_cpu_share = has_cpu_share && other.has_cpu_share;
    cpu_share += other.cpu_share;
    // One machine, one size: carried, not summed.
    if (other.total_memory != 0) total_memory = other.total_memory;
    virtual_size += other.virtual_size;
    peak_virtual_size += other.peak_virtual_size;
    working_set += other.working_set;
    peak_working_set += other.peak_working_set;
    page_faults += other.page_faults;
    user_time += other.user_time;
    kernel_time += other.kernel_time;
    total_time += other.total_time;
    return *this;
  }
};

// Parsed subset of /proc/[pid]/stat.
struct proc_stat_data {
  std::string comm;
  char state = '?';
  int ppid = 0;
  unsigned long long major_faults = 0;
  unsigned long long utime_jiffies = 0;
  unsigned long long stime_jiffies = 0;
  unsigned long long starttime_jiffies = 0;
};

// Parse one line of /proc/[pid]/stat. The comm field is enclosed in
// parentheses and may itself contain spaces and ") (" sequences; everything
// between the first '(' and the LAST ')' is the process name. Returns false
// if the line is malformed.
bool parse_proc_pid_stat(const std::string &line, proc_stat_data &data);

// Find `key` (e.g. "VmHWM") in /proc/[pid]/status content and return its
// value converted from kB to bytes. Returns false when the key is missing
// (kernel threads have no Vm* entries).
bool parse_proc_status_bytes(const std::string &content, const std::string &key, unsigned long long &bytes);

// Extract the real uid from the "Uid:" line of /proc/[pid]/status content.
// The line holds four values (real, effective, saved, filesystem); the real
// uid is the one reported as the process owner. Returns false when the line is
// missing or unparsable.
bool parse_proc_status_uid(const std::string &content, long long &uid);

// Resolve a uid to a user name through NSS (getpwuid_r), memoised per uid.
// Returns an empty string for unknown / unresolvable uids. Only called with
// resolve-owner=true: NSS can block for seconds when it is backed by a remote
// directory (LDAP/SSSD).
std::string lookup_username(long long uid);

// One line of the Checkmk `<<<ps>>>` section, as check_process fetch-only
// emits it: (user,vsz_kb,rss_kb,cputime,pid) command line. The user is the
// resolved owner name, or the numeric uid when NSS has no name for it, so a
// rule on the user still matches something stable.
std::string ps_section_line(const filter_obj &process);

// Total CPU jiffies (all cores, including idle) from the aggregate "cpu "
// line of /proc/stat. guest/guest_nice are already folded into user/nice by
// the kernel and are NOT summed again.
bool parse_proc_stat_cpu_total(const std::string &content, unsigned long long &total_jiffies);

// Boot time (unix timestamp) from the btime line of /proc/stat.
bool parse_proc_stat_btime(const std::string &content, unsigned long long &btime);

// The first argument of /proc/[pid]/cmdline content, as psutil reads it: the
// arguments are NUL separated, unless the process rewrote them as one string
// ("sshd: /usr/sbin/sshd -D"), which is split at spaces.
std::string proc_cmdline_argv0(const std::string &content);

// The process name psutil's name() gives. The kernel cuts comm at 15
// characters, so a comm that long is completed from argv[0]'s base name when
// that starts with it ("systemd-journal" is "systemd-journald").
std::string extend_proc_comm(const std::string &comm, const std::string &argv0);

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj>> native_context;
struct filter_obj_handler : native_context {
  filter_obj_handler();
};
typedef modern_filter::modern_filters<filter_obj, filter_obj_handler> filter;

// Enumerate every process (used by check_process and the real-time process
// filter). `resolve_owner` additionally resolves each uid to a user name; it
// is off by default because that goes through NSS. Defined per platform:
// process_source_linux.cpp walks /proc, process_source_darwin.cpp libproc.
std::vector<filter_obj> enumerate_processes(bool resolve_owner = false);

// The total CPU capacity consumed so far, in the unit the platform's
// user_time_raw / kernel_time_raw use: every core's jiffies from /proc/stat on
// Linux, nanoseconds of wall-clock time times the core count on Darwin. The
// difference between two reads is the denominator of a delta=true percentage.
// Defined per platform; false when it cannot be read.
bool read_cpu_capacity(unsigned long long &capacity);

// Enumerate processes twice, one second apart, and report user/kernel/time as
// whole-percent CPU usage over that window (delta=true mode).
std::vector<filter_obj> enumerate_processes_delta(bool resolve_owner = false);

// The CPU part of delta=true: `second` with its CPU counters turned into
// shares of the `capacity` spent since `first`. Every process of `second` is
// in the result - it runs, whatever is known of its CPU use:
//  - one that is not in `first` (or took over a pid) and started at or after
//    `window_start`, in the unit of start_time_jiffies, spent all the CPU time
//    it has inside the window;
//  - one whose share cannot be worked out has its CPU fields unknown. So has
//    one `first` lacks that is older than the window.
std::vector<filter_obj> apply_cpu_delta(const std::vector<filter_obj> &first, std::vector<filter_obj> second, unsigned long long capacity,
                                        unsigned long long window_start);

// Now, on the clock and in the unit of start_time_jiffies: jiffies since boot
// on Linux, microseconds since the epoch on Darwin. Defined per platform;
// false when it cannot be read.
bool read_process_clock(unsigned long long &now);

// The installed memory in bytes, 0 when it cannot be read. Defined per
// platform.
unsigned long long read_total_memory();

}  // namespace check_proc_filter

void check_process(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);

}  // namespace check_proc

#endif  // NSCP_CHECK_PROCESS_H
