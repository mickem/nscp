// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <facts/os_release.hpp>
#include <string>
#include <vector>

// The pure half of `nscp update`: what a release is, whether its signed
// manifest can be trusted, which of its packages belongs on this host and how
// that package is installed. Nothing here touches the network, the file
// system or a process, so all of it is unit tested; service/update_cli.cpp
// owns the transport, the download and the installer.
//
// The trust model, in one place because every function below serves it:
//
//   * A release carries `NSCP-<version>-manifest.json`, listing the SHA-256
//     and size of every package, and `NSCP-<version>-manifest.json.sig`, an
//     Ed25519 signature over it made with the release key.
//   * The agent carries the release *public* key (release_public_keys()). It
//     is the only trust anchor: TLS to the download host, the host itself and
//     the release listing are all untrusted, and may be a mirror.
//   * A package is installed only when the manifest verifies, names the
//     version the release claims, is newer than what is running, and the
//     downloaded bytes have the size and digest the manifest lists.
//
// What this does not defend against is a server that keeps answering with an
// old (validly signed) release: the agent then simply sees no update.
namespace self_update {

// --- versions ----------------------------------------------------------------

// A dotted release version, `0.30.2` or `0.30.2.1`, as tags and the running
// build spell it. Deliberately stricter than the version type check_nscp_update
// uses for reporting: what is parsed here decides whether a package gets
// installed, so anything but digits and dots is refused rather than guessed at.
struct version {
  std::vector<unsigned long> parts;
  std::string to_string() const;
};

// Parse `text`, accepting a leading `v` and ignoring anything after the first
// space (the running build reports "0.30.2 2026-12-24"). False, with `out`
// untouched, when it is not one to four dot-separated numbers.
bool parse_version(const std::string &text, version &out);

// <0, 0 or >0 as `left` is older than, the same as or newer than `right`.
// Missing trailing parts count as zero, so 0.30 equals 0.30.0.
int compare(const version &left, const version &right);

// --- the signed manifest -----------------------------------------------------

struct manifest_asset {
  std::string name;    // file name, e.g. NSCP-0.30.3-x64.msi
  std::string sha256;  // 64 lowercase hex characters
  unsigned long long size = 0;
};

struct manifest {
  std::string product;
  std::string version;
  std::vector<manifest_asset> assets;

  // The entry called `name`, or nullptr.
  const manifest_asset *find(const std::string &name) const;
};

// `NSCP-<version>-manifest.json`; the signature is that name plus `.sig`.
std::string manifest_file_name(const std::string &version);

// The exact bytes the release key signs: a domain prefix, a NUL, then the
// manifest file byte for byte. The prefix is what stops a signature made for
// something else with the same key from being replayed as a manifest.
std::string manifest_signing_bytes(const std::string &manifest_bytes);

// Whether `signature_b64` is an Ed25519 signature over `manifest_bytes` by
// any of `public_keys_pem`. Several keys exist so a key can be rotated: a
// release signed with the new one is accepted by agents that carry both.
// False, with `error` set, when none verifies or there is no key at all.
bool verify_manifest(const std::vector<std::string> &public_keys_pem, const std::string &manifest_bytes, const std::string &signature_b64, std::string &error);

// Parse manifest bytes that have already been verified. Every field is still
// validated, because it ends up in a file name and a command line: the schema
// must be one this build knows, the version a real version, each name a plain
// file name made of [A-Za-z0-9._+-] that starts with `NSCP-<version>-`, each
// digest 64 hex characters and each size positive.
bool parse_manifest(const std::string &manifest_bytes, manifest &out, std::string &error);

// The release public keys compiled into this build (libs/update/release_keys.cpp).
// Empty in a build that was given none, which cannot update itself unless a
// key is passed on the command line.
const std::vector<std::string> &release_public_keys();

// --- the release listing -----------------------------------------------------

struct release_asset {
  std::string name;
  std::string url;
};

struct release {
  std::string tag;
  bool prerelease = false;
  std::vector<release_asset> assets;

  // The download url of the asset called `name`, or empty.
  std::string url_of(const std::string &name) const;
};

// Pick a release out of a GitHub releases API answer: a single object (from
// `/releases/latest` or `/releases/tags/<tag>`) or an array (from
// `/releases`), of which the first that is not a draft - nor a pre-release,
// unless `include_prerelease` - is taken. Untrusted input: it only says where
// to download from, never what to trust.
bool parse_release(const std::string &payload, bool include_prerelease, release &out, std::string &error);

// --- choosing the package ----------------------------------------------------

struct platform {
  std::string os;    // "windows", "linux" or "macos"
  std::string arch;  // "x64", "x86" or "arm64"
  // Linux only, from /etc/os-release: ID, ID_LIKE (split), VERSION_ID and
  // VERSION_CODENAME.
  std::string distro_id;
  std::vector<std::string> distro_like;
  std::string distro_version;
  std::string distro_codename;
  // Windows only: the build for Windows XP and Server 2003.
  bool legacy_windows = false;
};

// Fill the distro_* members from a parsed os-release (facts/os_release.hpp).
void apply_os_release(const distro_release::info &release, platform &out);

// The part of a package's file name after `NSCP-<version>-`, for the packages
// a release is built for: `x64.msi`, `ubuntu-24.04-amd64.deb`,
// `rocky-9-x86_64.rpm`, `macos-arm64.pkg`. False, with `error` saying what
// was detected, on a platform no package is built for - a package for another
// distribution release is never substituted, because it is linked against
// that release's libraries.
bool select_asset_suffix(const platform &host, std::string &suffix, std::string &error);

// `NSCP-<version>-<suffix>`.
std::string asset_file_name(const std::string &version, const std::string &suffix);

// --- installing --------------------------------------------------------------

enum class package_kind { unknown, msi, deb, rpm, pkg };

// By file extension.
package_kind kind_of(const std::string &file_name);

// The package manager tools found on this host, for install_command.
struct installer_tools {
  bool apt_get = false;
  bool dnf = false;
  bool yum = false;
  // The package being installed is older than the one installed.
  bool downgrade = false;
  // Windows: the folder the agent is installed in. The MSI installs into
  // its default folder unless told, and an agent installed elsewhere would
  // be moved there, leaving its configuration behind.
  std::string install_location;
};

// The argument vector that installs `file` unattended. Never a shell string:
// the caller executes it directly. `log_file` is where msiexec writes its
// verbose log and is ignored for the other kinds. Empty for an unknown kind.
//
//   msi  msiexec /i <file> /qn /norestart /l*v <log>
//   deb  apt-get install -y ... <file>   (dpkg -i without apt-get)
//   rpm  dnf install -y <file>           (yum, then rpm -U, without dnf)
//   pkg  /usr/sbin/installer -pkg <file> -target /
// `tools.downgrade` selects the form that goes back to an older package,
// which the upgrade form of every package manager refuses or skips.
std::vector<std::string> install_command(package_kind kind, const std::string &file, const std::string &log_file, const installer_tools &tools);

// --- urls --------------------------------------------------------------------

// Where a redirect leads: `location` itself when it is absolute, or resolved
// against the url that answered when it is a server-relative path. False for
// anything else, and for a redirect from https to another scheme - a download
// that started encrypted does not continue in the clear.
bool resolve_redirect(const std::string &current_url, const std::string &location, std::string &next_url, std::string &error);

}  // namespace self_update
