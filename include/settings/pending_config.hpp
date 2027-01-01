// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// A configuration the agent may read but not write.
//
// The packages install nsclient.ini root-owned and readable by the service
// account through its group: the file holds credentials, and an agent that
// cannot rewrite its own configuration cannot be made to by whoever reaches
// one of its listeners. The price is that "save" in the web UI has nowhere to
// go. What this header has for that:
//
//   probe_writable()      asks, without writing, whether a save can work
//   write_private_file()  writes a file only this account can read
//
// Core-free on purpose, so the unit tests reach all of it.

#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <str/utf8.hpp>
#include <string>

#ifndef WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace settings {
namespace pending {

// The file beside nsclient.ini that records that the service account may
// write it (`nscp settings --service-writable on`). The packages' post-install
// scripts name it too: they set the file's mode on every upgrade, and this is
// how they know which one.
inline const char *service_writable_marker() { return ".service-writable"; }

// A UTF-8 file name as the path the filesystem calls want: a narrow string is
// read as the ANSI code page on Windows.
inline boost::filesystem::path fs_path(const std::string &file) {
#ifdef WIN32
  return boost::filesystem::path(utf8::cvt<std::wstring>(file));
#else
  return boost::filesystem::path(file);
#endif
}

struct probe_result {
  bool writable = true;
  std::string reason;
};

#ifndef WIN32
inline std::string errno_text(const int error) { return std::string(std::strerror(error)) + " (errno=" + std::to_string(error) + ")"; }
#endif

//////////////////////////////////////////////////////////////////////////
/// Whether `file` can be written by this process, found out without
/// touching it. Asked of the kernel rather than read off the mode bits, so
/// an ACL and a read-only mount answer too - and asked rather than tried,
/// because this runs every time a client polls the settings status: opening
/// the file for writing would be reported to whatever watches or audits
/// /etc as a write to the configuration, every few seconds. A file that is
/// not there yet is writable when its directory is.
///
/// On Windows the answer is always yes. The account the service runs as owns
/// its configuration there, and a file somebody marked read-only fails the
/// save with the error it always did, which names the file.
inline probe_result probe_writable(const std::string &file) {
  probe_result result;
#ifdef WIN32
  (void)file;
#else
  // AT_EACCESS: as the account a save would run as, not the one that
  // started the process.
  if (::faccessat(AT_FDCWD, file.c_str(), W_OK, AT_EACCESS) == 0) return result;
  int error = errno;
  if (error == ENOENT) {
    std::string dir = boost::filesystem::path(file).parent_path().string();
    if (dir.empty()) dir = ".";
    if (::faccessat(AT_FDCWD, dir.c_str(), W_OK | X_OK, AT_EACCESS) == 0) return result;
    error = errno;
  }
  result.writable = false;
  result.reason = errno_text(error);
#endif
  return result;
}

//////////////////////////////////////////////////////////////////////////
/// Write `content` to `file`, readable by this account only, replacing
/// whatever is there. The file is made anew rather than opened, so a name
/// that was turned into a link to something else is replaced, not followed.
///
/// Written under another name and renamed into place, so `file` is the old
/// content or all of the new and never the first half of it.
///
/// @return an empty string, or what went wrong
inline std::string write_private_file(const std::string &file, const std::string &content) {
  const std::string partial = file + ".partial";
#ifdef WIN32
  // The folder's DACL is the boundary on Windows (SYSTEM and administrators).
  {
    std::ofstream out(utf8::cvt<std::wstring>(partial).c_str(), std::ios::binary | std::ios::trunc);
    if (!out) return "cannot create the file";
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
    if (!out) {
      boost::system::error_code ignored;
      boost::filesystem::remove(fs_path(partial), ignored);
      return "cannot write the file";
    }
  }
  boost::system::error_code ec;
  boost::filesystem::rename(fs_path(partial), fs_path(file), ec);
  if (ec) {
    const std::string error = utf8::utf8_from_native(ec.message());
    boost::filesystem::remove(fs_path(partial), ec);
    return error;
  }
  return "";
#else
  if (::unlink(partial.c_str()) != 0 && errno != ENOENT) return errno_text(errno);
  const int fd = ::open(partial.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) return errno_text(errno);
  const auto fail = [&](const int error) {
    ::close(fd);
    ::unlink(partial.c_str());
    return errno_text(error);
  };
  std::size_t done = 0;
  while (done < content.size()) {
    const ssize_t n = ::write(fd, content.data() + done, content.size() - done);
    if (n < 0) {
      if (errno == EINTR) continue;
      return fail(errno);
    }
    done += static_cast<std::size_t>(n);
  }
  if (::fsync(fd) != 0) return fail(errno);
  if (::close(fd) != 0) {
    const int error = errno;
    ::unlink(partial.c_str());
    return errno_text(error);
  }
  // Replaces whatever has the name, a link included, without following it.
  if (::rename(partial.c_str(), file.c_str()) != 0) {
    const int error = errno;
    ::unlink(partial.c_str());
    return errno_text(error);
  }
  return "";
#endif
}

}  // namespace pending
}  // namespace settings
