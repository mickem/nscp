// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <settings/settings_env.hpp>

#include <cstring>
#include <list>

#ifdef WIN32
#include <cstdlib>
#include <str/utf8.hpp>
#include <windows.h>
#else
#include <stdlib.h>
#ifdef __APPLE__
#include <crt_externs.h>
#else
extern char **environ;
#endif
#endif

namespace settings {

namespace {

#ifdef WIN32
// Variable names are not case sensitive on Windows, so one written
// nscp_settings_... is the same variable; the overlay looks names up in upper
// case. Removed under the name as it was set.
env_overlay::variables_type take_variables() {
  env_overlay::variables_type found;
  std::list<std::wstring> names;
  if (wchar_t *block = GetEnvironmentStringsW()) {
    for (const wchar_t *entry = block; *entry != L'\0'; entry += wcslen(entry) + 1) {
      // The first character is skipped: the per-drive working directories are
      // kept as variables whose names start with '='.
      const wchar_t *separator = wcschr(entry + 1, L'=');
      if (separator == nullptr) continue;
      const std::wstring wide_name(entry, separator);
      std::string name = utf8::cvt<std::string>(wide_name);
      for (char &c : name) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
      }
      if (name.compare(0, strlen(env_overlay::prefix()), env_overlay::prefix()) != 0) continue;
      found[name] = utf8::cvt<std::string>(std::wstring(separator + 1));
      names.push_back(wide_name);
    }
    FreeEnvironmentStringsW(block);
  }
  for (const std::wstring &name : names) {
    // The C runtime keeps its own copy of the environment; an empty value
    // removes the variable from it and from the process block alike.
    _wputenv_s(name.c_str(), L"");
    SetEnvironmentVariableW(name.c_str(), nullptr);
  }
  return found;
}
#else
char **process_environment() {
#ifdef __APPLE__
  return *_NSGetEnviron();
#else
  return environ;
#endif
}

env_overlay::variables_type take_variables() {
  env_overlay::variables_type found;
  const std::size_t prefix_length = strlen(env_overlay::prefix());
  if (char **env = process_environment()) {
    for (; *env != nullptr; ++env) {
      const char *entry = *env;
      if (strncmp(entry, env_overlay::prefix(), prefix_length) != 0) continue;
      const char *separator = strchr(entry, '=');
      if (separator == nullptr) continue;
      found[std::string(entry, separator)] = std::string(separator + 1);
    }
  }
  // Afterwards, by name: unsetenv() moves the entries the loop above walks.
  for (const env_overlay::variables_type::value_type &v : found) {
    unsetenv(v.first.c_str());
  }
  return found;
}
#endif

}  // namespace

std::shared_ptr<const env_overlay> capture_process_environment() {
  static const std::shared_ptr<const env_overlay> overlay = std::make_shared<const env_overlay>(take_variables());
  return overlay;
}

}  // namespace settings
