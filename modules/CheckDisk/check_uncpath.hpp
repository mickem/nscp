// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <check/path_access_policy.hpp>
#include <nscapi/protobuf/command.hpp>
#include <parsers/where/node.hpp>
#include <string>

namespace uncpath_check {

// Free-space of a single UNC path (e.g. \\server\share). check_drivesize only
// sees OS-mounted drives; this check takes an arbitrary UNC path, optionally
// authenticates with alternate credentials, and reports quota-aware free space.
struct unc_obj {
  std::string path;
  long long size;       // total bytes on the share
  long long free;       // total free bytes on the share
  long long user_free;  // free bytes available to the querying user (quota-aware)
  bool ok;              // false if the path could not be queried
  std::string error;    // populated when ok == false

  unc_obj() : size(0), free(0), user_free(0), ok(false) {}

  std::string get_path() const { return path; }
  long long get_size() const { return size; }
  long long get_free() const { return free; }
  long long get_used() const { return size - free; }
  long long get_user_free() const { return user_free; }
  long long get_free_pct() const { return size == 0 ? 0 : (free * 100 / size); }
  long long get_used_pct() const { return size == 0 ? 0 : ((size - free) * 100 / size); }
  std::string get_free_human(parsers::where::evaluation_context context) const;
  std::string get_used_human(parsers::where::evaluation_context context) const;
  std::string get_size_human(parsers::where::evaluation_context context) const;

  std::string show() const { return path; }
};

// Platform data acquisition: query free space for `path`, optionally connecting
// with (user, password) first. On Windows uses WNetAddConnection2 +
// GetDiskFreeSpaceEx; on Unix statvfs (only for locally-mounted paths).
unc_obj query(const std::string &path, const std::string &user, const std::string &password);

namespace check {
// `remote` is the module's file access policy, consulted for `remote hosts`
// only: this check exists to reach a server, so which servers a caller may
// name is the one thing there is to hold it to. Null holds nothing.
void check_uncpath(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response,
                   const ::check::access::path_policy *remote = nullptr);
}  // namespace check

}  // namespace uncpath_check
