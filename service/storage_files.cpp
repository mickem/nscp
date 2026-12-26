// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#ifdef WIN32
#include <win/windows.hpp>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#endif

#include <boost/filesystem.hpp>
#include <list>
#include <net/socket/socket_helpers.hpp>
#include <str/utf8.hpp>
#include <vector>
#include <win/acl.hpp>

#include "storage_files.hpp"
#ifdef WIN32
#include <win/service_account.hpp>
#endif

namespace nsclient {
namespace core {
namespace storage_files {

#ifdef WIN32
namespace {
// Whether this process's token carries a well-known group (or user), enabled:
// an administrator's process that is not elevated has Administrators for
// denying only, which does not count.
bool token_has(const WELL_KNOWN_SID_TYPE type) {
  unsigned char sid[SECURITY_MAX_SID_SIZE] = {};
  DWORD size = sizeof(sid);
  if (!::CreateWellKnownSid(type, nullptr, sid, &size)) return false;
  BOOL member = FALSE;
  return ::CheckTokenMembership(nullptr, sid, &member) != 0 && member != FALSE;
}

// Restricts a folder this process has just made to SYSTEM and Administrators,
// and says what is wrong with it afterwards, if anything.
void restrict_folder(const std::string &folder, const reporter &report) {
  const service_account::identity service = service_account::resolve();
  std::list<std::string> errors;
  if (token_has(WinBuiltinAdministratorsSid)) {
    if (windows_acl::protect_directory_for(folder, service, errors)) {
      // What there is to say about it all the same: a service that has no
      // access to it.
      for (const std::string &e : errors) report(e);
      return;
    }
    for (const std::string &e : errors) report("acl: " + e);
    report("could not restrict " + folder + " to SYSTEM and Administrators: what the agent stores can be read by every user who can read the folder it is in");
    return;
  }
  // SYSTEM and Administrators are the only ones left with access, so a process
  // that is neither (a service with an account of its own) would shut itself
  // out of the folder it has just made. It is fine as it is where the folder
  // around it is for the three of them.
  if (windows_acl::inspect_protection_for(folder, service, errors) == windows_acl::protection::restricted) return;
  report(folder + " was created without administrator rights, so it has the permissions of the folder it is in. Where that one can be read by every user, so " +
         "can what the agent stores: restrict it to SYSTEM, Administrators and the service's account");
  warn_unusable(folder, report);
}
}  // namespace
#endif

void warn_unusable(const std::string &folder, const reporter &report) {
#ifdef WIN32
  const service_account::identity service = service_account::resolve();
  if (service.type != service_account::identity::kind::account) return;
  // Not being allowed to look says nothing about the service, unless this is
  // the service.
  std::list<std::string> ignored;
  if (!service_account::caller_is_service(service) && windows_acl::inspect_protection_for(folder, service, ignored) == windows_acl::protection::unknown) {
    return;
  }
  const std::string warning = service_account::access_warning(service, {folder}, true);
  if (!warning.empty()) report(warning);
#else
  static_cast<void>(folder);
  static_cast<void>(report);
#endif
}

bool create_folder(const std::string &folder, const bool lock_down, const std::string &owner_reference, std::string &error, const reporter &report) {
  if (folder.empty()) return true;
  boost::system::error_code ec;
  if (boost::filesystem::is_directory(folder, ec)) return true;
#ifndef WIN32
  // Every level that is missing, outermost first: each is made here, and so
  // each is the service's to be able to use.
  std::vector<std::string> missing;
  for (boost::filesystem::path level = folder; !level.empty() && !boost::filesystem::exists(level, ec); level = level.parent_path()) {
    missing.insert(missing.begin(), level.string());
  }
#endif
  boost::filesystem::create_directories(folder, ec);
  if (ec) {
    error = "could not create " + folder + ": " + utf8::utf8_from_native(ec.message());
    return false;
  }
#ifdef WIN32
  static_cast<void>(owner_reference);
  if (lock_down) restrict_folder(folder, report);
#else
  static_cast<void>(lock_down);
  if (owner_reference.empty()) return true;
  for (const std::string &level : missing) {
    std::string handoff;
    if (socket_helpers::adopt_file_owner(level, owner_reference, handoff) == socket_helpers::owner_handoff::failed) {
      report(handoff + ". The service may not be able to use its store; fix it with: " + socket_helpers::chown_repair_hint(level, owner_reference, false));
    }
  }
#endif
  return true;
}

bool create_private(const std::string &file, bool &created, std::string &error) {
  created = false;
#ifdef WIN32
  static_cast<void>(file);
  static_cast<void>(error);
  return true;
#else
  const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, S_IRUSR | S_IWUSR);
  if (fd < 0) {
    if (errno == EEXIST) return true;
    error = "could not create " + file + ": " + std::strerror(errno);
    return false;
  }
  ::close(fd);
  created = true;
  return true;
#endif
}

void make_private(const std::string &file, const reporter &report) {
#ifdef WIN32
  static_cast<void>(file);
  static_cast<void>(report);
#else
  const mode_t others = S_IRWXG | S_IRWXO;
  // By name first, so nothing that is not a plain file is ever opened.
  struct stat st = {};
  if (::lstat(file.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || (st.st_mode & others) == 0) return;
  const uid_t me = ::geteuid();
  if (me != 0 && st.st_uid != me) return;
  const int fd = ::open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    report("could not take other accounts' access off " + file + ": " + std::strerror(errno));
    return;
  }
  // Again on the file itself: it is in a directory the service account can
  // write, and root must not be led to change something else.
  if (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 1 && (me == 0 || st.st_uid == me) && (st.st_mode & others) != 0) {
    if (::fchmod(fd, S_IRUSR | S_IWUSR) != 0) report("could not take other accounts' access off " + file + ": " + std::strerror(errno));
  }
  ::close(fd);
#endif
}

bool is_service_process() {
#ifdef WIN32
  return service_account::caller_is_service(service_account::resolve());
#else
  return true;
#endif
}

std::string access_hint() {
#ifdef WIN32
  return " (the store is for SYSTEM and administrators: use an elevated prompt)";
#else
  return " (the store is for the service's account: run this as that account, or as root)";
#endif
}

}  // namespace storage_files
}  // namespace core
}  // namespace nsclient
