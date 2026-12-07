// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once
#include <boost/algorithm/string.hpp>
#include <boost/filesystem.hpp>
#include <boost/noncopyable.hpp>
#include <error/error.hpp>
#include <str/utf8.hpp>
#include <win/windows.hpp>

namespace dll {
namespace win32 {
class impl : public boost::noncopyable {
  HMODULE handle_;
  boost::filesystem::path module_;
  // Whether the last load had to fall back to the legacy DLL search order
  // (see load_library()). The caller has the logger, so it reports it.
  bool legacy_search_;

  // LoadLibraryExW search flags, spelled out because the XP toolset's SDK
  // predates them. Together: the folder the module itself is in, the
  // application folder, System32 and any AddDllDirectory() folder - never the
  // current directory, and never PATH.
  static constexpr DWORD kSearchDllLoadDir = 0x00000100;   // LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
  static constexpr DWORD kSearchDefaultDirs = 0x00001000;  // LOAD_LIBRARY_SEARCH_DEFAULT_DIRS

  // The flags exist where AddDllDirectory does: Windows 8, and Windows 7 /
  // 2008 R2 with KB2533623. An older loader rejects them with
  // ERROR_INVALID_PARAMETER rather than ignoring them.
  static bool safe_search_supported() {
    static const bool supported = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "AddDllDirectory") != nullptr;
    return supported;
  }

 public:
  explicit impl(const boost::filesystem::path &module) : handle_(nullptr), module_(module), legacy_search_(false) {
    if (!boost::filesystem::is_regular_file(module_)) {
      module_ = fix_module_name(module_);
    }
  }
  static boost::filesystem::path fix_module_name(boost::filesystem::path module) {
    if (boost::filesystem::is_regular_file(module)) return module;
    /* this one (below) is wrong I think */
    boost::filesystem::path mod = module / get_extension();
    if (boost::filesystem::is_regular_file(mod)) return mod;
    mod = boost::filesystem::path(module.string() + get_extension());
    if (boost::filesystem::is_regular_file(mod)) return mod;
    return module;
  }

  static std::string get_extension() { return ".dll"; }

  static bool is_module(const std::string &file) { return boost::ends_with(file, get_extension()); }

  // A plain LoadLibrary resolves the module's own imports through the legacy
  // search order, which includes the process's current directory and PATH -
  // so an administrator running `nscp test` or `nscp client` from a folder
  // another user can write to could have that user's DLL loaded into the
  // agent in place of a dependency. The module is therefore loaded by its
  // full path with the search narrowed to the folders the installer owns.
  //
  // A module whose dependency lives only on PATH (a database client library
  // installed elsewhere, say) would stop loading under that rule, so when the
  // narrowed search cannot find a dependency the legacy one is tried once
  // more and the caller told, through used_legacy_search(), to say so. That
  // keeps every setup that loads today loading, and the fallback can only
  // ever supply a library the safe search did not find - not shadow one it
  // did.
  void load_library() {
    if (handle_ != nullptr) unload_library();
    legacy_search_ = false;
    // The search flags refuse a relative path outright.
    const boost::filesystem::path full = boost::filesystem::absolute(module_);
    if (safe_search_supported()) {
      handle_ = LoadLibraryExW(full.native().c_str(), nullptr, kSearchDllLoadDir | kSearchDefaultDirs);
      if (handle_ != nullptr) return;
      const DWORD safe_error = GetLastError();
      // Not found - the module or one of its imports - is the only failure
      // the legacy search could answer differently. Anything else (a bad
      // image, DllMain refusing) would fail the same way again.
      if (safe_error != ERROR_MOD_NOT_FOUND)
        throw dll_exception("Could not load library: " + utf8::cvt<std::string>(error::lookup::last_error(safe_error)) + ": " + module_.filename().string());
      legacy_search_ = true;
    }
    handle_ = LoadLibraryW(full.native().c_str());
    if (handle_ == nullptr) {
      legacy_search_ = false;
      throw dll_exception("Could not load library: " + utf8::cvt<std::string>(error::lookup::last_error()) + ": " + module_.filename().string());
    }
  }
  // True when the module loaded only because the legacy search found a
  // dependency the narrowed one did not (see load_library()).
  bool used_legacy_search() const { return legacy_search_; }
  LPVOID load_proc(const std::string &name) const {
    if (handle_ == nullptr) throw dll_exception("Failed to load process since module is not loaded: " + module_.filename().string());
    LPVOID ep = GetProcAddress(handle_, name.c_str());
    return ep;
  }

  void unload_library() {
    if (handle_ == nullptr) return;
    FreeLibrary(handle_);
    handle_ = nullptr;
  }
  bool is_loaded() const { return handle_ != nullptr; }
  boost::filesystem::path get_file() const { return module_; }
  std::string get_filename() const { return module_.filename().string(); }
  std::string get_module_name() const {
    std::string ext = ".dll";
    std::string::size_type l = ext.length();
    std::string fn = get_filename();
    if ((fn.length() > l) && (fn.substr(fn.size() - l) == ext)) return fn.substr(0, fn.size() - l);
    return fn;
  }
};
}  // namespace win32
}  // namespace dll