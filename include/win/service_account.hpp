// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#ifdef WIN32

#include <config.h>
#include <windows.h>
// windows.h has to come first; accctrl/aclapi depend on its types.
#include <accctrl.h>
#include <aclapi.h>
#include <sddl.h>
#include <winsvc.h>

#include <memory>
#include <nscp/service_account.hpp>
#include <str/utf8.hpp>
#include <string>
#include <vector>

// The questions nscp/service_account.hpp needs Windows to answer, and the one
// change it asks for: an entry for the service's account.
//
// Header only, because its two users are linked into different sets of
// targets: win/acl.cpp (the service and the installer) and socket_helpers.cpp
// (every module that generates a certificate).
namespace nsclient {
namespace service_account {

namespace detail {

struct local_free {
  void operator()(void *p) const {
    if (p != nullptr) ::LocalFree(p);
  }
};
typedef std::unique_ptr<void, local_free> local_ptr;

struct close_service {
  // SC_HANDLE is a struct pointer or a void pointer depending on STRICT.
  typedef SC_HANDLE pointer;
  void operator()(SC_HANDLE h) const {
    if (h != nullptr) ::CloseServiceHandle(h);
  }
};
typedef std::unique_ptr<void, close_service> service_ptr;

inline std::string win_error(const char *what, const DWORD error) { return std::string(what) + " failed: error=" + std::to_string(error); }

inline std::string sid_to_string(const PSID sid) {
  wchar_t *raw = nullptr;
  if (!::ConvertSidToStringSidW(sid, &raw)) return std::string();
  const local_ptr text(raw);
  return utf8::cvt<std::string>(std::wstring(raw));
}

inline bool string_to_sid(const std::string &text, local_ptr &sid, std::string &error) {
  PSID raw = nullptr;
  const std::wstring wide = utf8::cvt<std::wstring>(text);
  if (!::ConvertStringSidToSidW(wide.c_str(), &raw)) {
    error = win_error("ConvertStringSidToSid", ::GetLastError());
    return false;
  }
  sid.reset(raw);
  return true;
}

inline bool lookup_sid(const std::string &name, std::string &sid, std::string &error) {
  const std::wstring wide = utf8::cvt<std::wstring>(name);
  DWORD sid_size = 0;
  DWORD domain_size = 0;
  SID_NAME_USE use = SidTypeUnknown;
  ::LookupAccountNameW(nullptr, wide.c_str(), nullptr, &sid_size, nullptr, &domain_size, &use);
  const DWORD size_error = ::GetLastError();
  if (sid_size == 0) {
    error = win_error("LookupAccountName", size_error);
    return false;
  }
  std::vector<unsigned char> buffer(sid_size, 0);
  std::vector<wchar_t> domain(domain_size + 1, L'\0');
  if (!::LookupAccountNameW(nullptr, wide.c_str(), buffer.data(), &sid_size, domain.data(), &domain_size, &use)) {
    error = win_error("LookupAccountName", ::GetLastError());
    return false;
  }
  // A virtual account (NT SERVICE\<name>) is a well-known group to Windows;
  // is_service_sid() decides which of those are let through.
  if (use != SidTypeUser && use != SidTypeWellKnownGroup) {
    error = "it is not a user account";
    return false;
  }
  sid = sid_to_string(buffer.data());
  if (sid.empty()) error = "its SID could not be read";
  return !sid.empty();
}

inline std::string computer_name() {
  wchar_t buffer[MAX_COMPUTERNAME_LENGTH + 1] = {};
  DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
  if (!::GetComputerNameW(buffer, &size)) return std::string();
  return utf8::cvt<std::string>(std::wstring(buffer, size));
}

// Whether this process's token carries a well-known group (or user), enabled:
// an administrator's process that is not elevated has Administrators for
// denying only, which does not count.
inline bool token_has(const WELL_KNOWN_SID_TYPE type) {
  unsigned char sid[SECURITY_MAX_SID_SIZE] = {};
  DWORD size = sizeof(sid);
  if (!::CreateWellKnownSid(type, nullptr, sid, &size)) return false;
  BOOL member = FALSE;
  return ::CheckTokenMembership(nullptr, sid, &member) != 0 && member != FALSE;
}

// The SID of the account this process runs as; empty when it cannot be read.
inline std::string current_user() {
  HANDLE token = nullptr;
  if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) return std::string();
  DWORD size = 0;
  ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  std::string ret;
  if (size > 0) {
    std::vector<unsigned char> buffer(size, 0);
    if (::GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
      ret = sid_to_string(reinterpret_cast<const TOKEN_USER *>(buffer.data())->User.Sid);
    }
  }
  ::CloseHandle(token);
  return ret;
}

struct service_config {
  std::string command_line;
  std::string start_name;
};

inline bool query_config(const SC_HANDLE manager, const wchar_t *name, service_config &config, DWORD &error) {
  const service_ptr service(::OpenServiceW(manager, name, SERVICE_QUERY_CONFIG));
  if (!service) {
    error = ::GetLastError();
    return false;
  }
  DWORD needed = 0;
  ::QueryServiceConfigW(service.get(), nullptr, 0, &needed);
  error = ::GetLastError();
  if (error != ERROR_INSUFFICIENT_BUFFER || needed == 0) return false;
  std::vector<unsigned char> buffer(needed, 0);
  QUERY_SERVICE_CONFIGW *data = reinterpret_cast<QUERY_SERVICE_CONFIGW *>(buffer.data());
  if (!::QueryServiceConfigW(service.get(), data, needed, &needed)) {
    error = ::GetLastError();
    return false;
  }
  config.command_line = data->lpBinaryPathName ? utf8::cvt<std::string>(std::wstring(data->lpBinaryPathName)) : std::string();
  config.start_name = data->lpServiceStartName ? utf8::cvt<std::string>(std::wstring(data->lpServiceStartName)) : std::string();
  error = ERROR_SUCCESS;
  return true;
}

// This program, in lower case; empty when Windows does not say.
inline std::string own_program() {
  wchar_t raw_path[1024] = {};
  const DWORD copied = ::GetModuleFileNameW(nullptr, raw_path, 1024);
  if (copied == 0 || copied >= 1024) return std::string();
  return to_lower(utf8::cvt<std::string>(std::wstring(raw_path, copied)));
}

// The service that runs `own`, for one installed under another name (`nscp
// service --install --name ...`).
inline bool find_own_service(const std::string &own, service_config &config) {
  if (own.empty()) return false;
  const service_ptr manager(::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE));
  if (!manager) return false;
  // 256 KB is the most one call may return; `resume` carries on from there.
  std::vector<unsigned char> buffer(256 * 1024, 0);
  DWORD resume = 0;
  for (;;) {
    DWORD needed = 0;
    DWORD count = 0;
    ENUM_SERVICE_STATUSW *services = reinterpret_cast<ENUM_SERVICE_STATUSW *>(buffer.data());
    const BOOL done =
        ::EnumServicesStatusW(manager.get(), SERVICE_WIN32, SERVICE_STATE_ALL, services, static_cast<DWORD>(buffer.size()), &needed, &count, &resume);
    if (!done && ::GetLastError() != ERROR_MORE_DATA) return false;
    for (DWORD i = 0; i < count; i++) {
      DWORD ignored = 0;
      service_config candidate;
      if (query_config(manager.get(), services[i].lpServiceName, candidate, ignored) && to_lower(executable_of(candidate.command_line)) == own) {
        config = candidate;
        return true;
      }
    }
    if (done || count == 0) return false;
  }
}

inline bool &running_as_service() {
  static bool value = false;
  return value;
}

}  // namespace detail

// Told once by the agent when the service manager starts it: whatever the
// service is called, it is then this process's own account.
inline void set_running_as_service() { detail::running_as_service() = true; }

// The account the installed service runs as.
inline identity resolve() {
  if (detail::running_as_service()) {
    const std::string sid = detail::current_user();
    return from_start_name(sid.empty() ? "an unknown account" : sid, "", [&sid](const std::string &, std::string &out, std::string &) {
      out = sid;
      return !sid.empty();
    });
  }
  const std::string service_name = DEFAULT_SERVICE_NAME;
  detail::service_config config;
  DWORD error = ERROR_SUCCESS;
  {
    const detail::service_ptr manager(::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!manager) return identity::unknown(detail::win_error("OpenSCManager", ::GetLastError()));
    const std::wstring wide = utf8::cvt<std::wstring>(service_name);
    detail::query_config(manager.get(), wide.c_str(), config, error);
  }
  if (error != ERROR_SUCCESS && error != ERROR_SERVICE_DOES_NOT_EXIST) {
    return identity::unknown("the service " + service_name + " could not be queried, error=" + std::to_string(error));
  }
  // The default name can belong to another installation, or to none: a service
  // that runs this very program is the one that uses its files. The installer
  // is not such a program, and gets the default one.
  const std::string own = detail::own_program();
  if (error == ERROR_SERVICE_DOES_NOT_EXIST || to_lower(executable_of(config.command_line)) != own) {
    detail::service_config other;
    if (detail::find_own_service(own, other)) {
      config = other;
    } else if (error == ERROR_SERVICE_DOES_NOT_EXIST) {
      return identity::unknown("the service " + service_name + " is not installed");
    }
  }
  return from_start_name(config.start_name, detail::computer_name(), &detail::lookup_sid);
}

// Whether this process runs as the service's account, and so can use what it
// makes. Not true of SYSTEM as such: a deployment tool runs as SYSTEM too, and
// is not a service that has an account of its own.
inline bool caller_is_service(const identity &service) {
  if (detail::running_as_service()) return true;
  return service.type != identity::kind::unknown && detail::current_user() == service.sid;
}

// What the service needs of its files: everything but changing who else has
// access, which icacls calls Modify.
constexpr DWORD service_rights = FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE;

// Adds one entry, for the service's account, to the access list of a file or
// folder, and leaves the rest of the list as it is. On a folder it is
// inherited by everything in it. A link is refused.
inline grant_result grant_access(const std::string &path, const identity &service, std::string &error) {
  const std::string sid_text = extra_entry(service);
  if (sid_text.empty()) return grant_result::not_needed;
  const std::wstring wide = utf8::cvt<std::wstring>(path);
  const DWORD attributes = ::GetFileAttributesW(wide.c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES) {
    error = path + ": " + detail::win_error("GetFileAttributes", ::GetLastError());
    return grant_result::failed;
  }
  if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
    error = path + " is a junction or symbolic link";
    return grant_result::failed;
  }
  const bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  detail::local_ptr sid;
  if (!detail::string_to_sid(sid_text, sid, error)) return grant_result::failed;

  PACL dacl = nullptr;
  PSECURITY_DESCRIPTOR raw_descriptor = nullptr;
  DWORD result =
      ::GetNamedSecurityInfoW(const_cast<LPWSTR>(wide.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, &raw_descriptor);
  if (result != ERROR_SUCCESS) {
    error = path + ": " + detail::win_error("GetNamedSecurityInfo", result);
    return grant_result::failed;
  }
  const detail::local_ptr descriptor(raw_descriptor);
  // No access list at all: everybody has every access.
  if (dacl == nullptr) return grant_result::not_needed;
  for (DWORD i = 0; i < dacl->AceCount; i++) {
    void *entry = nullptr;
    if (!::GetAce(dacl, i, &entry)) {
      error = path + ": " + detail::win_error("GetAce", ::GetLastError());
      return grant_result::failed;
    }
    const ACE_HEADER *header = static_cast<const ACE_HEADER *>(entry);
    if (header->AceType != ACCESS_ALLOWED_ACE_TYPE || (header->AceFlags & INHERIT_ONLY_ACE) != 0) continue;
    if (directory && (header->AceFlags & (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE)) != (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE)) continue;
    ACCESS_ALLOWED_ACE *allowed = static_cast<ACCESS_ALLOWED_ACE *>(entry);
    if ((allowed->Mask & service_rights) != service_rights) continue;
    if (::EqualSid(reinterpret_cast<PSID>(&allowed->SidStart), sid.get())) return grant_result::not_needed;
  }

  EXPLICIT_ACCESS_W access = {};
  access.grfAccessPermissions = service_rights;
  access.grfAccessMode = GRANT_ACCESS;
  access.grfInheritance = directory ? (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE) : NO_INHERITANCE;
  access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
  access.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
  access.Trustee.ptstrName = static_cast<LPWSTR>(sid.get());
  PACL raw_acl = nullptr;
  result = ::SetEntriesInAclW(1, &access, dacl, &raw_acl);
  if (result != ERROR_SUCCESS) {
    error = path + ": " + detail::win_error("SetEntriesInAcl", result);
    return grant_result::failed;
  }
  const detail::local_ptr acl(raw_acl);

  // Say again whether the list inherits: it is a property of the descriptor,
  // not of the entries, and this is not what changes it.
  SECURITY_DESCRIPTOR_CONTROL control = 0;
  DWORD revision = 0;
  if (!::GetSecurityDescriptorControl(raw_descriptor, &control, &revision)) {
    error = path + ": " + detail::win_error("GetSecurityDescriptorControl", ::GetLastError());
    return grant_result::failed;
  }
  const SECURITY_INFORMATION inheritance = (control & SE_DACL_PROTECTED) != 0 ? PROTECTED_DACL_SECURITY_INFORMATION : UNPROTECTED_DACL_SECURITY_INFORMATION;
  // By name rather than by handle: this is the one that carries the new entry
  // on to what is in the folder already.
  result =
      ::SetNamedSecurityInfoW(const_cast<LPWSTR>(wide.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | inheritance, nullptr, nullptr, raw_acl, nullptr);
  if (result != ERROR_SUCCESS) {
    error = path + ": " + detail::win_error("SetNamedSecurityInfo", result);
    return grant_result::failed;
  }
  return grant_result::granted;
}

// The warning for what was just created when the service's account could not
// be given access because it is not known; empty when there is nothing to say.
inline std::string access_warning(const identity &service, const std::vector<std::string> &paths) {
  if (service.type != identity::kind::unknown || caller_is_service(service)) return std::string();
  std::vector<created_path> created;
  for (const std::string &path : paths) {
    const DWORD attributes = ::GetFileAttributesW(utf8::cvt<std::wstring>(path).c_str());
    created.push_back(created_path{path, attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
  }
  return unknown_account_warning(service, created);
}

}  // namespace service_account
}  // namespace nsclient

#endif
