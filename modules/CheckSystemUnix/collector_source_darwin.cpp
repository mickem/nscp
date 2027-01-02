// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The collector's samples on Darwin: per-core ticks from
// host_processor_info, memory from host_statistics64 and sysctl, interface
// counters from the NET_RT_IFLIST2 sysctl, and the process list from libproc.
// Every call works for an unprivileged account, which is what the launchd
// daemon runs as.

#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <mach/processor_info.h>
#include <mach/vm_statistics.h>
#include <sys/sysctl.h>
#include <sys/types.h>

#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "collector_source.h"
#include "interfaces_darwin.h"
#include "mach_stats_darwin.h"

namespace collector_source {

std::map<std::string, cpu_times> read_cpu_times() {
  std::map<std::string, cpu_times> result;
  natural_t cpu_count = 0;
  processor_info_array_t info = nullptr;
  mach_msg_type_number_t info_count = 0;
  const kern_return_t kr = host_processor_info(mach_stats::host_port(), PROCESSOR_CPU_LOAD_INFO, &cpu_count, &info, &info_count);
  // Reported by the caller, once per change of reason: the collector polls
  // this every second and must not log every time.
  if (kr != KERN_SUCCESS || info == nullptr) throw std::runtime_error("host_processor_info returned " + std::to_string(kr));

  // Per core only. The ticks are 32-bit and each core wraps on its own, so an
  // aggregate row summed here could not be corrected for a wrap; the load
  // calculation sums the corrected per-core deltas instead.
  const processor_cpu_load_info_t load = reinterpret_cast<processor_cpu_load_info_t>(info);
  for (natural_t i = 0; i < cpu_count; ++i) {
    cpu_times core;
    core.name = "cpu" + std::to_string(i);
    core.user = load[i].cpu_ticks[CPU_STATE_USER];
    core.nice = load[i].cpu_ticks[CPU_STATE_NICE];
    core.system = load[i].cpu_ticks[CPU_STATE_SYSTEM];
    core.idle = load[i].cpu_ticks[CPU_STATE_IDLE];
    core.counters_32bit = true;
    core.kernel_modes = false;
    result[core.name] = core;
  }

  vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(info), static_cast<vm_size_t>(info_count) * sizeof(integer_t));
  return result;
}

namespace {

struct vm_pages {
  bool ok = false;
  unsigned long long page_size = 0;
  vm_statistics64_data_t stats;
  std::string error;
};

vm_pages read_vm_pages() {
  vm_pages out;
  out.ok = mach_stats::read_vm_statistics(out.stats, out.page_size, out.error);
  return out;
}

unsigned long long read_memsize() {
  unsigned long long memsize = 0;
  std::size_t length = sizeof(memsize);
  if (sysctlbyname("hw.memsize", &memsize, &length, nullptr, 0) != 0) return 0;
  return memsize;
}

}  // namespace

memory_sample read_memory() {
  memory_sample result;
  const vm_pages vm = read_vm_pages();
  if (!vm.ok) throw std::runtime_error("vm statistics: " + vm.error);
  const unsigned long long total = read_memsize();
  if (total == 0) throw std::runtime_error("hw.memsize is unavailable");

  const unsigned long long page = vm.page_size;
  result.physical_total = total;
  // free_count already includes the speculative pages (vm_stat subtracts
  // them back out to print "Pages free"): read-ahead the kernel drops first.
  result.physical_free = std::min(total, static_cast<unsigned long long>(vm.stats.free_count) * page);
  // The closest Darwin has to the Linux page cache: file-backed pages, which
  // are the file cache, and purgeable pages, which an application has marked
  // as discardable. Activity Monitor adds up the same two as "Cached Files".
  // The speculative pages are file-backed too, so they come out of the free
  // count here rather than being counted twice.
  const unsigned long long cache = (static_cast<unsigned long long>(vm.stats.external_page_count) + vm.stats.purgeable_count) * page;
  const unsigned long long speculative = static_cast<unsigned long long>(vm.stats.speculative_count) * page;
  const unsigned long long free_only = result.physical_free > speculative ? result.physical_free - speculative : 0;
  result.cached_free = std::min(total, free_only + cache);
  // Darwin has no estimate of its own: the cached view already counts what
  // the kernel can drop without paging out.
  result.available_free = result.cached_free;

  struct xsw_usage swap;
  std::memset(&swap, 0, sizeof(swap));
  std::size_t length = sizeof(swap);
  if (sysctlbyname("vm.swapusage", &swap, &length, nullptr, 0) == 0) {
    result.swap_total = swap.xsu_total;
    result.swap_free = swap.xsu_avail;
  }
  return result;
}

std::map<std::string, unsigned long long> read_memory_extras() {
  std::map<std::string, unsigned long long> result;
  const vm_pages vm = read_vm_pages();
  if (!vm.ok) return result;
  result["wired"] = static_cast<unsigned long long>(vm.stats.wire_count) * vm.page_size;
  result["compressed"] = static_cast<unsigned long long>(vm.stats.compressor_page_count) * vm.page_size;
  return result;
}

std::map<std::string, net_sample> read_network() {
  std::map<std::string, net_sample> result;
  {
    for (const darwin_interfaces::interface_info &nic : darwin_interfaces::read()) {
      net_sample s;
      s.rx_bytes = nic.rx_bytes;
      s.rx_packets = nic.rx_packets;
      s.rx_errors = nic.rx_errors;
      s.rx_dropped = nic.rx_dropped;
      s.tx_bytes = nic.tx_bytes;
      s.tx_packets = nic.tx_packets;
      s.tx_errors = nic.tx_errors;
      s.status = nic.status;
      s.mac = nic.mac;
      s.speed_bps = nic.speed_bps;
      // The kernel's interface list carries no "stacked on" relation here, so
      // by name: `en<N>` is what macOS calls an Ethernet, Wi-Fi or Thunderbolt
      // port, and everything layered on them (bridge, utun, awdl, llw, gif,
      // stf, vlan, bond) is called something else.
      s.physical = nic.name.size() > 2 && nic.name.compare(0, 2, "en") == 0 && nic.name.find_first_not_of("0123456789", 2) == std::string::npos;
      result[nic.name] = s;
    }
  }
  return result;
}

std::set<std::string> read_running_exes() {
  std::set<std::string> result;
  const int bytes = proc_listpids(PROC_ALL_PIDS, 0, nullptr, 0);
  if (bytes <= 0) return result;
  // Headroom for processes started between the two calls.
  std::vector<pid_t> pids(static_cast<std::size_t>(bytes) / sizeof(pid_t) + 64);
  const int filled = proc_listpids(PROC_ALL_PIDS, 0, pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
  if (filled <= 0) return result;
  pids.resize(static_cast<std::size_t>(filled) / sizeof(pid_t));

  char path[PROC_PIDPATHINFO_MAXSIZE];
  for (const pid_t pid : pids) {
    if (pid <= 0) continue;
    std::string exe;
    // The executable path is readable for every process, whoever owns it.
    if (proc_pidpath(pid, path, sizeof(path)) > 0) {
      const std::string full(path);
      const std::size_t pos = full.find_last_of('/');
      exe = pos == std::string::npos ? full : full.substr(pos + 1);
    } else {
      // Exited in the meantime, or a kernel task without an image: the
      // accounting name (p_comm, up to 16 characters) is better than nothing.
      char name[2 * MAXCOMLEN + 1] = {0};
      if (proc_name(pid, name, sizeof(name)) > 0) exe = name;
    }
    if (!exe.empty()) result.insert(exe);
  }
  return result;
}

}  // namespace collector_source
