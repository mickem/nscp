// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <iosfwd>
#include <string>
#include <vector>

// `nscp update`: find the latest release, verify its signed manifest, download
// the package built for this host, verify that, and install it.
//
// A one-shot command on purpose. Replacing the agent takes root or
// Administrator, which the service account is not on Linux and macOS, and on
// Windows the installer stops the service - so the update runs next to the
// service rather than inside it: by hand, or from a job the operator
// schedules.
//
// The decisions are in include/update/update.hpp, which is unit tested; this
// file is the part that talks to the network, the disk and the installer.
namespace update_cli {

struct options {
  // Report whether an update exists and stop.
  bool check = false;
  // Download and verify the package, then stop without installing.
  bool download_only = false;
  bool include_prerelease = false;
  // Install an older version than the running one (with `to`).
  bool allow_downgrade = false;
  // A GitHub-style releases API url.
  std::string url = "https://api.github.com/repos/mickem/nscp/releases";
  // A specific version instead of the latest.
  std::string to;
  // The package to take, as the part of its name after `NSCP-<version>-`,
  // instead of the one detected for this host.
  std::string asset;
  // Where the package is downloaded. Empty: a private temporary directory.
  std::string directory;
  // PEM files with release public keys, replacing the compiled-in ones.
  std::vector<std::string> public_key_files;
  std::string ca;
  // `ca` is the bundle exported from the platform's store (${ca-path}), not
  // one the caller chose: on Windows it may be refreshed from that store.
  bool ca_is_platform_bundle = false;
  std::string tls_version = "tlsv1.2+";
  std::string verify_mode = "peer";
  unsigned int timeout_seconds = 60;
};

// Returns the process exit code: 0 when the host is up to date, the update
// was installed (or, on Windows, handed to the installer), or the requested
// check or download succeeded; 1 otherwise. `running_version` is what this
// build reports as its version.
int run(const options &opts, const std::string &running_version, std::ostream &out, std::ostream &err);

}  // namespace update_cli
