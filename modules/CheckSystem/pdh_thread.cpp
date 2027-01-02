// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "pdh_thread.hpp"

#include <win/sysinfo/sysinfo.h>

#include <atomic>
#include <ctime>
#include <set>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <parsers/filter/realtime_helper.hpp>
#include <str/format.hpp>
#include <str/utils_no_boost.hpp>
#include <threads/guarded_thread.hpp>
#include <win/com_helpers.hpp>
#include <win/processes.hpp>
#include <win/registry.hpp>
#include <win/wmi/wmi_query.hpp>

#include "check_memory.hpp"
#include "check_process.hpp"
#include "check_service.h"
#include "cpu_reader.hpp"
#include "disable_list.hpp"
#include "realtime_data.hpp"
#include "settings.hpp"
#include "tick_count.h"

typedef parsers::where::realtime_filter_helper<check_cpu_filter::runtime_data, filters::cpu::filter_config_object> cpu_filter_helper;

void pdh_thread::ensure_default(std::shared_ptr<nscapi::settings_proxy> proxy) {
  cpu_filters_.ensure_default(proxy);
  mem_filters_.ensure_default(proxy);
  proc_filters_.ensure_default(proxy);
}
spi_container pdh_thread::fetch_spi(error_list &errors) {
  spi_container ret;
  try {
    hlp::buffer<BYTE, windows::winapi::SYSTEM_PROCESS_INFORMATION *> buffer = windows::system_info::get_system_process_information();
    // Walk on NextEntryOffset but never past the buffer.
    const BYTE *end = reinterpret_cast<const BYTE *>(buffer.get()) + buffer.size();
    windows::winapi::SYSTEM_PROCESS_INFORMATION *b = buffer.get();
    while (b != nullptr && reinterpret_cast<const BYTE *>(b) + sizeof(windows::winapi::SYSTEM_PROCESS_INFORMATION) <= end) {
      ret.handles += b->HandleCount;
      ret.threads += b->NumberOfThreads;
      ret.procs++;

      if (b->NextEntryOffset == 0) return ret;
      b = reinterpret_cast<windows::winapi::SYSTEM_PROCESS_INFORMATION *>(reinterpret_cast<PCHAR>(b) + b->NextEntryOffset);
    }
  } catch (...) {
    errors.emplace_back("Failed to get metrics");
  }
  return ret;
}

bool first_time = true;

void pdh_thread::sample_process_cpu(error_list &errors) {
  // The system-wide process table (walked cheaply in a single syscall, as in
  // fetch_spi) already carries per-process CreateTime/KernelTime/UserTime, so
  // we can derive a rolling CPU% for every process without opening a single
  // process handle. This runs every tick (~1 Hz); the previous tick's snapshot
  // is the earlier sample, so the delta window is naturally ~1 second. The
  // actual capacity comes from GetSystemTimes bracketing the two reads, which
  // keeps the percentage correct even if the tick cadence drifts.

  std::map<DWORD, proc_cpu_raw> current;
  // Only filled for the diagnostics tables: the walk already has them.
  std::map<DWORD, proc_memory> memory;
  const bool tables = diagnostics_processes;
  try {
    hlp::buffer<BYTE, windows::winapi::SYSTEM_PROCESS_INFORMATION *> buffer = windows::system_info::get_system_process_information();
    const BYTE *end = reinterpret_cast<const BYTE *>(buffer.get()) + buffer.size();
    windows::winapi::SYSTEM_PROCESS_INFORMATION *b = buffer.get();
    while (b != nullptr && reinterpret_cast<const BYTE *>(b) + sizeof(windows::winapi::SYSTEM_PROCESS_INFORMATION) <= end) {
      const DWORD pid = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(b->UniqueProcessId));
      proc_cpu_raw r;
      r.creation = str::format::filetime_to_time(static_cast<unsigned long long>(b->CreateTime.QuadPart));
      r.kernel = static_cast<unsigned long long>(b->KernelTime.QuadPart);
      r.user = static_cast<unsigned long long>(b->UserTime.QuadPart);
      current[pid] = r;
      if (tables && pid != 0) {
        // PID 0 is the idle process: its "CPU" is the machine's free time.
        proc_memory &m = memory[pid];
        // The name points into the same block; one that does not is not read.
        const BYTE *name = reinterpret_cast<const BYTE *>(b->ImageName.Buffer);
        if (name != nullptr && b->ImageName.Length > 0 && name >= reinterpret_cast<const BYTE *>(buffer.get()) && name + b->ImageName.Length <= end) {
          m.name = utf8::cvt<std::string>(std::wstring(b->ImageName.Buffer, b->ImageName.Length / sizeof(WCHAR)));
        } else {
          m.name = pid == 4 ? "System" : "";
        }
        m.working_set = static_cast<unsigned long long>(b->WorkingSetSize);
        m.private_bytes = static_cast<unsigned long long>(b->PrivatePageCount);
      }
      if (b->NextEntryOffset == 0) break;
      b = reinterpret_cast<windows::winapi::SYSTEM_PROCESS_INFORMATION *>(reinterpret_cast<PCHAR>(b) + b->NextEntryOffset);
    }
  } catch (...) {
    errors.emplace_back("Failed to sample process CPU information");
    return;
  }

  FILETIME idleTime, kernelTime, userTime;
  unsigned long long sys_kernel = prev_sys_kernel_;
  unsigned long long sys_user = prev_sys_user_;
  if (GetSystemTimes(&idleTime, &kernelTime, &userTime)) {
    sys_kernel = win_registry::filetime_to_ull(kernelTime);
    sys_user = win_registry::filetime_to_ull(userTime);
  }

  if (have_prev_proc_cpu_) {
    // Capacity = kernel + user consumed system-wide over the window. On Windows
    // GetSystemTimes folds idle into the kernel figure, so idle is NOT added
    // again (the same correction as enumerate_processes_delta).
    const unsigned long long capacity = (sys_kernel - prev_sys_kernel_) + (sys_user - prev_sys_user_);
    process_checks::cpu_delta_map out;
    for (const auto &cur : current) {
      if (capacity == 0) break;  // the system times could not be read: nothing was measured
      const auto prev = prev_proc_cpu_.find(cur.first);
      if (prev == prev_proc_cpu_.end()) continue;                                                    // process is new since last tick
      if (prev->second.creation != cur.second.creation) continue;                                    // PID reused by a different process
      if (cur.second.kernel < prev->second.kernel || cur.second.user < prev->second.user) continue;  // counter went backwards
      const unsigned long long kd = cur.second.kernel - prev->second.kernel;
      const unsigned long long ud = cur.second.user - prev->second.user;
      process_checks::cpu_delta d;
      d.creation_time = cur.second.creation;
      d.kernel_pct = static_cast<long long>(win_list_processes::process_info::to_percent(kd, capacity));
      d.user_pct = static_cast<long long>(win_list_processes::process_info::to_percent(ud, capacity));
      d.total_pct = static_cast<long long>(win_list_processes::process_info::to_percent(kd + ud, capacity));
      d.total_share = 100.0 * static_cast<double>(kd + ud) / static_cast<double>(capacity);
      out[static_cast<long long>(cur.first)] = d;
    }
    if (tables) {
      std::vector<process_tables::process_row> rows;
      rows.reserve(memory.size());
      for (const auto &m : memory) {
        process_tables::process_row row;
        row.name = m.second.name;
        row.pid = static_cast<long long>(m.first);
        row.working_set = m.second.working_set;
        row.private_bytes = m.second.private_bytes;
        // A process new since the last tick has no CPU share yet.
        const auto cur = current.find(m.first);
        const auto prev = prev_proc_cpu_.find(m.first);
        if (capacity > 0 && cur != current.end() && prev != prev_proc_cpu_.end() && prev->second.creation == cur->second.creation &&
            cur->second.kernel >= prev->second.kernel && cur->second.user >= prev->second.user) {
          const unsigned long long used = (cur->second.kernel - prev->second.kernel) + (cur->second.user - prev->second.user);
          row.cpu = 100.0 * static_cast<double>(used) / static_cast<double>(capacity);
        }
        rows.push_back(row);
      }
      process_tables::sample ranked = process_tables::rank(rows, static_cast<std::int64_t>(std::time(nullptr)));
      const boost::lock_guard<boost::mutex> guard(process_tables_mutex_);
      process_tables_ = std::move(ranked);
    }
    boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(1));
    if (writeLock.owns_lock()) {
      proc_cpu_deltas_.swap(out);
    } else {
      errors.emplace_back("Failed to get mutex for process CPU deltas");
    }
  }

  prev_proc_cpu_.swap(current);
  prev_sys_kernel_ = sys_kernel;
  prev_sys_user_ = sys_user;
  have_prev_proc_cpu_ = true;
}

void pdh_thread::retry_counters(PDH::PDHQuery &pdh) {
  if (!pdh.is_open()) {
    try {
      pdh.open();
      query_failure_logged_ = false;
    } catch (const std::exception &e) {
      // Nothing is added: the next attempt tries them again.
      const std::string error = utf8::utf8_from_native(e.what());
      if (!query_failure_logged_) {
        query_failure_logged_ = true;
        NSC_LOG_ERROR("Failed to open the PDH query, will retry: " + error);
      } else {
        NSC_DEBUG_MSG("Failed to open the PDH query, will retry: " + error);
      }
      return;
    }
  }

  const std::list<pdh_counters::resolved_counter> added = counter_set_.retry(pdh);
  if (added.empty()) return;

  // Give the new counters their first sample now. This runs right after the
  // tick's gather, so the next gather is a full tick away for the new
  // counters and for the ones already in the query alike: neither is
  // computed over a few milliseconds, and the new ones do not come up
  // INVALID_DATA (and a one-second sleep under the lock) in the gather.
  try {
    pdh.collect();
  } catch (const PDH::pdh_no_data_exception &) {
    // An instance a counter names is not there right now (#648); the next
    // tick samples again.
  } catch (const std::exception &e) {
    NSC_DEBUG_MSG("Failed to take the first sample of the new counters: " + utf8::utf8_from_native(e.what()));
  }

  for (const pdh_counters::resolved_counter &c : added) {
    // Readers see the counter once the next tick has sampled it (store_tick),
    // not before: until then it would read as zero.
    unpublished_.push_back(c.instance);
    // A counter that was reported missing says so once it is collected, so
    // the error in the log is not the last word on it.
    if (reported_missing_.erase(c.config.alias) > 0) {
      NSC_LOG_MESSAGE("Counter " + c.config.alias + " is now available");
    } else {
      NSC_DEBUG_MSG("Loading counter: " + c.config.alias + " = " + c.config.path);
    }
  }
}

void pdh_thread::report_missing_counters() {
  for (const pdh_counters::unresolved_counter &c : counter_set_.unresolved()) {
    if (!reported_missing_.insert(c.config.alias).second) continue;
    NSC_LOG_ERROR("Failed to add counter " + c.config.alias + " (" + c.config.path + "): " + c.error + " - retrying every " +
                  str::xtos(pdh_counters::retry_schedule::steady_delay_ms / 1000) + " seconds");
  }
}

void pdh_thread::refresh_pdh_instances(PDH::PDHQuery &pdh, error_list &errors) {
  // Enumerate before taking the lock: it is a round of PDH calls, and checks
  // reading the counters wait on the lock meanwhile.
  std::list<std::string> expand_errors;
  const PDH::PDHQuery::expansion_list expansions = pdh.expand_instances(expand_errors);
  for (const std::string &e : expand_errors) {
    NSC_DEBUG_MSG("Failed to expand instances, keeping the current ones: " + e);
  }
  if (expansions.empty()) return;

  boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!writeLock.owns_lock()) {
    errors.emplace_back("Failed to get mutex for refreshing PDH counter instances");
    return;
  }
  const PDH::PDHQuery::instance_changes changes = pdh.apply_instances(expansions);
  for (const PDH::PDHQuery::instance_changes::entry &r : changes.removed) {
    // The same key write_metrics() builds; without this a departed instance
    // would keep publishing its last value.
    const std::string key = "pdh." + r.first + "." + r.second;
    metrics.erase(key);
    metric_dimensions.erase(key);
    NSC_DEBUG_MSG("Counter instance is gone, no longer collecting: " + r.second);
  }
  for (const PDH::PDHQuery::instance_changes::entry &a : changes.added) {
    NSC_DEBUG_MSG("New counter instance, now collecting: " + a.second);
  }
  for (const PDH::PDHQuery::instance_changes::entry &a : changes.reopened) {
    NSC_DEBUG_MSG("Counter instance had no data, re-added it: " + a.second);
  }
  for (const std::string &e : changes.errors) {
    // Usually an instance that went away again between the expansion and
    // now; the next refresh tries again if it is still listed.
    NSC_DEBUG_MSG("Failed to add counter instance: " + e);
  }
}

bool pdh_thread::store_tick(const cpu_reading *cpu_read, const load_fold *fold, const spi_container &handles, PDH::PDHQuery *pdh, const bool with_metrics,
                            error_list &errors) {
  if (cpu_read == nullptr && fold == nullptr && !with_metrics && pdh == nullptr) return true;
  boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!writeLock.owns_lock()) {
    errors.emplace_back("Failed to get mutex for writing");
    if (cpu_read != nullptr) {
      // Still an attempt: a writer that can never get the lock must read as
      // failing, not as a collector that has not tried yet - or
      // warmup-state=ok would turn a starved collector into a permanent OK.
      const boost::lock_guard<boost::mutex> guard(cpu_sampling_mutex_);
      cpu_sampling_.failed("the collector could not get its lock to store the sample");
    }
    return false;
  }
  if (cpu_read != nullptr) {
    // A failed read is not pushed: it would enter the averages as an idle CPU.
    if (cpu_read->ok) cpu.push(cpu_read->load);
    const boost::lock_guard<boost::mutex> guard(cpu_sampling_mutex_);
    if (cpu_read->ok) {
      cpu_sampling_.succeeded();
    } else {
      cpu_sampling_.failed(cpu_read->error);
    }
  }
  if (fold != nullptr) fold_load_avg(*fold);
  // The predefined counters are sampled whether or not metrics are written:
  // check_pdh reads them too.
  const bool gathered = pdh == nullptr || gather_counters(*pdh, errors);
  if (with_metrics && gathered) write_metrics(handles, errors);
  if (pdh != nullptr) {
    // The counters added last tick have now had their second sample, so
    // readers may have them.
    for (const PDH::pdh_instance &instance : unpublished_) lookups_[instance->get_name()] = instance;
    unpublished_.clear();
  }
  return true;
}

// Caller must hold the unique (write) lock on mutex_.
bool pdh_thread::gather_counters(PDH::PDHQuery &pdh, error_list &errors) {
  try {
    pdh.gatherData();
    return true;
  } catch (const PDH::pdh_exception &e) {
    if (first_time) {
      // If this is the first run an error will be thrown since the data is not yet available
      // This is "ok" but perhaps another solution would be better, but this works :)
      first_time = false;
    } else {
      errors.push_back("Failed to query performance counters: " + e.reason());
    }
  } catch (...) {
    errors.emplace_back("Failed to query performance counters: ");
  }
  return false;
}

// Caller must hold the unique (write) lock on mutex_.
void pdh_thread::write_metrics(const spi_container &handles, error_list &errors) {
  try {
    for (const lookup_type::value_type &e : lookups_) {
      if (e.second->has_instances()) {
        const std::string family = "pdh." + e.first;
        for (const PDH::pdh_instance &i : e.second->get_instances()) {
          const std::string key = family + "." + i->get_name();
          metrics[key] = i->get_int_value();
          dimension d;
          d.family = family;
          d.instance = i->get_name();
          metric_dimensions[key] = d;
        }
      } else {
        metrics["pdh." + e.first] = e.second->get_int_value();
      }
    }

    metrics["procs.handles"] = handles.handles;
    metrics["procs.threads"] = handles.threads;
    metrics["procs.procs"] = handles.procs;
  } catch (const PDH::pdh_exception &e) {
    errors.push_back("Failed to read performance counters: " + e.reason());
  } catch (...) {
    errors.emplace_back("Failed to read performance counters");
  }
}

/**
 * Thread that collects the data every "CHECK_INTERVAL" seconds.
 *
 * @date 03-13-2004
 *
 * @bug If we have "custom named" counters ?
 * @bug This whole concept needs work I think.
 */
void pdh_thread::thread_proc() {
  // Hold the data mutex for the duration of setup so readers cannot observe
  // half-built counter state. Taken here rather than in the constructor: a
  // mutex must be released by the thread that acquired it, and the previous
  // arrangement (lock in the ctor, unlock at the end of setup below) released
  // it from this thread instead - undefined behaviour that only worked because
  // boost::shared_mutex does not track ownership. It also left the mutex
  // locked forever, and destroyed while locked, on any path where this thread
  // never reached the unlock (an exception during load, a pdh_thread that was
  // constructed but never started).
  //
  // The scoped lock also releases on every exit path from setup, not just the
  // success path, so a throw here no longer wedges every accessor.
  boost::unique_lock<boost::shared_mutex> setup_lock(mutex_);

  memory_checks::realtime::helper memory_helper(core_, plugin_id);
  process_checks::realtime::helper process_helper(core_, plugin_id);

  try {
    if (subsystem == "fast" || subsystem == "auto" || subsystem == "default") {
      PDH::factory::set_native();
    } else if (subsystem == "thread-safe") {
      PDH::factory::set_thread_safe();
    } else {
      NSC_LOG_ERROR_STD("Unknown PDH subsystem valid values are: fast (default) and thread-safe");
    }
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to initialize PDH subsystem: ", e);
  } catch (...) {
    NSC_LOG_ERROR("Failed to initialize PDH subsystem");
  }

  PDH::PDHQuery pdh;
  bool check_pdh = false;

  // Set the English locale before any PDH calls so that English counter paths
  // resolve correctly on non-English Windows (the PdhAddEnglishCounter
  // fallback in pdh_counters.cpp is a safety net, not a substitute).
  SetThreadLocale(MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT));

  // The predefined counters are added by the loop below, right after its
  // first gather, one at a time: one that does not exist (perflib still
  // registering after boot, or a counter a service registers when it starts)
  // no longer fails the others, and is retried until it does (#634).
  counter_set_.configure(configs_);

  bool has_mem_realtime = !mem_filters_.empty() || !legacy_filters_.empty();
  bool has_cpu_realtime = !cpu_filters_.empty() || !legacy_filters_.empty();
  bool has_proc_realtime = !proc_filters_.empty();
  bool has_realtime = has_mem_realtime || has_cpu_realtime || has_proc_realtime;
  if (!legacy_filters_.empty()) {
    NSC_LOG_MESSAGE("You are using legacy filters in check system, please migrate to new filters...");
  }
  cpu_filter_helper cpu_helper(core_, plugin_id);
  for (const std::shared_ptr<filters::legacy::filter_config_object> &object : legacy_filters_.get_object_list()) {
    if (object->check == "memory") {
      memory_helper.add_obj(std::make_shared<filters::mem::filter_config_object>(*object));
    } else {
      try {
        check_cpu_filter::runtime_data data;
        for (const std::string &d : object->data) {
          data.add(d);
        }
        cpu_helper.add_item(std::make_shared<filters::cpu::filter_config_object>(*object), data, "system.cpu");
      } catch (const std::exception &e) {
        NSC_LOG_ERROR_EXR("Skipping legacy CPU filter '" + object->get_alias() + "' (invalid time spec): ", e);
      }
    }
  }
  for (const std::shared_ptr<filters::mem::filter_config_object> &object : mem_filters_.get_object_list()) {
    memory_helper.add_obj(object);
  }
  for (const std::shared_ptr<filters::cpu::filter_config_object> &object : cpu_filters_.get_object_list()) {
    try {
      check_cpu_filter::runtime_data data;
      if (object->data.empty()) {
        // No explicit `time` configured: default to one window (parity with
        // the Linux implementation) so the filter actually produces rows.
        data.add("1m");
      } else {
        for (const std::string &d : object->data) {
          data.add(d);
        }
      }
      cpu_helper.add_item(object, data, "system.cpu");
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("Skipping CPU filter '" + object->get_alias() + "' (invalid time spec): ", e);
    }
  }
  for (const std::shared_ptr<filters::proc::filter_config_object> &object : proc_filters_.get_object_list()) {
    process_helper.add_obj(object);
  }

  cpu_helper.touch_all();
  memory_helper.boot();
  process_helper.boot();

  // `run on startup` submissions are delivered from inside the 1 Hz loop
  // below rather than here: this thread starts while later plugins (the
  // destinations of the filters) may still be loading, so the first attempt
  // waits a tick and failed submissions are retried until the destination's
  // channel exists.
  bool realtime_startup_done = false;

  DWORD waitStatus = 0;
  int i = 0;

  if (has_realtime) NSC_DEBUG_MSG("Real time checks enabled");

  // Setup is done: publish the collector state to readers.
  setup_lock.unlock();

  const std::set<std::string> disabled = disable_list::parse(disable_);
  for (const std::string &token : disabled) {
    if (disable_list::known_tokens().count(token) == 0) {
      NSC_LOG_ERROR("Ignoring unknown value in disable: '" + token +
                    "' (valid values: battery, cpu, cpu_frequency, handles, load, metrics, network, os_updates, pdh, temperature)");
    }
  }
  // network, temperature, cpu_frequency, battery and os_updates now run on
  // aux_thread_proc(); their disable handling lives there (#1378).
  const bool disable_handles = disabled.count("handles") > 0;
  if (disable_handles) {
    NSC_LOG_MESSAGE("WARNING: handle checking is disabled");
  }
  const bool disable_cpu = disabled.count("cpu") > 0;
  if (disable_cpu) {
    NSC_LOG_MESSAGE("WARNING: cpu checking is disabled");
  }
  const bool disable_metrics = disabled.count("metrics") > 0;
  if (disable_metrics) {
    NSC_LOG_MESSAGE("WARNING: metrics writing is disabled");
  }
  const bool disable_pdh = disabled.count("pdh") > 0;
  if (disable_pdh) {
    check_pdh = false;
    NSC_LOG_MESSAGE("WARNING: pdh writing is disabled");
  } else if (configs_.empty()) {
    NSC_LOG_MESSAGE("Not checking PDH data: no counters are configured");
  }
  const bool disable_load = disabled.count("load") > 0;
  if (disable_load) {
    NSC_LOG_MESSAGE("WARNING: load average sampling is disabled");
  }

  // Dedicated single-counter query for the synthetic load average: the ready
  // queue depth sampled every tick. Kept separate from the user-configured
  // `pdh` query above so `disable = pdh` and user counter failures do not take
  // check_load down with them. On failure (e.g. corrupt perflib) the load
  // degrades to the CPU-utilization component only.
  PDH::PDHQuery load_query;
  PDH::pdh_instance queue_counter;
  bool check_queue = false;
  bool queue_error_logged = false;
  if (!disable_load) {
    try {
      PDH::pdh_object obj;
      obj.set_counter("\\System\\Processor Queue Length");
      obj.set_alias("system_load_queue");
      obj.set_strategy_static();
      obj.set_type("double");
      obj.set_resolution("english");
      queue_counter = PDH::factory::create(obj);
      load_query.addCounter(queue_counter);
      load_query.open();
      load_query.collect();
      check_queue = true;
    } catch (const std::exception &e) {
      NSC_LOG_MESSAGE("\\System\\Processor Queue Length is unavailable; check_load will report CPU-utilization-based load only: " +
                      utf8::utf8_from_native(e.what()));
    } catch (...) {
      NSC_LOG_MESSAGE("\\System\\Processor Queue Length is unavailable; check_load will report CPU-utilization-based load only");
    }
  }
  // Page faults per second, for system.pressure. Its own query for the same
  // reason the queue has one: a counter that cannot be added (a corrupt
  // perflib) takes nothing else down with it. English resolution, so the
  // path resolves on a localised Windows. Not sampled when metrics are off,
  // since nothing else reads it.
  PDH::PDHQuery pressure_query;
  PDH::pdh_instance page_faults_counter;
  bool check_page_faults = false;
  bool page_faults_error_logged = false;
  if (!disable_metrics) {
    try {
      PDH::pdh_object obj;
      obj.set_counter("\\Memory\\Page Faults/sec");
      obj.set_alias("system_pressure_page_faults");
      obj.set_strategy_static();
      obj.set_type("double");
      obj.set_resolution("english");
      page_faults_counter = PDH::factory::create(obj);
      pressure_query.addCounter(page_faults_counter);
      pressure_query.open();
      // A rate: the first collect is the baseline the first gather divides by.
      pressure_query.collect();
      check_page_faults = true;
    } catch (const std::exception &e) {
      NSC_LOG_MESSAGE("\\Memory\\Page Faults/sec is unavailable; system.pressure will not carry page faults: " + utf8::utf8_from_native(e.what()));
    } catch (...) {
      NSC_LOG_MESSAGE("\\Memory\\Page Faults/sec is unavailable; system.pressure will not carry page faults");
    }
  }
  spi_container handles;
  DWORD sleep_ms = 1000;
  ULONGLONG last_overrun_warning = 0;
  // $INSTANCE$ counters are expanded once, when they are added to the query;
  // instances come and go after that (a PhysicalDisk per signed-in user on an
  // RDS host with User Profile Disks), so they are expanded again every
  // minute, or sooner once a counter has gone stale - but not more often than
  // every ten seconds, as a counter can be stale for reasons a new expansion
  // does not change.
  const ULONGLONG instance_refresh_ms = 60000;
  const ULONGLONG stale_instance_refresh_ms = 10000;
  ULONGLONG last_instance_refresh = nscpGetTickCount64();
  ULONGLONG last_load_tick = 0;  // tick_start of the previous load fold (0 = none yet)
  // Attempts at the predefined counters: the first on the first tick, then
  // on the retry schedule for as long as any is missing.
  unsigned counter_attempts = 0;
  ULONGLONG next_counter_attempt = 0;
  do {
    const ULONGLONG tick_start = nscpGetTickCount64();
    std::list<std::string> errors;
    {
      if (!disable_handles && i == 0) {
        try {
          handles = fetch_spi(errors);
        } catch (...) {
          errors.emplace_back("Failed to get handles");
        }
      }
      cpu_reading cpu_read;
      if (!disable_cpu) {
        try {
          if (read_core_load) {
            cpu_read.load = windows::system_info::get_cpu_load_per_core();
          } else {
            cpu_read.load = windows::system_info::get_cpu_load_total();
          }
          cpu_read.ok = true;
        } catch (const std::exception &e) {
          cpu_read.error = utf8::utf8_from_native(e.what());
          errors.emplace_back("Failed to get cpu load: " + cpu_read.error);
        } catch (...) {
          cpu_read.error = "unknown error";
          errors.emplace_back("Failed to get cpu load");
        }
      }
      double queue = 0.0;
      pressure_sample pressure;
      if (!disable_load) {
        if (check_queue) {
          try {
            load_query.gatherData();
            queue = queue_counter->get_float_value();
            pressure.has_processor_queue = true;
            pressure.processor_queue = queue < 0.0 ? 0.0 : queue;
          } catch (const std::exception &e) {
            queue = 0.0;
            if (!queue_error_logged) {
              queue_error_logged = true;
              NSC_LOG_ERROR("Failed to read processor queue length (load averages degrade to CPU utilization only): " + utf8::utf8_from_native(e.what()));
            }
          } catch (...) {
            queue = 0.0;
            if (!queue_error_logged) {
              queue_error_logged = true;
              NSC_LOG_ERROR("Failed to read processor queue length (load averages degrade to CPU utilization only)");
            }
          }
        }
      }
      if (check_page_faults) {
        try {
          pressure_query.gatherData();
          const double faults = page_faults_counter->get_float_value();
          pressure.has_page_faults = true;
          pressure.page_faults_per_sec = faults < 0.0 ? 0.0 : faults;
        } catch (const std::exception &e) {
          if (!page_faults_error_logged) {
            page_faults_error_logged = true;
            NSC_LOG_ERROR("Failed to read page faults/sec (system.pressure will not carry it): " + utf8::utf8_from_native(e.what()));
          }
        } catch (...) {
          if (!page_faults_error_logged) {
            page_faults_error_logged = true;
            NSC_LOG_ERROR("Failed to read page faults/sec (system.pressure will not carry it)");
          }
        }
      }
      {
        const boost::lock_guard<boost::mutex> guard(pressure_mutex_);
        pressure_ = pressure;
      }
      // Decay over the time actually elapsed since the previous fold: the
      // loop targets 1 Hz but runs long whenever a tick overruns. A tick that
      // could not take the lock folded nothing, so its interval is carried
      // into the next one instead of being dropped.
      const double elapsed_seconds = last_load_tick == 0 ? 1.0 : static_cast<double>(tick_start - last_load_tick) / 1000.0;
      load_fold fold;
      if (!disable_load) fold = prepare_load_fold(queue, cpu_read.ok, cpu_read.load, handles, elapsed_seconds);
      // One exclusive lock for the CPU sample, the load fold and the metrics.
      const bool stored =
          store_tick(disable_cpu ? nullptr : &cpu_read, disable_load ? nullptr : &fold, handles, check_pdh ? &pdh : nullptr, !disable_metrics, errors);
      if (stored && !disable_load) last_load_tick = tick_start;
    }
    // Try the predefined counters not in the query yet: on the schedule, or
    // on this tick when check_pdh reload=true asked. After the gather, so that
    // the first sample retry_counters() takes leaves a full tick before the
    // next one.
    const bool retry_requested = retry_requested_.exchange(false);
    const bool attempt_due = tick_start >= next_counter_attempt;
    if (!disable_pdh && !counter_set_.complete() && (retry_requested || attempt_due)) {
      {
        boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
        if (writeLock.owns_lock()) {
          retry_counters(pdh);
          // Once opened, the query stays gathered: a query a reload left
          // closed is reopened by the gather (or the next add), not by
          // turning gathering off.
          check_pdh = check_pdh || pdh.is_open();
        } else {
          errors.emplace_back("Failed to get mutex for adding performance counters");
        }
      }
      // A requested attempt also counts as the scheduled one when that was
      // due, so the two do not run back to back.
      if (attempt_due) next_counter_attempt = nscpGetTickCount64() + pdh_counters::retry_schedule::delay_ms(counter_attempts++);
      if (counter_attempts == 1 && !counter_set_.complete()) {
        NSC_LOG_MESSAGE(str::xtos(counter_set_.unresolved().size()) + " of " + str::xtos(configs_.size()) +
                        " performance counters are not available yet; retrying them in the background");
        for (const pdh_counters::unresolved_counter &c : counter_set_.unresolved()) {
          NSC_DEBUG_MSG("Counter " + c.config.alias + " not yet available, will retry: " + c.error);
        }
      }
      // Once the fast attempts are spent, every attempt reports the counters
      // still missing that it has not reported yet.
      if (counter_attempts > pdh_counters::retry_schedule::fast_attempts) report_missing_counters();
    }
    if (check_pdh && pdh.has_instance_counters()) {
      const ULONGLONG since_refresh = tick_start - last_instance_refresh;
      if (since_refresh >= instance_refresh_ms || (since_refresh >= stale_instance_refresh_ms && pdh.has_stale_counters())) {
        last_instance_refresh = tick_start;
        try {
          refresh_pdh_instances(pdh, errors);
        } catch (const std::exception &e) {
          errors.push_back("Failed to refresh PDH counter instances: " + utf8::utf8_from_native(e.what()));
        } catch (...) {
          errors.emplace_back("Failed to refresh PDH counter instances");
        }
      }
    }
    // network, temperature, cpu_frequency, battery and os_updates are collected
    // on aux_thread_proc() so a slow WMI provider cannot freeze this 1 Hz loop
    // (#1378).
    try {
      if (i == 0 && !has_proc_realtime && process_history_enabled) process_history.fetch();
    } catch (const nsclient::nsclient_exception &e) {
      errors.push_back("Failed to get process history: " + e.reason());
    } catch (const std::exception &e) {
      errors.push_back("Failed to get process history: " + utf8::utf8_from_native(e.what()));
    } catch (...) {
      errors.emplace_back("Failed to get process history");
    }
    if (process_cpu_enabled) {
      try {
        sample_process_cpu(errors);
      } catch (...) {
        errors.emplace_back("Failed to sample process CPU");
      }
    }
    if (!realtime_startup_done) {
      const bool cpu_done = cpu_helper.process_startup();
      const bool mem_done = memory_helper.process_startup();
      const bool proc_done = process_helper.process_startup();
      realtime_startup_done = cpu_done && mem_done && proc_done;
    }
    if (has_realtime && i == (min_threshold_ - 1)) {
      if (has_cpu_realtime) cpu_helper.process_items(this);
      if (has_mem_realtime) memory_helper.check();
      if (has_proc_realtime) {
        try {
          std::set<std::string> running_exes = process_helper.check_shared();
          if (process_history_enabled) {
            process_history.fetch(running_exes);
          }
        } catch (const nsclient::nsclient_exception &e) {
          errors.push_back("Failed to check processes: " + e.reason());
        } catch (const std::exception &e) {
          errors.push_back("Failed to check processes: " + utf8::utf8_from_native(e.what()));
        } catch (...) {
          errors.emplace_back("Failed to check processes");
        }
      }
      // Snapshot per-filter match counts so get_realtime_filter_counts() can
      // surface them without exposing the per-helper item lists.
      {
        boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
        if (writeLock.owns_lock()) {
          if (has_cpu_realtime) {
            for (const auto &c : cpu_helper.get_counts()) realtime_filter_counts_[c.first] = c.second;
          }
          if (has_mem_realtime) {
            for (const auto &c : memory_helper.get_counts()) realtime_filter_counts_[c.first] = c.second;
          }
          if (has_proc_realtime) {
            for (const auto &c : process_helper.get_counts()) realtime_filter_counts_[c.first] = c.second;
          }
        } else {
          errors.emplace_back("Failed to get mutex for realtime filter counts");
        }
      }
    }
    if (i++ > min_threshold_) i = 0;
    for (const std::string &s : errors) {
      NSC_LOG_ERROR(s);
    }
    const ULONGLONG elapsed_ms = nscpGetTickCount64() - tick_start;
    if (elapsed_ms >= 1000) {
      sleep_ms = 0;
      if (tick_start - last_overrun_warning >= 300000) {
        last_overrun_warning = tick_start;
        NSC_LOG_MESSAGE("WARNING: PDH collection took " + str::xtos(elapsed_ms) + "ms, exceeding the 1-second cadence");
      }
    } else {
      sleep_ms = static_cast<DWORD>(1000 - elapsed_ms);
    }
  } while ((waitStatus = WaitForSingleObject(stop_signal_.native_handle(), sleep_ms)) == WAIT_TIMEOUT);
  if (waitStatus != WAIT_OBJECT_0) {
    NSC_LOG_ERROR("Something odd happened when terminating PDH collection thread!");
    return;
  }

  if (check_pdh) {
    boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!writeLock.owns_lock()) {
      NSC_LOG_ERROR("Failed to get Mute when closing thread!");
    }
    try {
      pdh.close();
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("Failed to close performance counters: ", e);
    }
  }
}

namespace {
// Run one auxiliary collection, logging any failure. The collections are
// independent, so one failing must never stop the others.
template <class Fetcher>
void run_fetch(const std::string &what, Fetcher fetch) {
  try {
    fetch();
  } catch (const wmi_impl::wmi_aborted &) {
    // The collector is stopping and the fetch let go of its WMI query; the
    // previous sample stays published, so this is not an error.
    NSC_DEBUG_MSG("Aborted collecting " + what + ": collector is stopping");
  } catch (const nsclient::nsclient_exception &e) {
    NSC_LOG_ERROR("Failed to get " + what + ": " + e.reason());
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("Failed to get " + what + ": " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    NSC_LOG_ERROR("Failed to get " + what);
  }
}
}  // namespace

void pdh_thread::aux_thread_proc() {
  // Collect the every-~12s metrics that query WMI or other providers which can
  // block for tens of seconds when a backing service restarts (network via the
  // Win32_PerfRawData classes maintained by WmiApSrv, temperature, cpu
  // frequency, battery, os_updates). Running them here rather than on the 1 Hz
  // thread_proc means such a stall costs only a one-cycle-stale metric instead
  // of freezing CPU/memory/PDH/realtime sampling (#1378).
  const std::set<std::string> disabled = disable_list::parse(disable_);
  const bool disable_network = disabled.count("network") > 0;
  if (disable_network) NSC_LOG_MESSAGE("WARNING: network checking is disabled");
  const bool disable_temperature = disabled.count("temperature") > 0;
  if (disable_temperature) NSC_LOG_MESSAGE("WARNING: temperature checking is disabled");
  const bool disable_cpu_frequency = disabled.count("cpu_frequency") > 0;
  if (disable_cpu_frequency) NSC_LOG_MESSAGE("WARNING: cpu frequency checking is disabled");
  const bool disable_battery = disabled.count("battery") > 0;
  if (disable_battery) NSC_LOG_MESSAGE("WARNING: battery checking is disabled");
  const bool disable_os_updates = disabled.count("os_updates") > 0;
  if (disable_os_updates) NSC_LOG_MESSAGE("WARNING: OS updates checking is disabled");

  // Match the previous cadence: thread_proc ran these once every
  // (min_threshold_ + 2) one-second ticks.
  const DWORD interval_ms = static_cast<DWORD>((min_threshold_ + 2) * 1000);

  // WMI needs COM initialised on this thread (MTA; CoInitializeSecurity is
  // process-global and deliberately not touched). COM can fail transiently
  // under boot-time resource pressure, so a failure must not permanently kill
  // these collections: retry once per cycle until it succeeds, logging the
  // first failure and the recovery rather than an error every interval.
  std::unique_ptr<com_helper::mta_scope> com;
  bool com_failure_logged = false;
  // services.problems: first refresh at once, then every refresh_seconds (on
  // the first cycle after it is due).
  ULONGLONG last_services_refresh = 0;
  bool services_refreshed = false;

  DWORD wait_status;
  do {
    // Before the WMI fetches below, which can stall on their providers; this
    // needs no COM, only the service control manager.
    if (diagnostics_services) {
      const ULONGLONG now = nscpGetTickCount64();
      if (!services_refreshed || now - last_services_refresh >= static_cast<ULONGLONG>(service_tables::refresh_seconds) * 1000) {
        services_refreshed = true;
        last_services_refresh = now;
        refresh_service_problems();
      }
    }
    if (!com || !com->is_ready()) {
      com = std::make_unique<com_helper::mta_scope>();
      if (com->is_ready()) {
        if (com_failure_logged) NSC_LOG_MESSAGE("COM initialised on the CheckSystem auxiliary collector thread; collection resumed");
      } else if (!com_failure_logged) {
        com_failure_logged = true;
        NSC_LOG_ERROR("Failed to initialise COM on the CheckSystem auxiliary collector thread (hr=" + str::xtos(static_cast<long>(com->result())) +
                      "); network/temperature/cpu-frequency/battery/os-updates collection delayed until it succeeds");
      }
    }
    if (com->is_ready()) {
      // Re-check the stop signal between fetches: each one can block on its
      // provider, and stop() joins this thread, so a stop that lands during
      // one fetch must not start the next (#1504).
      const auto stop_requested = [this] { return WaitForSingleObject(stop_signal_.native_handle(), 0) == WAIT_OBJECT_0; };
      // Every fetch is handed the stop signal so that a WMI provider stall
      // (or the WUA search below) is abandoned as soon as stop() fires.
      if (!disable_network && !stop_requested()) run_fetch("network metrics", [this] { network.fetch(&stop_signal_); });
      if (!disable_temperature && !stop_requested()) run_fetch("temperature metrics", [this] { temperature.fetch(&stop_signal_); });
      if (!disable_cpu_frequency && !stop_requested()) run_fetch("CPU frequency metrics", [this] { cpu_frequency.fetch(&stop_signal_); });
      if (!disable_battery && !stop_requested()) run_fetch("battery metrics", [this] { battery.fetch(&stop_signal_); });
      // os_updates.fetch() is a no-op until its internal TTL has elapsed
      // (default 1h). The search itself can take minutes; when stop() fires
      // this stops waiting for it and the search finishes on its own thread
      // (see wua_search in check_os_updates.cpp).
      if (!disable_os_updates && !stop_requested()) {
        run_fetch("OS updates metrics", [this] {
          if (!os_updates.fetch(&stop_signal_)) NSC_DEBUG_MSG("Not waiting for the OS updates search: collector is stopping");
        });
      }
    }
  } while ((wait_status = WaitForSingleObject(stop_signal_.native_handle(), interval_ms)) == WAIT_TIMEOUT);
  if (wait_status != WAIT_OBJECT_0) {
    // Only our own stop() should ever end this loop; anything else (a failed
    // wait on a bad handle, an abandoned mutex result) deserves a trace rather
    // than a silent, permanent end to these collections.
    NSC_LOG_ERROR("Something odd happened when terminating the CheckSystem auxiliary collection thread (wait result " + str::xtos(wait_status) + ")");
  }
}

void pdh_thread::add_samples(std::shared_ptr<nscapi::settings_proxy> settings) {
  mem_filters_.add_samples(settings);
  cpu_filters_.add_samples(settings);
  proc_filters_.add_samples(settings);
  legacy_filters_.add_samples(settings);
}

pdh_thread::non_atomic_count_map pdh_thread::get_realtime_filter_counts() {
  boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(1));
  if (!readLock.owns_lock()) {
    NSC_LOG_ERROR("Failed to get Mutex for: realtime filter counts");
    return non_atomic_count_map();
  }
  return non_atomic_count_map(realtime_filter_counts_);
}

std::map<std::string, long long> pdh_thread::get_int_value(std::string counter) {
  std::map<std::string, long long> ret;
  boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!readLock.owns_lock()) {
    NSC_LOG_ERROR("Failed to get Mutex for: " + counter);
    return ret;
  }

  const auto it = lookups_.find(counter);
  if (it == lookups_.end()) {
    NSC_LOG_ERROR("Counter was not found: " + counter);
    return ret;
  }
  const PDH::pdh_instance ptr = (*it).second;
  if (ptr->has_instances()) {
    for (const PDH::pdh_instance &i : ptr->get_instances()) {
      ret[i->get_name()] = i->get_int_value();
    }
  } else {
    ret[ptr->get_name()] = ptr->get_int_value();
  }
  return ret;
}

std::map<std::string, double> pdh_thread::get_value(std::string counter) {
  std::map<std::string, double> ret;
  boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!readLock.owns_lock()) {
    NSC_LOG_ERROR("Failed to get Mutex for: " + counter);
    return ret;
  }

  const auto it = lookups_.find(counter);
  if (it == lookups_.end()) {
    NSC_LOG_ERROR("Counter was not found: " + counter);
    return ret;
  }
  const PDH::pdh_instance ptr = it->second;
  if (ptr->has_instances()) {
    for (const PDH::pdh_instance &i : ptr->get_instances()) {
      ret[i->get_name()] = i->get_value();
    }
  } else {
    ret[ptr->get_name()] = ptr->get_value();
  }
  return ret;
}

std::map<std::string, double> pdh_thread::get_average(std::string counter, long seconds) {
  std::map<std::string, double> ret;
  boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!readLock.owns_lock()) {
    NSC_LOG_ERROR("Failed to get Mutex for: " + counter);
    return ret;
  }

  const auto it = lookups_.find(counter);
  if (it == lookups_.end()) {
    NSC_LOG_ERROR("Counter was not found: " + counter);
    return ret;
  }
  const PDH::pdh_instance ptr = it->second;
  if (ptr->has_instances()) {
    for (const PDH::pdh_instance &i : ptr->get_instances()) {
      ret[i->get_name()] = i->get_average(seconds);
    }
  } else {
    ret[ptr->get_name()] = ptr->get_average(seconds);
  }
  return ret;
}

network_check::nics_type pdh_thread::get_network() { return network.get(); }

temperature_check::zones_type pdh_thread::get_temperature() { return temperature.get(); }

cpu_frequency_check::cpus_type pdh_thread::get_cpu_frequency() { return cpu_frequency.get(); }

battery_check::batteries_type pdh_thread::get_battery() { return battery.get(); }
os_updates_check::os_updates_obj pdh_thread::get_os_updates() { return os_updates.get(); }

process_history_check::history_type pdh_thread::get_process_history() { return process_history.get(); }

bool pdh_thread::is_disabled(const std::string &token) const { return disable_list::parse(disable_).count(token) > 0; }

process_tables::sample pdh_thread::get_process_tables() {
  const boost::lock_guard<boost::mutex> guard(process_tables_mutex_);
  return process_tables_;
}

void pdh_thread::refresh_service_problems() {
  service_tables::sample fresh;
  try {
    fresh = service_checks::collect_problems();
  } catch (const nsclient::nsclient_exception &e) {
    fresh = service_tables::failed_sample(e.reason(), static_cast<std::int64_t>(std::time(nullptr)));
  } catch (const std::exception &e) {
    fresh = service_tables::failed_sample(utf8::utf8_from_native(e.what()), static_cast<std::int64_t>(std::time(nullptr)));
  }
  // Log a failure once, not every refresh, and its recovery.
  const boost::lock_guard<boost::mutex> guard(service_problems_mutex_);
  if (!fresh.error.empty() && fresh.error != service_problems_.error) NSC_LOG_ERROR("Failed to read the services for services.problems: " + fresh.error);
  if (fresh.error.empty() && !service_problems_.error.empty()) NSC_LOG_MESSAGE("services.problems: reading the services again");
  service_problems_ = std::move(fresh);
}

service_tables::sample pdh_thread::get_service_problems() {
  const boost::lock_guard<boost::mutex> guard(service_problems_mutex_);
  return service_problems_;
}

process_checks::cpu_delta_map pdh_thread::get_process_cpu_deltas() {
  boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(1));
  if (!readLock.owns_lock()) {
    NSC_LOG_ERROR("Failed to get Mutex for: process CPU deltas");
    return process_checks::cpu_delta_map();
  }
  return process_checks::cpu_delta_map(proc_cpu_deltas_);
}

boost::optional<sampling::status> pdh_thread::cpu_status() {
  boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!readLock.owns_lock()) {
    NSC_LOG_ERROR("Failed to get Mutex for: cpu");
    return boost::none;
  }
  const boost::lock_guard<boost::mutex> guard(cpu_sampling_mutex_);
  return cpu_sampling_.get(cpu.has_data());
}

std::map<std::string, windows::system_info::load_entry> pdh_thread::get_cpu_load(long seconds) {
  std::map<std::string, windows::system_info::load_entry> ret;
  if (this->use_pdh_for_cpu) {
    const std::map<std::string, double> kernel = this->get_average("cpu_kernel", seconds);
    const std::map<std::string, double> total = this->get_average("cpu_total", seconds);
    // The expanded counters are named <alias>_<instance tag>. One row map is
    // built from the tags of both, so a CPU's kernel and total time land on
    // the same row even when one counter is missing an instance.
    auto tag_of = [](const std::string &name, const std::string &alias) {
      const std::string prefix = alias + "_";
      return name.compare(0, prefix.size(), prefix) == 0 ? name.substr(prefix.size()) : name;
    };
    std::set<std::string> tags;
    for (const auto &k : kernel) tags.insert(tag_of(k.first, "cpu_kernel"));
    for (const auto &k : total) tags.insert(tag_of(k.first, "cpu_total"));
    const auto rows = cpu_reader::rows(tags);
    auto row_for = [&ret, &rows](const std::string &tag) -> windows::system_info::load_entry * {
      const auto it = rows.find(tag);
      if (it == rows.end()) return nullptr;
      const cpu_reader::row &r = it->second;
      if (ret.find(r.name) == ret.end()) {
        auto entry = windows::system_info::load_entry();
        entry.core = r.core;
        ret[r.name] = entry;
      }
      return &ret[r.name];
    };
    for (const auto &k : kernel) {
      if (auto *row = row_for(tag_of(k.first, "cpu_kernel"))) row->kernel = k.second;
    }
    for (const auto &k : total) {
      if (auto *row = row_for(tag_of(k.first, "cpu_total"))) {
        row->user = k.second - row->kernel;
        row->idle = 100 - k.second;
      }
    }
    // When the agent chose PDH itself (a host with several processor
    // groups) and the counters give nothing - they could not be added, or
    // have not resolved - fall back to the native reader: one group's load
    // is better than the empty state this host did not answer with before.
    if (!ret.empty() || pdh_cpu_reason.empty()) return ret;
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) NSC_LOG_MESSAGE("check_cpu: the PDH CPU counters give no data, so CPU load is read natively, which only sees one processor group");
  }
  if (is_disabled("cpu")) {
    // The sampler never feeds the buffer when disabled; returning the buffer
    // contents would present frozen zeros as fresh samples (#1368).
    return ret;
  }
  windows::system_info::cpu_load load;
  {
    boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) {
      NSC_LOG_ERROR("Failed to get Mutex for: cpu");
      return ret;
    }
    load = cpu.get_average(seconds);
  }
  ret["total"] = load.total;
  int i = 0;
  for (const windows::system_info::load_entry &l : load.core) ret["core " + str::xtos(i++)] = l;
  return ret;
}

pdh_thread::load_fold pdh_thread::prepare_load_fold(const double queue, const bool have_cpu, const windows::system_info::cpu_load &load,
                                                    const spi_container &spi, const double elapsed_seconds) {
  load_fold fold;
  fold.queue = queue < 0.0 ? 0.0 : queue;
  fold.elapsed_seconds = elapsed_seconds;
  fold.threads = spi.threads;
  fold.cores = load.cores;
  if (fold.cores <= 0) fold.cores = static_cast<long long>(windows::system_info::get_numberOfProcessorscores());
  if (have_cpu && fold.cores > 0) {
    // load.total.idle is the averaged idle percentage across all cores.
    double busy_fraction = (100.0 - load.total.idle) / 100.0;
    if (busy_fraction < 0.0) busy_fraction = 0.0;
    if (busy_fraction > 1.0) busy_fraction = 1.0;
    fold.busy_cores = busy_fraction * static_cast<double>(fold.cores);
  }
  return fold;
}

void pdh_thread::fold_load_avg(const load_fold &fold) {
  load_avg_.update(fold.queue, fold.busy_cores, fold.elapsed_seconds);
  if (fold.threads > 0) load_avg_.procs_total = fold.threads;
  if (fold.cores > 0) load_avg_.cores = fold.cores;
}

boost::optional<load_check::load_avg_state> pdh_thread::get_load_avg() {
  boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(1));
  if (!readLock.owns_lock()) {
    NSC_LOG_ERROR("Failed to get Mutex for: load average");
    return boost::none;
  }
  return load_avg_;
}

pdh_thread::pressure_sample pdh_thread::get_pressure() {
  const boost::lock_guard<boost::mutex> guard(pressure_mutex_);
  return pressure_;
}

pdh_thread::metrics_hash pdh_thread::get_metrics() {
  boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(1));
  if (!readLock.owns_lock()) {
    NSC_LOG_ERROR("Failed to get Mutex for: metrics");
    return metrics_hash();
  }
  return metrics_hash(metrics);
}

pdh_thread::dimension_hash pdh_thread::get_metric_dimensions() {
  boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(1));
  if (!readLock.owns_lock()) {
    NSC_LOG_ERROR("Failed to get Mutex for: metric dimensions");
    return dimension_hash();
  }
  return dimension_hash(metric_dimensions);
}

bool pdh_thread::start() {
  // Manual-reset, so a single signal in stop() releases both threads. See
  // threads::stop_signal for why the event is unnamed and why a failure here
  // must not start a thread.
  std::string error;
  if (!stop_signal_.create(error)) {
    NSC_LOG_ERROR("Failed to create stop event, the PDH collector is disabled: " + error);
    return false;
  }
  thread_ = threads::start_guarded_thread("checksystem collector", [this]() { this->thread_proc(); }, NSC_THREAD_REPORTER);
  aux_thread_ = threads::start_guarded_thread("checksystem aux collector", [this]() { this->aux_thread_proc(); }, NSC_THREAD_REPORTER);
  return true;
}
namespace {
// How long stop() waits quietly for the auxiliary collector before logging
// that a fetch is holding up the unload.
const long aux_join_warn_seconds = 5;
}  // namespace

bool pdh_thread::stop() {
  stop_signal_.signal();
  // Reset after joining so a second call (the destructor always calls stop())
  // is a no-op instead of joining an already-joined thread.
  if (thread_) {
    thread_->join();
    thread_.reset();
  }
  // aux_thread_ may be mid-fetch before it sees the event. The wait for a WUA
  // search ends on the signal, but a WMI provider stall still has to run its
  // course, so say so in the log rather than sit silently: an operator
  // watching a slow shutdown then knows which collector to look at (#1504).
  // The thread is never detached: it runs against this object and this
  // module's code, both of which are torn down right after stop() returns.
  if (aux_thread_) {
    if (!aux_thread_->timed_join(boost::posix_time::seconds(aux_join_warn_seconds))) {
      NSC_LOG_MESSAGE("CheckSystem auxiliary collector is still busy in a WMI/WUA fetch; waiting for it to finish before unloading");
      aux_thread_->join();
    }
    aux_thread_.reset();
  }
  // Release after both joins so a stop/start cycle gets a fresh, unsignalled
  // event instead of leaking one handle per cycle - the same invariant the
  // two realtime threads already had, which this copy was missing.
  stop_signal_.close();
  return true;
}

void pdh_thread::set_path(const std::string mem_path, const std::string cpu_path, const std::string proc_path, const std::string legacy_path) {
  mem_filters_.set_path(mem_path);
  cpu_filters_.set_path(cpu_path);
  proc_filters_.set_path(proc_path);
  legacy_filters_.set_path(legacy_path);
}

void pdh_thread::add_counter(const PDH::pdh_object &counter) {
  configs_.push_back(counter);
  // The counter path is the honest default description: it is what the
  // operator wrote, and it says more than nothing at all.
  counter_meta meta;
  meta.help = counter.help.empty() ? counter.path : counter.help;
  meta.unit = counter.unit;
  counter_meta_[counter.alias] = meta;
}

pdh_thread::counter_meta_map pdh_thread::get_counter_meta() {
  boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
  if (!readLock.owns_lock()) {
    NSC_LOG_ERROR("Failed to get Mutex for: counter metadata");
    return counter_meta_map();
  }
  return counter_meta_map(counter_meta_);
}

void pdh_thread::add_realtime_mem_filter(std::shared_ptr<nscapi::settings_proxy> proxy, std::string key, std::string query) {
  try {
    mem_filters_.add(proxy, key, query);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add command: " + utf8::cvt<std::string>(key), e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add command: " + utf8::cvt<std::string>(key));
  }
}
void pdh_thread::add_realtime_cpu_filter(std::shared_ptr<nscapi::settings_proxy> proxy, std::string key, std::string query) {
  try {
    cpu_filters_.add(proxy, key, query);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add command: " + utf8::cvt<std::string>(key), e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add command: " + utf8::cvt<std::string>(key));
  }
}
void pdh_thread::add_realtime_proc_filter(std::shared_ptr<nscapi::settings_proxy> proxy, std::string key, std::string query) {
  try {
    proc_filters_.add(proxy, key, query);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add command: " + utf8::cvt<std::string>(key), e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add command: " + utf8::cvt<std::string>(key));
  }
}
void pdh_thread::add_realtime_legacy_filter(std::shared_ptr<nscapi::settings_proxy> proxy, std::string key, std::string query) {
  try {
    legacy_filters_.add(proxy, key, query);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add command: " + utf8::cvt<std::string>(key), e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add command: " + utf8::cvt<std::string>(key));
  }
}
