// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <functional>
#include <string>

namespace nsclient {
namespace core {
// Who may read the store's files. What modules keep there includes private
// values (web sessions, what a script stores), so no account but the service's
// and the administrators' has any business reading it.
//
// On Unix that is the file mode: 0600, like agent-state.json and an export.
// SQLite gives the -wal and -shm files it creates the mode and the owner of
// the database, so the database has to have them before SQLite opens it.
//
// On Windows it is the folder's DACL, which the files inherit.
//
// Everything here opens (and closes) the file itself, which on Unix drops
// every lock this process holds on it: only ever call it while this process
// has no database open under that name.
namespace storage_files {
// Is given one line for each thing that could not be done.
typedef std::function<void(const std::string &)> reporter;

// Creates `folder` when it is missing, for the service rather than for whoever
// runs this. On Unix every level that is created is handed to the owner of
// `owner_reference`, when root runs this (nothing is when it is empty). On
// Windows a folder this call creates is, with `lock_down`, restricted to SYSTEM
// and Administrators before anything is written into it, or left as it is when
// this process is neither: it would shut itself out. A service with an account
// of its own is not let in, only warned about. One that is there already is
// left with the permissions it has. False, with why, when there is no folder
// afterwards; what else goes wrong is only reported.
bool create_folder(const std::string &folder, bool lock_down, const std::string &owner_reference, std::string &error, const reporter &report);

// Windows: reports a store folder that is there already when the service runs
// under an account of its own that cannot use it, with the command that lets
// it in. Silent when this process cannot tell. Nothing to do elsewhere, where
// socket_helpers::service_access_warning() has the answer.
void warn_unusable(const std::string &folder, const reporter &report);

// Creates `file` empty and readable by this account only, unless there is
// something under that name; `created` says which. On Windows nothing is
// created: whoever opens the file next does, with the folder's permissions.
bool create_private(const std::string &file, bool &created, std::string &error);

// A folder of root's that a group other than root's may write to (root:nsclient
// 2770) is how a service gets at its files through its group, and 0600 on a file
// of root's in it would shut the service out. Gives such a file, handed to the
// folder's group already, 0660. Any other is left as it is. Does nothing unless
// root runs it, and nothing on Windows.
void share_with_folder_group(const std::string &file, const reporter &report);

// Gives `file` the owner, group and mode of `original`, which it is about to
// replace. Where the owner cannot be kept it stays private. Nothing to do when
// there is no `original`, or on Windows.
void copy_access(const std::string &original, const std::string &file, const reporter &report);

// Takes the access of everybody else off a file that is there: a mode wider
// than 0600 becomes 0600, or 0660 at most for one share_with_folder_group()
// is for. Only a regular file with one link that this account
// owns (or any, as root); anything else is left as it is. Nothing to do on
// Windows.
void make_private(const std::string &file, const reporter &report);

// Whether this process runs as a service, or as LocalSystem: on Windows, the
// account whose profile ${data-path} names is the service's then. Always true
// elsewhere, where ${data-path} is the same for everybody.
bool is_service_process();

// A hint for a file this account may not look at, starting with a space.
std::string access_hint();
}  // namespace storage_files
}  // namespace core
}  // namespace nsclient
