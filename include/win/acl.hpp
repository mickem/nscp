// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#ifdef WIN32

#include <list>
#include <nscp/service_account.hpp>
#include <string>

namespace nsclient {
namespace windows_acl {

// Lock a directory down to SYSTEM and the local Administrators group: take
// ownership, grant those two, and stop it inheriting anything else.
//
// This exists for the modern layout's shared folder under %ProgramData%, which
// holds the configuration (web and target passwords), the fleet identity's
// private key and the agent's log. %ProgramData% itself grants
// `Users: Read & Execute` by inheritance, so a folder created there is
// world-readable unless inheritance is explicitly broken - which makes a naive
// move out of Program Files a downgrade rather than a fix.
//
// Two separate things have to be true, and each is a trap on its own:
//
//  - Inheritance must be broken. Adding two explicit ACEs while leaving
//    inheritance on leaves the inherited `Users: Read` in place beside them.
//  - The directory must be *owned* by SYSTEM or Administrators. %ProgramData%
//    also grants Users create-folder plus an inherit-only `CREATOR OWNER: Full`,
//    so a standard user can pre-create our folder before we first run and own
//    it. An owner keeps implicit READ_CONTROL | WRITE_DAC regardless of the
//    DACL, so an unowned fix is one the excluded account can simply undo.
//
// A third trap, and the reason everything here works on an open handle rather
// than a path name: the directory entry may not be a directory at all.
// %ProgramData% lets a standard user create a *junction* (or symbolic link)
// named NSClient++ before we first run, and every path-based API follows it -
// create_directories succeeds, SetNamedSecurityInfo applies the owner and
// DACL to the junction's *target*, and the entry in %ProgramData% stays the
// user's to delete and replace with a real folder holding a configuration of
// their choosing. So the object is opened without following reparse points,
// checked to be a plain directory, and secured through that same handle;
// anything else is refused.
//
// Returns true when the directory ends up owned by Administrators and with the
// intended DACL. On failure `errors` describes what went wrong; the caller
// decides how loud to be.
//
// Nobody is let in on behalf of a service that runs under an account of its
// own. On success `errors` then holds the warning that says so, with the command
// that gives the account access. What an administrator has already set up for
// the service is not undone: a folder that lets in the service's account, and
// otherwise passes inspect_protection(), is left as it is; so is one that may
// do so while the account is not known (service_account::may_be_for_service),
// with a warning.
bool protect_directory(const std::string &path, std::list<std::string> &errors);
// The same for a service that has been looked up already.
bool protect_directory_for(const std::string &path, const service_account::identity &service, std::list<std::string> &errors);

// Whether the entry at `path` is a reparse point (junction, symbolic link or
// similar) rather than a real file or directory. Cheap and needs no access to
// the object itself, so it is safe to ask from an unprivileged process. A path
// that does not exist, or whose attributes cannot be read, is reported as not
// a reparse point; `errors` says why when that happens.
bool is_reparse_point(const std::string &path, std::list<std::string> &errors);

// What could be determined about a directory's protection.
enum class protection {
  // Owned by SYSTEM or Administrators, and no ACE grants anyone else but the
  // service's own account. That account may own what it has an entry on.
  restricted,
  // Someone else has access, or owns it (and so can grant themselves access).
  open,
  // The security descriptor could not be read at all. Distinct from `open` on
  // purpose: the most common reason is that the caller is not privileged
  // enough to read it, which is what a *correctly* locked-down folder looks
  // like from an unelevated process. Treating that as "wide open" produces a
  // frightening warning about a folder that is in fact exactly right.
  //
  // Also the answer when somebody else has access who may be the service, whose
  // account is not known (service_account::may_be_for_service). The caller gets
  // a warning for that one.
  unknown,
};

// Read back the owner and the DACL and report which of the three above applies.
// Used by the caller to verify rather than assume - "we set a DACL" and "the
// DACL excludes everyone else" are different claims, and both traps above are
// cases where the first is true and the second is not.
//
// The service's account is only looked up when somebody besides SYSTEM and
// Administrators is found. `warning`, when given, is set to what an operator
// should be told about a folder that is left alone; usually nothing.
protection inspect_protection(const std::string &path, std::list<std::string> &errors, std::string *warning = nullptr);
protection inspect_protection_for(const std::string &path, const service_account::identity &service, std::list<std::string> &errors,
                                  std::string *warning = nullptr);

// inspect_protection() for callers that have the access to tell the difference
// and only care whether the directory is locked down. Anything other than
// `restricted` is false.
bool is_protected(const std::string &path, std::list<std::string> &errors);

// The strict version: SYSTEM and Administrators only. What is adopted because
// "only an administrator can have written it" has to pass this one, or a
// service account with few rights could plant what a service running as SYSTEM
// then loads.
bool is_administrators_only(const std::string &path, std::list<std::string> &errors);

// Make a file or directory inherit its security from its parent, discarding
// whatever descriptor it carried, and propagate that through any subtree
// below it.
//
// This exists for the layout migration: a same-volume rename keeps the file's
// old security descriptor, so nsclient.ini and the fleet identity's private
// key arrive inside the locked-down shared folder still carrying the
// `Users: Read & Execute` ACEs they inherited in Program Files - readable by
// every account on the machine while the folder around them claims otherwise.
// Resetting to inherit-only makes the entry pick up exactly the folder's
// SYSTEM + Administrators ACEs. (A cross-volume move is a copy and needs no
// help: new files inherit from where they are created.)
bool reset_to_inherited(const std::string &path, std::list<std::string> &errors);

}  // namespace windows_acl
}  // namespace nsclient

#endif
