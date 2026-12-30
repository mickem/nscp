// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <tchar.h>

#include <algorithm>
#include <boost/algorithm/string/predicate.hpp>
#include <bytes/buffer.hpp>
#include <chrono>
#include <error/error.hpp>
#include <handle.hpp>
#include <map>
#include <memory>
#include <nsclient/nsclient_exception.hpp>
#include <str/format.hpp>
#include <str/utf8.hpp>
#include <str/xtos.hpp>
#include <string>
#include <vector>
#include <win/account_name_cache.hpp>
#include <win/processes.hpp>
#include <win/psapi.hpp>
#include <win/registry.hpp>
#include <win/sysinfo/win_sysinfo.hpp>
#include <win/win_defines.hpp>
#include <win/windows.hpp>
// tlhelp32.h depends on windows.h types, so it must follow win/windows.hpp.
#include <tlhelp32.h>
// sddl.h (ConvertSidToStringSid) also depends on windows.h.
#include <sddl.h>

// Defensive define for SDKs older than Windows Vista (NT 6.0). The constant
// is just a numeric flag passed to OpenProcess; the kernel decides whether
// it's understood, so it's safe to define even when the host OS is XP. The
// runtime check is the OpenProcess return value.
#ifndef PROCESS_QUERY_LIMITED_INFORMATION
#define PROCESS_QUERY_LIMITED_INFORMATION 0x1000
#endif

constexpr int MAX_FILENAME = 256;

struct generic_closer {
  static void close(HANDLE handle) { CloseHandle(handle); }
};
typedef hlp::handle<HANDLE, generic_closer> generic_handle;

namespace win_list_processes {

namespace {
// Every scan on every thread shares this one, so a host whose processes are all
// owned by a few accounts (SYSTEM, the logged-in user, service accounts)
// resolves each name once. At namespace scope rather than a function-local
// static: MSVC guards the initialisation of those with thread-local storage,
// which Windows XP does not set up for a DLL that is loaded at run time, as
// every module is.
account_name_cache owner_names(std::chrono::minutes(5));

bool lookup_account_name(const PSID sid, std::string &account) {
  WCHAR name[256];
  WCHAR domain[256];
  DWORD name_len = 256;
  DWORD domain_len = 256;
  SID_NAME_USE use;
  if (!LookupAccountSidW(nullptr, sid, name, &name_len, domain, &domain_len, &use)) return false;
  account = utf8::cvt<std::string>(domain_len > 0 ? (std::wstring(domain) + L"\\" + name) : std::wstring(name));
  return true;
}

// Fill the process owner (username = DOMAIN\name, sid = SID string) from the
// process token. Best-effort: opening the token or resolving the name fails for
// system/protected processes, leaving the fields empty.
void fill_process_owner(HANDLE handle, process_info &entry, const account_name_cache::clock::time_point scan_started) {
  generic_handle token;
  if (!OpenProcessToken(handle, TOKEN_QUERY, token.ref())) return;

  DWORD len = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &len);
  if (len == 0) return;
  std::vector<BYTE> buf(len);
  if (!GetTokenInformation(token, TokenUser, buf.data(), len, &len)) return;
  const PSID psid = reinterpret_cast<TOKEN_USER *>(buf.data())->User.Sid;
  if (!psid || !IsValidSid(psid)) return;

  LPWSTR sid_str = nullptr;
  if (ConvertSidToStringSidW(psid, &sid_str) && sid_str) {
    entry.sid = utf8::cvt<std::string>(sid_str);
    LocalFree(sid_str);
  }

  const std::string sid_key = entry.sid.get();
  if (sid_key.empty()) {
    // Nothing to remember the name by.
    std::string username;
    if (lookup_account_name(psid, username)) entry.username = username;
    return;
  }
  entry.username = owner_names.resolve(sid_key, scan_started, [psid](std::string &name) { return lookup_account_name(psid, name); });
}

// Store a full image path as filename and its last component as exe.
void set_image_path(process_info &entry, const std::wstring &path) {
  const std::string tmp = utf8::cvt<std::string>(path);
  entry.filename = tmp;
  const std::size_t pos = tmp.find_last_of('\\');
  if (pos != std::string::npos)
    entry.exe = tmp.substr(pos + 1);
  else
    entry.exe = tmp;
}

// Reads every counter a PROCESS_QUERY_LIMITED_INFORMATION handle is enough for
// (Vista+), so the full and the limited-only paths of describe_pid() share it.
// A PROCESS_QUERY_INFORMATION handle - all XP has - grants the limited right
// too, and none of these calls is newer than XP, so the XP build is unaffected:
// there the limited-only path never runs, because OpenProcess does not know the
// flag. Each group Windows refuses stays unread on the entry and its keywords
// render "unknown" (see process_info::has_memory and friends).
void read_query_counters(const HANDLE handle, process_info &entry, const bool resolve_owner, const account_name_cache::clock::time_point scan_started) {
  DWORD handleCount = 0;
  if (GetProcessHandleCount(handle, &handleCount)) {
    entry.handleCount = handleCount;
    entry.has_handles = true;
  }
  // GetGuiResources returns 0 both on failure and for a process that owns no
  // GUI objects (every service), so only the last error tells them apart.
  // Only a refused handle makes the count unread: a process that never
  // attached to the window manager (smss.exe, Registry and other native
  // processes) can answer 0 with another error set, and it really does own no
  // GUI objects - calling that unknown would also turn a total=true row
  // unknown on every host. Microsoft does not document whether a limited
  // handle is enough, so this is simply tried.
  SetLastError(ERROR_SUCCESS);
  const DWORD gdi = GetGuiResources(handle, GR_GDIOBJECTS);
  const bool gdi_failed = gdi == 0 && GetLastError() == ERROR_ACCESS_DENIED;
  SetLastError(ERROR_SUCCESS);
  const DWORD user = GetGuiResources(handle, GR_USEROBJECTS);
  const bool user_failed = user == 0 && GetLastError() == ERROR_ACCESS_DENIED;
  if (!gdi_failed && !user_failed) {
    entry.gdiHandleCount = gdi;
    entry.userHandleCount = user;
    entry.has_gui_handles = true;
  }

  FILETIME creationTime;
  FILETIME exitTime;
  FILETIME kernelTime;
  FILETIME userTime;
  if (GetProcessTimes(handle, &creationTime, &exitTime, &kernelTime, &userTime)) {
    entry.kernel_time_raw = win_registry::filetime_to_ull(kernelTime);
    entry.user_time_raw = win_registry::filetime_to_ull(userTime);
    entry.kernel_time = entry.kernel_time_raw / 10000000;
    entry.user_time = entry.user_time_raw / 10000000;
    // total_time is the cumulative user+kernel CPU seconds. The delta path
    // (make_cpu_delta) overwrites all three with whole-percent CPU usage; in
    // the normal (non-delta) path it must be populated here or the `time`
    // keyword reads 0 (kernel/user are set individually above but their sum
    // was never stored).
    entry.total_time = entry.kernel_time + entry.user_time;
    // The creation time is also what delta=true matches the collector's CPU%
    // on, so a process without it can never get a CPU reading.
    entry.creation_time = str::format::filetime_to_time(win_registry::filetime_to_ull(creationTime));
    entry.has_times = true;
  }

  unsigned long ReturnLength = 0;
  IO_COUNTERS ioc = {};
  if (windows::winapi::NtQueryInformationProcess(handle, windows::winapi::ProcessIoCounters, &ioc, sizeof(IO_COUNTERS), &ReturnLength) >= 0) {
    entry.otherOperationCount = ioc.OtherOperationCount;
    entry.otherTransferCount = ioc.OtherTransferCount;
    entry.readOperationCount = ioc.ReadOperationCount;
    entry.readTransferCount = ioc.ReadTransferCount;
    entry.writeOperationCount = ioc.WriteOperationCount;
    entry.writeTransferCount = ioc.WriteTransferCount;
  }
  // This is the query GetProcessMemoryInfo is built on. Whether a limited
  // handle is enough depends on the Windows version, so it is simply tried, and
  // the memory keywords read unknown when it is refused.
  windows::winapi::VM_COUNTERS vmc = {};
  if (windows::winapi::NtQueryInformationProcess(handle, windows::winapi::ProcessVmCounters, &vmc, sizeof(windows::winapi::VM_COUNTERS), &ReturnLength) >= 0) {
    entry.PeakVirtualSize = vmc.PeakVirtualSize;
    entry.VirtualSize = vmc.VirtualSize;
    entry.PageFaultCount = vmc.PageFaultCount;
    entry.PeakWorkingSetSize = vmc.PeakWorkingSetSize;
    entry.WorkingSetSize = vmc.WorkingSetSize;
    entry.QuotaPeakPagedPoolUsage = vmc.QuotaPeakPagedPoolUsage;
    entry.QuotaPagedPoolUsage = vmc.QuotaPagedPoolUsage;
    entry.QuotaPeakNonPagedPoolUsage = vmc.QuotaPeakNonPagedPoolUsage;
    entry.QuotaNonPagedPoolUsage = vmc.QuotaNonPagedPoolUsage;
    entry.PageFileUsage = vmc.PagefileUsage;
    entry.PeakPageFileUsage = vmc.PeakPagefileUsage;
    entry.has_memory = true;
  }

  // IsWow64Process is resolved dynamically (it is XP SP2+).
  const bool osIsWin64 = windows::winapi::IsWow64(GetCurrentProcess());
  entry.wow64 = windows::winapi::IsWow64(handle, !osIsWin64);

  // Owner resolution is opt-in: LookupAccountSid can block for seconds on
  // domain / Azure-AD SIDs that need a directory round-trip, so it must not run
  // on every check_process by default (especially process=* which would resolve
  // hundreds of owners). OpenProcessToken needs only the limited right, but a
  // protected process may still refuse its token; the owner then stays empty.
  if (resolve_owner) fill_process_owner(handle, entry, scan_started);
}
}  // namespace
void enable_token_privilege(LPTSTR privilege, bool enable) {
  generic_handle token;
  TOKEN_PRIVILEGES token_privileges;
  LUID luid;
  if (!LookupPrivilegeValue(nullptr, privilege, &luid)) throw nsclient::nsclient_exception("Failed to lookup privilege: " + error::lookup::last_error());
  ZeroMemory(&token_privileges, sizeof(TOKEN_PRIVILEGES));
  token_privileges.PrivilegeCount = 1;
  token_privileges.Privileges[0].Luid = luid;
  if (enable)
    token_privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  else
    token_privileges.Privileges[0].Attributes = 0;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, token.ref()))
    throw nsclient::nsclient_exception("Failed to open process token: " + error::lookup::last_error());
  if (!AdjustTokenPrivileges(token.get(), FALSE, &token_privileges, sizeof(TOKEN_PRIVILEGES), (PTOKEN_PRIVILEGES) nullptr, (PDWORD) nullptr))
    throw nsclient::nsclient_exception("Failed to adjust token privilege: " + error::lookup::last_error());
}

struct find_16bit_container {
  std::list<process_info> *target;
  DWORD pid;
};
BOOL CALLBACK Enum16Proc(DWORD, WORD, WORD, PSZ, const PSZ pszFileName, LPARAM lpUserDefined) {
  auto *container = reinterpret_cast<find_16bit_container *>(lpUserDefined);
  process_info pEntry;
  pEntry.mark_counters_unread();
  pEntry.pid = container->pid;
  const std::string tmp = pszFileName;
  pEntry.command_line = tmp;
  std::string::size_type pos = tmp.find_last_of('\\');
  if (pos != std::string::npos)
    pEntry.filename = tmp.substr(++pos);
  else
    pEntry.filename = tmp;
  container->target->push_back(pEntry);
  return FALSE;
}

struct enum_data {
  error_reporter *error_interface{};
  std::vector<DWORD> crashed_pids;
};

BOOL CALLBACK EnumWindowsProc(const HWND hwnd, const LPARAM lParam) {
  const auto data = reinterpret_cast<enum_data *>(lParam);
  if (!IsWindowVisible(hwnd)) return TRUE;
  if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
  if (IsHungAppWindow(hwnd)) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    data->crashed_pids.push_back(pid);
  }
  return TRUE;
}

std::vector<DWORD> find_crashed_pids(error_reporter *error_interface) {
  enum_data data;
  data.error_interface = error_interface;
  if (!EnumWindows(&EnumWindowsProc, reinterpret_cast<LPARAM>(&data))) {
    if (error_interface) error_interface->report_error("Failed to enumerate windows: " + utf8::cvt<std::string>(error::lookup::last_error()));
  }
  return data.crashed_pids;
}

void nscpGetCommandLine(const HANDLE hProcess, const LPVOID pebAddress, process_info &entry) {
  windows::winapi::UNICODE_STRING commandLine = {};
  LPVOID rtlUserProcParamsAddress = nullptr;
  // Each failed read leaves its target unset: report and stop, or the next
  // read dereferences an address that was never filled in.
#ifdef _WIN64
  if (!ReadProcessMemory(hProcess, static_cast<PCHAR>(pebAddress) + 0x20, &rtlUserProcParamsAddress, sizeof(LPVOID), nullptr)) {
    entry.set_error("Could not read the address of ProcessParameters: " + error::lookup::last_error());
    return;
  }
  if (!ReadProcessMemory(hProcess, static_cast<PCHAR>(rtlUserProcParamsAddress) + 0x70, &commandLine, sizeof(commandLine), nullptr)) {
    entry.set_error("Could not read command line: " + error::lookup::last_error());
    return;
  }
#else
  if (!entry.wow64) return;
  if (!ReadProcessMemory(hProcess, (PCHAR)pebAddress + 0x10, &rtlUserProcParamsAddress, sizeof(LPVOID), NULL)) {
    entry.set_error("Could not read the address of ProcessParameters: " + error::lookup::last_error());
    return;
  }
  if (!ReadProcessMemory(hProcess, (PCHAR)rtlUserProcParamsAddress + 0x40, &commandLine, sizeof(commandLine), NULL)) {
    entry.set_error("Could not read command line: " + error::lookup::last_error());
    return;
  }
#endif

  /* allocate memory to hold the command line */
  auto *commandLineContents = new wchar_t[commandLine.Length + 2];
  memset(commandLineContents, 0, commandLine.Length);

  /* read the command line */
  if (!ReadProcessMemory(hProcess, commandLine.Buffer, commandLineContents, commandLine.Length, nullptr)) {
    delete[] commandLineContents;
    throw nsclient::nsclient_exception("Could not read command line string: " + error::lookup::last_error());
  }

  commandLineContents[(commandLine.Length / sizeof(WCHAR))] = '\0';
  entry.command_line = utf8::cvt<std::string>(commandLineContents);
  delete[] commandLineContents;
}

process_info describe_pid(DWORD pid, bool deep_scan, bool ignore_unreadable, bool resolve_owner, const account_name_cache::clock::time_point scan_started) {
  process_info entry;
  entry.pid = pid;
  entry.started = true;
  // Every counter group is unknown until it has actually been read: an
  // unopenable process, a scan without scan-info and anything Windows refuses
  // below must not report 0 as if it were a measurement.
  entry.mark_counters_unread();
  // Open process to get filename
  DWORD openArgs = PROCESS_QUERY_INFORMATION | PROCESS_VM_READ;
  if (deep_scan) openArgs |= PROCESS_VM_OPERATION;

  // Three-step fallback to maximise the number of processes the agent can see
  // when running as a non-administrative account (issues #517, #580, #654):
  //  1. Try the full set of access rights required for deep_scan.
  //  2. Fall back to PROCESS_QUERY_INFORMATION (no VM access) - older fallback.
  //  3. Fall back to PROCESS_QUERY_LIMITED_INFORMATION (Vista+). This succeeds
  //     for processes that PROCESS_QUERY_INFORMATION cannot open, including
  //     critical/protected processes such as csrss.exe, smss.exe, services.exe
  //     and processes owned by other users when running unprivileged. We then
  //     use QueryFullProcessImageName, which only requires
  //     PROCESS_QUERY_LIMITED_INFORMATION, to obtain the executable name.
  bool limited_only = false;
  generic_handle handle(OpenProcess(openArgs, FALSE, pid));
  if (!handle) {
    handle = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!handle) {
      handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
      if (!handle) {
        DWORD err = GetLastError();
        entry.unreadable = true;
        if (!ignore_unreadable || err != ERROR_ACCESS_DENIED) entry.set_error("Failed to open process " + str::xtos(pid) + ": " + error::lookup::last_error());
        return entry;
      }
      limited_only = true;
    }
  }

  hlp::buffer<wchar_t> buffer(MAX_PATH);
  if (limited_only) {
    entry.limited = true;
    // GetProcessImageFileName / EnumProcessModules require
    // PROCESS_QUERY_INFORMATION (and VM read for the latter). Use
    // QueryFullProcessImageName which only requires
    // PROCESS_QUERY_LIMITED_INFORMATION so we can still report the executable
    // name for processes that we could only open with limited rights.
    //
    // QueryFullProcessImageNameW is a Vista+ kernel32 export. The agent
    // targets NT 5.x (XP / Server 2003) where it is not available, so we
    // route through the dynamic wrapper in win/sysinfo which resolves it
    // via GetProcAddress and returns FALSE on older OSes. Pre-Vista the
    // limited-only branch leaves entry.exe empty — that's still better
    // than the pre-fallback behaviour of dropping the process entirely
    // (issues #517 / #580 / #654 are Vista+ scenarios anyway).
    DWORD size = static_cast<DWORD>(buffer.size());
    if (windows::winapi::QueryFullProcessImageName(handle, 0, buffer, &size) && size > 0) {
      buffer[size] = 0;
      set_image_path(entry, std::wstring(buffer.get()));
    }
    // CPU times, handle counts, wow64 and the owner need no more than the
    // limited right, and memory is tried. The command line cannot be had: it
    // is read out of the process's memory, which needs PROCESS_VM_READ.
    if (deep_scan) read_query_counters(handle, entry, resolve_owner, scan_started);
    return entry;
  }

  DWORD len = GetProcessImageFileName(handle, buffer, static_cast<DWORD>(buffer.size()));
  if (len > 0) {
    buffer[len] = 0;
    set_image_path(entry, std::wstring(buffer.get()));
  }

  if (deep_scan) {
    read_query_counters(handle, entry, resolve_owner, scan_started);

    // The command line lives in the process's own memory (PEB ->
    // ProcessParameters), so this is the one read that needs PROCESS_VM_READ.
    // It comes after read_query_counters() because the 32-bit build reads it
    // only from WOW64 processes.
    unsigned long ReturnLength = 0;
    windows::winapi::PROCESS_BASIC_INFORMATION pbi = {};
    if (windows::winapi::NtQueryInformationProcess(handle, windows::winapi::ProcessBasicInformation, &pbi, sizeof(windows::winapi::PROCESS_BASIC_INFORMATION),
                                                   &ReturnLength) >= 0 &&
        pbi.PebBaseAddress) {
      // A failed read leaves command_line empty and the rest of the entry
      // intact. Letting it escape made enumerate_processes() retry without
      // deep_scan, which threw away every counter read above.
      try {
        nscpGetCommandLine(handle, pbi.PebBaseAddress, entry);
      } catch (const nsclient::nsclient_exception &) {
      }
    }
  }

  HMODULE hMod;
  DWORD size;
  // Get the first module (the process itself)
  if (EnumProcessModules(handle, &hMod, sizeof(hMod), &size)) {
    TCHAR buffer2[MAX_FILENAME + 1];
    // On failure the name GetProcessImageFileName gave above stands. Throwing
    // here, as this used to, made enumerate_processes() retry without
    // deep_scan and discard every counter already read.
    if (GetModuleFileNameEx(handle, hMod, reinterpret_cast<LPTSTR>(&buffer2), MAX_FILENAME)) set_image_path(entry, std::wstring(buffer2));
  }
  return entry;
}

namespace {
// One system-wide thread snapshot -> per-PID thread count. Cheaper than a
// per-PID snapshot (O(threads) once vs O(pids*threads)). Empty on failure, in
// which case thread_count stays 0.
std::map<DWORD, long long> snapshot_thread_counts() {
  std::map<DWORD, long long> counts;
  const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snap == INVALID_HANDLE_VALUE) return counts;
  THREADENTRY32 te;
  te.dwSize = sizeof(te);
  if (Thread32First(snap, &te)) {
    do {
      counts[te.th32OwnerProcessID]++;
    } while (Thread32Next(snap, &te));
  }
  CloseHandle(snap);
  return counts;
}

// System-wide memory totals used as the base for working_set_pct / pagefile_pct.
void read_memory_totals(unsigned long long &total_phys, unsigned long long &total_pagefile) {
  MEMORYSTATUSEX ms;
  ms.dwLength = sizeof(ms);
  if (GlobalMemoryStatusEx(&ms)) {
    total_phys = ms.ullTotalPhys;
    total_pagefile = ms.ullTotalPageFile;
  }
}

// Stamp the system-wide gauges (thread count + memory totals) onto one process.
void apply_system_gauges(process_info &entry, const std::map<DWORD, long long> &thread_counts, unsigned long long total_phys,
                         unsigned long long total_pagefile) {
  const auto it = thread_counts.find(entry.pid.get());
  if (it != thread_counts.end()) entry.threadCount = it->second;
  entry.total_physical_memory = total_phys;
  entry.total_pagefile = total_pagefile;
}

// Returns every PID EnumProcesses reports, growing the buffer until the result
// is not truncated. EnumProcesses signals truncation by filling the buffer
// exactly, so the test is against the size actually passed: comparing against
// DEFAULT_BUFFER_SIZE kept retrying forever on hosts with 4096+ processes,
// multiplying the buffer until new[] threw. The cap stops a host that keeps
// spawning processes faster than we can list them from doing the same.
std::vector<DWORD> enum_pids(unsigned int buffer_size, error_reporter *error_interface) {
  constexpr unsigned int max_buffer_size = 1u << 22;  // 4M PIDs, 16 MiB
  // Clamp the caller's starting size too: buffer_size is a public parameter,
  // and an oversized one would otherwise be allocated verbatim (bad_alloc,
  // which the nsclient_exception handlers in the callers do not catch).
  if (buffer_size == 0) buffer_size = DEFAULT_BUFFER_SIZE;
  buffer_size = (std::min)(buffer_size, max_buffer_size);
  std::vector<DWORD> pids;
  while (true) {
    pids.resize(buffer_size);
    DWORD cbNeeded = 0;
    if (!EnumProcesses(pids.data(), static_cast<DWORD>(pids.size() * sizeof(DWORD)), &cbNeeded))
      throw nsclient::nsclient_exception("Failed to enumerate process: " + error::lookup::last_error());
    if (cbNeeded < pids.size() * sizeof(DWORD)) {
      pids.resize(cbNeeded / sizeof(DWORD));
      return pids;
    }
    if (buffer_size >= max_buffer_size)
      throw nsclient::nsclient_exception("Failed to enumerate process: at least " + str::xtos(max_buffer_size) + " processes");
    if (error_interface != nullptr) error_interface->report_debug("Need larger buffer: " + str::xtos(buffer_size));
    buffer_size = (std::min)(buffer_size * 2, max_buffer_size);
  }
}

// Enables SeDebugPrivilege for the lifetime of the object and disables it
// again on every exit path. The manual enable/disable pairs leaked the
// privilege whenever anything in between threw (enum_pids() on an
// EnumProcesses failure or at its cap), leaving it enabled in the agent's
// token for every later OpenProcess on every thread.
class debug_privilege_scope {
 public:
  debug_privilege_scope(error_reporter *error_interface, bool report_as_error) : error_interface_(error_interface), report_as_error_(report_as_error) {
    try {
      enable_token_privilege(SE_DEBUG_NAME, true);
    } catch (const nsclient::nsclient_exception &e) {
      report(e.reason());
    }
  }
  ~debug_privilege_scope() {
    try {
      enable_token_privilege(SE_DEBUG_NAME, false);
    } catch (const nsclient::nsclient_exception &e) {
      report(e.reason());
    } catch (...) {
    }
  }
  debug_privilege_scope(const debug_privilege_scope &) = delete;
  debug_privilege_scope &operator=(const debug_privilege_scope &) = delete;

 private:
  void report(const std::string &msg) const {
    if (error_interface_ == nullptr) return;
    if (report_as_error_)
      error_interface_->report_error(msg);
    else
      error_interface_->report_warning(msg);
  }
  error_reporter *error_interface_;
  bool report_as_error_;
};
}  // namespace

process_list enumerate_processes(bool ignore_unreadable, bool find_16bit, bool deep_scan, error_reporter *error_interface, unsigned int buffer_size,
                                 bool resolve_owner) {
  const debug_privilege_scope debug_privilege(error_interface, false);
  const account_name_cache::clock::time_point scan_started = account_name_cache::clock::now();

  std::list<process_info> ret;
  const std::vector<DWORD> dwPIDs = enum_pids(buffer_size, error_interface);
  for (std::size_t i = 0; i < dwPIDs.size(); ++i) {
    if (dwPIDs[i] == 0) continue;
    process_info entry;
    entry.hung = false;
    try {
      try {
        entry = describe_pid(dwPIDs[i], deep_scan, ignore_unreadable, resolve_owner, scan_started);
      } catch (const nsclient::nsclient_exception &e) {
        if (deep_scan) {
          try {
            entry = describe_pid(dwPIDs[i], false, ignore_unreadable, resolve_owner, scan_started);
          } catch (const nsclient::nsclient_exception &e2) {
            if (error_interface != nullptr) error_interface->report_debug(e2.reason());
          }
        } else {
          if (error_interface != nullptr) error_interface->report_debug(e.reason());
        }
      }
      if (find_16bit) {
        auto filename = entry.filename.get();
        if (filename.length() >= 9 && boost::algorithm::iequals(filename.substr(0, 9), "NTVDM.EXE")) {
          find_16bit_container container{};
          container.target = &ret;
          container.pid = entry.pid.get();
          windows::winapi::VDMEnumTaskWOWEx(container.pid, (windows::winapi::tTASKENUMPROCEX)&Enum16Proc, reinterpret_cast<LPARAM>(&container));
        }
      }
      if (ignore_unreadable && entry.unreadable) continue;
      ret.push_back(entry);
    } catch (const nsclient::nsclient_exception &e) {
      if (error_interface != nullptr) error_interface->report_error("Exception describing PID: " + str::xtos(dwPIDs[i]) + ": " + e.reason());
    } catch (...) {
      if (error_interface != nullptr) error_interface->report_error("Unknown exception describing PID: " + str::xtos(dwPIDs[i]));
    }
  }

  std::vector<DWORD> hung_pids = find_crashed_pids(error_interface);
  const std::map<DWORD, long long> thread_counts = snapshot_thread_counts();
  unsigned long long total_phys = 0, total_pagefile = 0;
  read_memory_totals(total_phys, total_pagefile);
  for (auto entry = ret.begin(); entry != ret.end(); ++entry) {
    if (std::find(hung_pids.begin(), hung_pids.end(), entry->pid) != hung_pids.end())
      entry->hung = true;
    else
      entry->hung = false;
    apply_system_gauges(*entry, thread_counts, total_phys, total_pagefile);
  }

  return ret;
}

typedef std::map<DWORD, process_info> process_map;
process_map get_process_data(bool ignore_unreadable, error_reporter *error_interface, const unsigned int buffer_size = DEFAULT_BUFFER_SIZE) {
  process_map ret;
  const account_name_cache::clock::time_point scan_started = account_name_cache::clock::now();
  const std::vector<DWORD> dwPIDs = enum_pids(buffer_size, error_interface);
  for (std::size_t i = 0; i < dwPIDs.size(); ++i) {
    if (dwPIDs[i] == 0) continue;
    process_info entry;
    entry.hung = false;
    try {
      try {
        // The delta path is for CPU% sampling and stays fast: owner resolution is
        // only available on the default (non-delta) scan.
        entry = describe_pid(dwPIDs[i], true, ignore_unreadable, false, scan_started);
      } catch (const nsclient::nsclient_exception &e) {
        if (!ignore_unreadable && error_interface != nullptr) error_interface->report_debug(e.reason());
        continue;
      }
      ret[dwPIDs[i]] = entry;
    } catch (const nsclient::nsclient_exception &e) {
      if (error_interface != nullptr) error_interface->report_error("Exception describing PID: " + str::xtos(dwPIDs[i]) + ": " + e.reason());
    } catch (...) {
      if (error_interface != nullptr) error_interface->report_error("Unknown exception describing PID: " + str::xtos(dwPIDs[i]));
    }
  }
  const std::map<DWORD, long long> thread_counts = snapshot_thread_counts();
  unsigned long long total_phys = 0, total_pagefile = 0;
  read_memory_totals(total_phys, total_pagefile);
  for (auto &v : ret) {
    apply_system_gauges(v.second, thread_counts, total_phys, total_pagefile);
  }
  return ret;
}

process_list enumerate_processes_delta(bool ignore_unreadable, error_reporter *error_interface) {
  process_list ret;
  const debug_privilege_scope debug_privilege(error_interface, true);

  // Bracket both per-process samples with the system-time measurements so the
  // numerator (per-process CPU) and denominator (system CPU) cover the same
  // wall-clock window. Previously the second GetSystemTimes() was taken before
  // the second process snapshot, leaving the two windows misaligned.
  FILETIME idleTime;
  FILETIME kernelTime;
  FILETIME userTime;
  unsigned long long kernel_time = 0;
  unsigned long long user_time = 0;
  if (GetSystemTimes(&idleTime, &kernelTime, &userTime)) {
    kernel_time = win_registry::filetime_to_ull(kernelTime);
    user_time = win_registry::filetime_to_ull(userTime);
  }

  const process_map p1 = get_process_data(ignore_unreadable, error_interface);
  Sleep(1000);
  process_map p2 = get_process_data(ignore_unreadable, error_interface);

  if (GetSystemTimes(&idleTime, &kernelTime, &userTime)) {
    kernel_time = win_registry::filetime_to_ull(kernelTime) - kernel_time;
    user_time = win_registry::filetime_to_ull(userTime) - user_time;
  }
  // Capacity = kernel + user. GetSystemTimes() already folds idle time into the
  // kernel figure, so idle is NOT added again here (doing so used to inflate
  // the denominator and bias every per-process percentage low).

  for (const auto &v1 : p1) {
    auto v2 = p2.find(v1.first);
    if (v2 == p2.end()) {
      if (error_interface != nullptr) error_interface->report_debug("process died: " + str::xtos(v1.first));
      continue;
    }
    // Guard against PID reuse: if a process exited during the sample window and
    // its PID was handed to a brand new process, the two snapshots describe
    // different programs and any delta between them is meaningless. The
    // creation time uniquely identifies the incarnation.
    // A snapshot whose times could not be read has no creation time to compare
    // (it reads 0), so it says nothing about reuse: make_cpu_delta() keeps
    // that process with its CPU usage unknown instead.
    if (v1.second.has_times && v2->second.has_times && v2->second.get_creation_time() != v1.second.get_creation_time()) {
      if (error_interface != nullptr) error_interface->report_debug("pid reused, skipping: " + str::xtos(v1.first));
      continue;
    }
    v2->second -= v1.second;
    // make_cpu_delta() also defends against the counters moving backwards; if it
    // reports the delta is not meaningful we drop the process rather than emit a
    // bogus percentage.
    if (!v2->second.make_cpu_delta(v1.second, kernel_time, user_time)) {
      if (error_interface != nullptr) error_interface->report_debug("cpu counter went backwards, skipping: " + str::xtos(v1.first));
      continue;
    }
    ret.push_back(v2->second);
  }

  return ret;
}

std::shared_ptr<process_info> process_info::get_total() { return std::make_shared<process_info>("total"); }

}  // namespace win_list_processes
