// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>

// Whether the Microsoft Visual C++ Redistributable registered on this host is
// one the VCRuntime installer feature may be deselected against, as a decision
// free of MSI and of the registry so it can be unit tested (see
// vcredist_test.cpp). DetectVCRedist in installer_lib.cpp reads the registry
// and asks here.
//
// The feature carries the runtime as a merge module. Leaving it out is only
// safe where the redistributable is installed: it holds its own reference on
// the runtime files, so they stay when NSClient++ stops claiming them, and it
// registers itself under
//   HKLM\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\<arch>
// which the merge module does not write (GitHub #1776).
//
// "Registered" is not enough, though. Every 14.x redistributable since Visual
// Studio 2015 writes that key, and the agent is built with the v141 toolset: a
// host with only a 2015 or early-2017 redistributable has a runtime older than
// the agent was built for. So the registration has to say Installed = 1 - the
// key outlives an uninstall with Installed = 0 - and a version of at least
// 14.16, the runtime of the toolset the binaries are built with.
namespace installer {
namespace vcredist {

// The oldest redistributable the agent runs on: 14.16, Visual Studio 2017
// 15.9, the last release of the v141 toolset.
const unsigned long kMinimumMajor = 14;
const unsigned long kMinimumMinor = 16;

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

  registration() : present(false), has_installed(false), installed(0), has_version_major(false), version_major(0), has_version_minor(false), version_minor(0) {}
};

inline bool is_sufficient(const registration &r) {
  if (!r.present || !r.has_installed || r.installed != 1) return false;
  // A registration that does not say which version it is cannot be trusted to
  // be new enough.
  if (!r.has_version_major || !r.has_version_minor) return false;
  if (r.version_major != kMinimumMajor) return r.version_major > kMinimumMajor;
  return r.version_minor >= kMinimumMinor;
}

// One line for the MSI log, so a refused install can be explained from it.
inline std::string describe(const registration &r) {
  if (!r.present) return "not registered";
  std::string ret = r.has_installed ? "Installed=" + std::to_string(r.installed) : "no Installed value";
  if (r.has_version_major && r.has_version_minor) {
    ret += ", version " + std::to_string(r.version_major) + "." + std::to_string(r.version_minor);
  } else {
    ret += ", no version";
  }
  ret += is_sufficient(r) ? " (sufficient)"
                          : " (needs Installed=1 and at least " + std::to_string(kMinimumMajor) + "." + std::to_string(kMinimumMinor) + ")";
  return ret;
}

}  // namespace vcredist
}  // namespace installer
