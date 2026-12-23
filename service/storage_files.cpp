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

#include "storage_files.hpp"

#include <boost/filesystem.hpp>
#include <list>
#include <str/utf8.hpp>
#include <win/acl.hpp>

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
}  // namespace
#endif

bool create_folder(const std::string &folder, const bool lock_down, std::string &error, const reporter &report) {
  if (folder.empty()) return true;
  boost::system::error_code ec;
  if (boost::filesystem::is_directory(folder, ec)) return true;
  boost::filesystem::create_directories(folder, ec);
  if (ec) {
    error = "could not create " + folder + ": " + utf8::utf8_from_native(ec.message());
    return false;
  }
#ifdef WIN32
  if (!lock_down) return true;
  // SYSTEM and Administrators are the only ones left with access, so only a
  // process that is one of them may do it: a service with an account of its
  // own would shut itself out of the folder it has just made.
  if (!token_has(WinBuiltinAdministratorsSid)) {
    report(folder + " was created by an account that is not an administrator, so it has the permissions of the folder it is in. Where that one can be read by "
                    "every user, so can what the agent stores: restrict it to SYSTEM, Administrators and the service's account");
    return true;
  }
  std::list<std::string> errors;
  if (!windows_acl::protect_directory(folder, errors)) {
    for (const std::string &e : errors) report("acl: " + e);
    report("could not restrict " + folder + " to SYSTEM and Administrators: what the agent stores can be read by every user who can read the folder it is in");
  }
#else
  static_cast<void>(lock_down);
  static_cast<void>(report);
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
  return token_has(WinLocalSystemSid) || token_has(WinServiceSid);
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
