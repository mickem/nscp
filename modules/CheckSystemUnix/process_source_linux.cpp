// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// check_process's reader on Linux: every numeric directory under /proc, read
// through the pure /proc parsers in check_process.cpp.

#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <ctime>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "check_process.h"
#include "procfs_linux.h"

namespace check_proc {
namespace check_proc_filter {

namespace {

using procfs::read_file;

// Boot time is constant for the lifetime of the agent; read it once.
unsigned long long get_boot_time() {
  static const unsigned long long boot_time = [] {
    unsigned long long btime = 0;
    parse_proc_stat_btime(read_file("/proc/stat"), btime);
    return btime;
  }();
  return boot_time;
}

}  // namespace

// Read process information from /proc
filter_obj read_process_info(int pid, bool resolve_owner = false) {
  filter_obj info;
  info.pid = pid;
  info.started = true;

  std::string proc_path = "/proc/" + std::to_string(pid);

  // Read /proc/[pid]/exe (symlink to executable)
  try {
    char exe_path[PATH_MAX];
    std::string exe_link = proc_path + "/exe";
    ssize_t len = readlink(exe_link.c_str(), exe_path, sizeof(exe_path) - 1);
    if (len != -1) {
      exe_path[len] = '\0';
      info.filename = std::string(exe_path);
      // Extract just the executable name
      std::size_t pos = info.filename.find_last_of('/');
      if (pos != std::string::npos)
        info.exe = info.filename.substr(pos + 1);
      else
        info.exe = info.filename;
    }
  } catch (...) {
    info.error = "Cannot read exe link";
  }

  // The arguments, NUL separated, joined with spaces.
  const std::string cmdline = read_file(proc_path + "/cmdline");
  {
    std::string full_cmdline = cmdline;
    while (!full_cmdline.empty() && full_cmdline.back() == '\0') full_cmdline.pop_back();
    std::replace(full_cmdline.begin(), full_cmdline.end(), '\0', ' ');
    info.command_line = full_cmdline;
  }
  const std::string argv0 = proc_cmdline_argv0(cmdline);

  // The exe link of a process another user runs cannot be read. Then, as
  // psutil does, the executable is argv[0] when that is an absolute path to an
  // executable file, and the name is comm, which the kernel cuts at 15
  // characters, completed from argv[0].
  if (info.filename.empty() && !argv0.empty() && argv0[0] == '/') {
    struct stat st{};
    if (stat(argv0.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(argv0.c_str(), X_OK) == 0) info.filename = argv0;
  }
  if (info.exe.empty()) {
    std::string comm = read_file(proc_path + "/comm");
    boost::trim(comm);
    info.exe = extend_proc_comm(comm, argv0);
  }
  if (info.exe.empty() && !argv0.empty()) {
    const std::size_t pos = argv0.find_last_of('/');
    info.exe = pos != std::string::npos ? argv0.substr(pos + 1) : argv0;
  }

  // Read /proc/[pid]/stat for status and other info
  try {
    std::ifstream stat_file(proc_path + "/stat");
    if (stat_file.is_open()) {
      std::string line;
      std::getline(stat_file, line);

      proc_stat_data stat_data;
      if (parse_proc_pid_stat(line, stat_data)) {
        // State: R=running, S=sleeping, D=disk sleep, Z=zombie, T=stopped, t=tracing stop, X=dead
        info.started = (stat_data.state == 'R' || stat_data.state == 'S' || stat_data.state == 'D');
        info.proc_state = stat_data.state;
        info.ppid = stat_data.ppid;

        info.user_time_raw = stat_data.utime_jiffies;
        info.kernel_time_raw = stat_data.stime_jiffies;
        info.start_time_jiffies = stat_data.starttime_jiffies;

        // Convert jiffies to seconds (typically 100 Hz = USER_HZ)
        long ticks_per_sec = sysconf(_SC_CLK_TCK);
        const unsigned long long boot_time = get_boot_time();
        if (ticks_per_sec > 0) {
          info.user_time = stat_data.utime_jiffies / ticks_per_sec;
          info.kernel_time = stat_data.stime_jiffies / ticks_per_sec;
          info.creation_time = boot_time + stat_data.starttime_jiffies / ticks_per_sec;
          // Only meaningful once the boot time is known; without it
          // creation_time is an offset from the epoch and the elapsed seconds
          // would be nonsense rather than merely imprecise.
          if (boot_time != 0) {
            const unsigned long long now = static_cast<unsigned long long>(::time(nullptr));
            info.elapsed = now > info.creation_time ? now - info.creation_time : 0;
          }
        }
        info.total_time = info.user_time + info.kernel_time;

        info.page_faults = stat_data.major_faults;
      }
    }
  } catch (...) {
    info.error = "Cannot read stat";
  }

  // Read /proc/[pid]/status for the peak memory counters and the owner uid.
  // Kernel threads have no Vm* entries; the peaks then stay 0.
  try {
    std::ifstream status_file(proc_path + "/status");
    if (status_file.is_open()) {
      std::stringstream ss;
      ss << status_file.rdbuf();
      const std::string content = ss.str();
      parse_proc_status_bytes(content, "VmPeak", info.peak_virtual_size);
      parse_proc_status_bytes(content, "VmHWM", info.peak_working_set);
      // The uid itself is free (it is in the file we just read); turning it
      // into a name is what costs, so that stays behind resolve-owner.
      parse_proc_status_uid(content, info.uid);
      if (resolve_owner) info.username = lookup_username(info.uid);
    }
  } catch (...) {
    info.error = "Cannot read status";
  }

  // Read /proc/[pid]/statm for memory info
  try {
    std::ifstream statm_file(proc_path + "/statm");
    if (statm_file.is_open()) {
      // Only the first two fields are used. They start at 0 and are only
      // used when the read succeeded: a process that exits between the open
      // and the read leaves an empty file, and the extraction then left the
      // fields indeterminate, which were read anyway.
      unsigned long size = 0, resident = 0;
      statm_file >> size >> resident;

      long page_size = sysconf(_SC_PAGESIZE);
      if (!statm_file) {
        info.error = "Cannot read statm";
      } else if (page_size > 0) {
        info.virtual_size = size * page_size;
        info.working_set = resident * page_size;
      }
    }
  } catch (...) {
    info.error = "Cannot read statm";
  }

  return info;
}

unsigned long long read_total_memory() {
  unsigned long long bytes = 0;
  // /proc/meminfo has the same "Key:   <n> kB" lines as /proc/<pid>/status.
  return parse_proc_status_bytes(read_file("/proc/meminfo"), "MemTotal", bytes) ? bytes : 0;
}

bool read_process_clock(unsigned long long &now) {
  // What starttime in /proc/[pid]/stat counts: the time since boot, suspend
  // included, cut to whole ticks.
  struct timespec ts;
  const long ticks_per_sec = sysconf(_SC_CLK_TCK);
  if (ticks_per_sec <= 0 || clock_gettime(CLOCK_BOOTTIME, &ts) != 0) return false;
  const unsigned long long ticks = static_cast<unsigned long long>(ticks_per_sec);
  now = static_cast<unsigned long long>(ts.tv_sec) * ticks + static_cast<unsigned long long>(ts.tv_nsec) * ticks / 1000000000ull;
  return true;
}

// Enumerate all processes from /proc
std::vector<filter_obj> enumerate_processes(bool resolve_owner) {
  std::vector<filter_obj> result;

  DIR *proc_dir = opendir("/proc");
  if (!proc_dir) {
    return result;
  }

  const unsigned long long total_memory = read_total_memory();
  struct dirent *entry;
  while ((entry = readdir(proc_dir)) != nullptr) {
    // Check if the entry is a PID directory (all digits)
    std::string name = entry->d_name;
    bool is_pid = !name.empty() && std::all_of(name.begin(), name.end(), ::isdigit);

    if (is_pid) {
      int pid = std::stoi(name);
      try {
        filter_obj info = read_process_info(pid, resolve_owner);
        if (!info.exe.empty() || !info.command_line.empty()) {
          info.total_memory = total_memory;
          result.push_back(info);
        }
      } catch (...) {
        // Skip processes we can't read
      }
    }
  }

  closedir(proc_dir);
  return result;
}

bool read_cpu_capacity(unsigned long long &capacity) { return parse_proc_stat_cpu_total(read_file("/proc/stat"), capacity); }

}  // namespace check_proc_filter
}  // namespace check_proc
