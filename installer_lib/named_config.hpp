// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

// What to make of loading a configuration the operator named on the command
// line (CONFIGURATION_TYPE or IMPORT_CONFIG), as a decision free of MSI and of
// the settings core so it can be unit tested (see named_config_test.cpp).
//
// Two custom actions ask: ImportConfig, which reads the configuration before
// anything is installed, and ExecWriteConfig, which loads it again - as
// LocalSystem, where a per-user proxy or trust store no longer applies - to
// write to it.
//
// "It logged an error" is not the question. The settings core boots an
// https:// source that could not be fetched just the same as one that could:
// the store is created, it is the active context, and the only sign is an
// error-level line. But an existing nsclient.ini with one unreadable include
// leaves exactly the same sign, and that host must stay upgradable with the
// command line it was installed with. What tells the two apart is whether the
// host already runs on the named configuration:
//
//    (And only when the named context is the one that ended up active. The
//    core skips a named context that does not exist yet and boots the next
//    boot.ini entry instead, so the error may be that entry's: moving a host
//    off a dead settings server onto a local file that is still to be created
//    logs the dead server's error, not the file's.)
//
//  - it does not (a fresh install, or a switch to another source): nothing
//    that works is at stake, and carrying on means an agent on a default
//    configuration that never used what was asked for. That is a failure.
//  - it does: the install is an upgrade of a host that was already living with
//    those errors. It keeps the old handling - flag it, leave the
//    configuration alone, carry on.
//
// One failed load leaves no error at all: a plain http:// source. The agent
// refuses to fetch it unless boot.ini opts in with `[tls] allow plaintext`,
// and says so at warning level on purpose - a host that was configured with
// such a url before the refusal existed must stay upgradable, and an error
// line would flag its configuration as unreadable on every upgrade. So the
// refusal is worked out here instead (is_refused_plaintext) and counts exactly
// as an error does: a failure for a host that is not on that url yet, the old
// handling for one that is.
namespace installer {
namespace named_config {

enum class verdict {
  // Loaded without complaint.
  loaded,
  // The host's own configuration, loaded with errors: not ours to fail.
  loaded_with_errors,
  // Not loaded, or not cleanly and with nothing on the host to fall back on.
  failed
};

struct load_result {
  // init_installer_settings() returned true.
  bool booted = false;
  // The settings logger saw an error-level message.
  bool has_errors = false;
  // The named context is a plain http:// source the agent refuses to fetch
  // (see is_refused_plaintext). Nothing was downloaded and no error says so.
  bool refused_plaintext = false;
  // The named context is the one the settings core ended up activating, as
  // opposed to a boot.ini entry it fell back to.
  bool named_is_active = false;
  // The named context is one this host's boot.ini already lists.
  bool host_already_uses_it = false;
};

inline verdict judge(const load_result &r) {
  if (!r.booted) return verdict::failed;
  if (!r.has_errors && !r.refused_plaintext) return verdict::loaded;
  if (!r.named_is_active) return verdict::loaded_with_errors;
  return r.host_already_uses_it ? verdict::loaded_with_errors : verdict::failed;
}

namespace detail {
inline std::string canonical(const std::string &context) {
  const std::string::size_type first = context.find_first_not_of(" \t");
  if (first == std::string::npos) return "";
  std::string out = context.substr(first, context.find_last_not_of(" \t") - first + 1);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}
}  // namespace detail

// Whether the named context is a remote source the agent will not fetch: plain
// http, without the `[tls] allow plaintext = true` opt-in in boot.ini (pass
// what the settings core read from it). Only the named context itself is
// looked at - the settings core picks its http store on this same scheme - not
// an include inside a file that was fetched over https.
inline bool is_refused_plaintext(const std::string &context, const bool allow_plaintext) {
  if (allow_plaintext) return false;
  return detail::canonical(context).compare(0, 7, "http://") == 0;
}

// Whether `named` is among the contexts boot.ini lists. Both sides are expected
// expanded the same way (aliases and host name placeholders resolved) by the
// caller; here it is only case and surrounding blanks that are forgiven, since
// Windows paths and url schemes are written either way.
inline bool is_listed(const std::string &named, const std::vector<std::string> &boot_ini_contexts) {
  const std::string wanted = detail::canonical(named);
  if (wanted.empty()) return false;
  for (const std::string &c : boot_ini_contexts) {
    if (detail::canonical(c) == wanted) return true;
  }
  return false;
}

// The context as it may appear in an error message. A settings url can carry a
// credential - `?token=...`, or `user:password@host` - and the message goes to
// the MSI log, an error dialog and, through Windows Installer, the Application
// event log. So the query, the fragment and any user info are dropped, which is
// what the settings core does for its own log lines (to_log_safe_context).
inline std::string log_safe(const std::string &context) {
  std::string out = context.substr(0, context.find_first_of("?#"));
  const std::string::size_type scheme = out.find("://");
  if (scheme == std::string::npos) return out;
  const std::string::size_type authority = scheme + 3;
  const std::string::size_type path = out.find('/', authority);
  const std::string::size_type at = out.rfind('@', path == std::string::npos ? std::string::npos : path);
  if (at != std::string::npos && at >= authority) out.erase(authority, at - authority + 1);
  return out;
}

}  // namespace named_config
}  // namespace installer
