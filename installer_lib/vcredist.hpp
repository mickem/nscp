// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>

// Whether the Microsoft Visual C++ Redistributable registered on this host is
// one the VCRuntime installer feature may be deselected against, as a decision
// free of MSI and of the registry so it can be unit tested (see
// vcredist_test.cpp). DetectVCRedist in installer_lib.cpp reads the registry
// and the runtime on disk, and asks here.
//
// The feature carries the runtime as a merge module. Leaving it out is only
// safe where the redistributable is installed: it holds its own reference on
// the runtime files, so they stay when NSClient++ stops claiming them, and it
// registers itself under
//   HKLM\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\<arch>
// which the merge module does not write (GitHub #1776).
//
// "Registered" is not enough, for three reasons.
//
// - The key outlives an uninstall, with Installed = 0.
//
// - Every 14.x redistributable since Visual Studio 2015 writes it, and the
//   agent is built with the v141 toolset: a host with only a 2015 or
//   early-2017 redistributable has a runtime older than the agent was built
//   for. So the version has to be at least 14.16.
//
// - The redistributable only holds a reference on the files it shipped. Where
//   an earlier NSClient++ raised the shared runtime above the redistributable's
//   version, the files on disk are the newer ones, and the newer runtime
//   consists of more files. Dropping NSClient++'s claim then deletes exactly
//   the files the redistributable never had and leaves the rest at the newer
//   version: a 14.44 msvcp140.dll without the vcruntime140_1.dll it imports,
//   on a host whose redistributable is 14.16. That breaks every program on the
//   host that uses the runtime, not just the agent. So the redistributable
//   also has to be at least as new as the runtime on disk - which a
//   redistributable that installed those files itself always is.
namespace installer {
namespace vcredist {

// The oldest redistributable the agent runs on: 14.16, Visual Studio 2017
// 15.9, the last release of the v141 toolset.
const unsigned long kMinimumMajor = 14;
const unsigned long kMinimumMinor = 16;

// The version of vcruntime140.dll in the system folder, when there is one.
struct runtime_version {
  bool known;
  unsigned long version_major;
  unsigned long version_minor;
  unsigned long build;

  runtime_version() : known(false), version_major(0), version_minor(0), build(0) {}
  runtime_version(unsigned long version_major_, unsigned long version_minor_, unsigned long build_)
      : known(true), version_major(version_major_), version_minor(version_minor_), build(build_) {}
};

// What one registry view holds under VC\Runtimes\<arch>. A value that is
// missing, or is not a DWORD, leaves its has_ flag false.
struct registration {
  bool present;
  bool has_installed;
  unsigned long installed;
  bool has_version_major;
  unsigned long version_major;
  bool has_version_minor;
  unsigned long version_minor;
  bool has_build;
  unsigned long build;

  registration()
      : present(false),
        has_installed(false),
        installed(0),
        has_version_major(false),
        version_major(0),
        has_version_minor(false),
        version_minor(0),
        has_build(false),
        build(0) {}
};

inline std::string to_string(const runtime_version &v) {
  return std::to_string(v.version_major) + "." + std::to_string(v.version_minor) + "." + std::to_string(v.build);
}

// An installed redistributable that says which version it is.
inline bool is_installed(const registration &r) {
  return r.present && r.has_installed && r.installed == 1 && r.has_version_major && r.has_version_minor;
}

inline bool meets_minimum(const registration &r) {
  if (r.version_major != kMinimumMajor) return r.version_major > kMinimumMajor;
  return r.version_minor >= kMinimumMinor;
}

// A registration without a build number counts as build 0: it then only
// covers a runtime on disk of an older major.minor.
inline bool covers(const registration &r, const runtime_version &on_disk) {
  if (!on_disk.known) return true;
  if (r.version_major != on_disk.version_major) return r.version_major > on_disk.version_major;
  if (r.version_minor != on_disk.version_minor) return r.version_minor > on_disk.version_minor;
  return (r.has_build ? r.build : 0) >= on_disk.build;
}

inline bool is_sufficient(const registration &r, const runtime_version &on_disk) {
  return is_installed(r) && meets_minimum(r) && covers(r, on_disk);
}

// One line for the MSI log, so a refused install can be explained from it.
inline std::string describe(const registration &r, const runtime_version &on_disk) {
  if (!r.present) return "not registered";
  std::string ret = r.has_installed ? "Installed=" + std::to_string(r.installed) : "no Installed value";
  if (r.has_version_major && r.has_version_minor) {
    ret += ", version " + std::to_string(r.version_major) + "." + std::to_string(r.version_minor);
    if (r.has_build) ret += "." + std::to_string(r.build);
  } else {
    ret += ", no version";
  }
  if (!is_installed(r) || !meets_minimum(r)) {
    return ret + " (needs Installed=1 and at least " + std::to_string(kMinimumMajor) + "." + std::to_string(kMinimumMinor) + ")";
  }
  if (!covers(r, on_disk)) return ret + " (older than the " + to_string(on_disk) + " runtime on this computer)";
  return ret + " (sufficient)";
}

}  // namespace vcredist
}  // namespace installer
