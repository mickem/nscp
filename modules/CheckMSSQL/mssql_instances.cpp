// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "mssql_instances.hpp"

#include <map>
#include <stdexcept>
#include <nscapi/nscapi_discovery_helper.hpp>
#include <str/utf8.hpp>

#ifdef WIN32
#include <windows.h>
#endif

namespace mssql_instances {

void describe(const std::vector<instance> &instances, nscapi::discovery::response &out) {
  for (const instance &i : instances) {
    out.record(server_for(i.name)).value("instance", i.name).value("instance_id", i.id).value("version", i.version).value("edition", i.edition);
  }
}

#ifdef WIN32
namespace {

const wchar_t *const ROOT = L"SOFTWARE\\Microsoft\\Microsoft SQL Server";

// A string value, or empty when it is missing. RegQueryValueExW rather than
// RegGetValueW, which the legacy (XP) build does not have.
std::string read_string(HKEY key, const wchar_t *name) {
  DWORD type = 0;
  DWORD size = 0;
  if (RegQueryValueExW(key, name, nullptr, &type, nullptr, &size) != ERROR_SUCCESS || type != REG_SZ || size == 0) return "";
  std::wstring buffer(size / sizeof(wchar_t) + 1, L'\0');
  if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&buffer[0]), &size) != ERROR_SUCCESS) return "";
  buffer.resize(wcsnlen(buffer.c_str(), buffer.size()));
  return utf8::cvt<std::string>(buffer);
}

// The instances one registry view knows, by name.
void read_view(const REGSAM view, std::map<std::string, instance> &found) {
  HKEY names = nullptr;
  const std::wstring names_path = std::wstring(ROOT) + L"\\Instance Names\\SQL";
  const LONG opened = RegOpenKeyExW(HKEY_LOCAL_MACHINE, names_path.c_str(), 0, KEY_READ | view, &names);
  if (opened == ERROR_FILE_NOT_FOUND) return;  // no SQL Server in this view
  if (opened != ERROR_SUCCESS) throw std::runtime_error("Could not read the installed SQL Server instances (error " + std::to_string(opened) + ")");
  for (DWORD index = 0;; ++index) {
    wchar_t name[256];
    DWORD name_length = sizeof(name) / sizeof(name[0]);
    wchar_t id[256];
    DWORD id_size = sizeof(id);
    DWORD type = 0;
    const LONG status = RegEnumValueW(names, index, name, &name_length, nullptr, &type, reinterpret_cast<LPBYTE>(id), &id_size);
    if (status == ERROR_NO_MORE_ITEMS) break;
    // A name or value longer than the buffers is skipped: it is not an
    // instance Setup registered. Any other error will not go away with the
    // next index, so stop rather than walk the whole index range.
    if (status == ERROR_MORE_DATA) continue;
    if (status != ERROR_SUCCESS) break;
    if (type != REG_SZ) continue;
    instance i;
    i.name = utf8::cvt<std::string>(std::wstring(name, name_length));
    i.id = utf8::cvt<std::string>(std::wstring(id, wcsnlen(id, id_size / sizeof(wchar_t))));
    if (found.count(i.name) > 0) continue;
    HKEY setup = nullptr;
    const std::wstring setup_path = std::wstring(ROOT) + L"\\" + utf8::cvt<std::wstring>(i.id) + L"\\Setup";
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, setup_path.c_str(), 0, KEY_READ | view, &setup) == ERROR_SUCCESS) {
      i.version = read_string(setup, L"Version");
      i.edition = read_string(setup, L"Edition");
      RegCloseKey(setup);
    }
    found[i.name] = i;
  }
  RegCloseKey(names);
}

}  // namespace

std::vector<instance> installed() {
  std::map<std::string, instance> found;
  read_view(KEY_WOW64_64KEY, found);
  // A 32-bit instance on 64-bit Windows registers in the other view.
  read_view(KEY_WOW64_32KEY, found);
  std::vector<instance> out;
  for (const auto &entry : found) out.push_back(entry.second);
  return out;
}
#else
std::vector<instance> installed() { return {}; }
#endif

}  // namespace mssql_instances
