// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// A configuration the agent may read but not write.
//
// The packages install nsclient.ini root-owned and readable by the service
// account through its group: the file holds credentials, and an agent that
// cannot rewrite its own configuration cannot be made to by whoever reaches
// one of its listeners. The price is that "save" in the web UI has nowhere to
// go. Three things in this header are what the agent does about it:
//
//   probe_writable()      asks, without writing, whether a save can work
//   write_private_file()  stages the configuration where the agent can write
//   apply()               installs a staged configuration - run by somebody
//                         who may write the real file
//                         (`nscp settings --apply-pending`)
//
// Core-free on purpose, so the unit tests reach all of it.

#include <simpleini/simpleini.h>

#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <list>
#include <set>
#include <sstream>
#include <str/utf8.hpp>
#include <string>
#include <utility>

#ifdef WIN32
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace settings {
namespace pending {

// Where a store that cannot be saved is staged, as a path expression.
// ${storage-path} is the service account's own folder on every platform.
inline const char *default_location() { return "${storage-path}/nsclient.ini.pending"; }

// The file beside nsclient.ini that records that the service account may
// write it (`nscp settings --service-writable on`). The packages' post-install
// scripts name it too: they set the file's mode on every upgrade, and this is
// how they know which one.
inline const char *service_writable_marker() { return ".service-writable"; }

// Larger than any configuration, small enough that a file somebody swapped in
// cannot make `nscp settings --apply-pending` read a disk image into memory.
constexpr std::size_t max_size = 16 * 1024 * 1024;

// A UTF-8 file name as the path the filesystem calls want: a narrow string is
// read as the ANSI code page on Windows.
inline boost::filesystem::path fs_path(const std::string &file) {
#ifdef WIN32
  return boost::filesystem::path(utf8::cvt<std::wstring>(file));
#else
  return boost::filesystem::path(file);
#endif
}

// What a staged configuration was built on: a fingerprint of nsclient.ini as
// it was then, kept in the staged file's first line. Installing the staged
// file replaces the whole configuration, so it has to be the same file still
// - and a modification time does not say: a deploy that carries the source's
// time, `cp -p`, an edit in the same second all leave it looking untouched.
//
// FNV-1a, 64 bits: this tells a changed file from an unchanged one, it is not
// a defence. Whoever can write the staged file decides the configuration
// anyway.
inline std::string fingerprint(const std::string &content) {
  unsigned long long hash = 14695981039346656037ull;
  for (const char c : content) {
    hash ^= static_cast<unsigned char>(c);
    hash *= 1099511628211ull;
  }
  char text[17];
  std::snprintf(text, sizeof(text), "%016llx", hash);
  return text;
}
inline const char *built_on_prefix() { return "; nscp-staged-from "; }
inline const char *utf8_signature() { return "\xEF\xBB\xBF"; }

// The staged file for `configuration`, built on a file with `built_on`'s
// fingerprint: the line that says so goes first, after the signature.
inline std::string with_built_on(std::string configuration, const std::string &built_on) {
  if (configuration.compare(0, 3, utf8_signature()) == 0) configuration.erase(0, 3);
  return std::string(utf8_signature()) + built_on_prefix() + built_on + "\n" + configuration;
}
// Take that line off again. `built_on` is empty when there is none - a
// staged file from before there was one.
inline std::string without_built_on(const std::string &staged, std::string &built_on) {
  built_on.clear();
  const std::size_t start = staged.compare(0, 3, utf8_signature()) == 0 ? 3 : 0;
  const std::string prefix = built_on_prefix();
  if (staged.compare(start, prefix.size(), prefix) != 0) return staged;
  std::size_t end = staged.find('\n', start);
  if (end == std::string::npos) end = staged.size();
  built_on = staged.substr(start + prefix.size(), end - start - prefix.size());
  while (!built_on.empty() && (built_on.back() == '\r' || built_on.back() == ' ')) built_on.pop_back();
  return staged.substr(0, start) + (end < staged.size() ? staged.substr(end + 1) : std::string());
}

// A name from a file somebody else wrote, made safe to print: a control
// character or an escape sequence in a key name could otherwise rewrite the
// very listing an administrator is asked to review. UTF-8 passes, apart from
// the C1 controls, which some terminals act on as well.
inline std::string printable(const std::string &text) {
  static const char *digits = "0123456789abcdef";
  std::string out;
  const auto escape = [&](const unsigned char c) {
    out += "\\x";
    out += digits[c >> 4];
    out += digits[c & 15];
  };
  for (std::size_t i = 0; i < text.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c < 0x20 || c == 0x7f) {
      escape(c);
    } else if (c == 0xc2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) >= 0x80 && static_cast<unsigned char>(text[i + 1]) <= 0x9f) {
      escape(c);
      escape(static_cast<unsigned char>(text[++i]));
    } else {
      out += text[i];
    }
  }
  return out;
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
/// its configuration there, so nothing is staged on Windows: a file somebody
/// marked read-only fails the save with the error it always did, which names
/// the file - where a staged copy could not be installed over it anyway.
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
/// whatever is there. The file is made anew rather than opened: a name the
/// service account can write is a name it - or whoever runs code as it - can
/// have turned into a link to something else, and the staged configuration
/// holds the same credentials nsclient.ini does.
///
///
/// Written under another name and renamed into place, so `file` is the old
/// content or all of the new and never the first half of it: a staged
/// configuration that was cut short still parses, and would be installed.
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

//////////////////////////////////////////////////////////////////////////
/// Read a staged configuration. Not through a link, and nothing but a
/// regular file: this is read by root and written by the service account.
///
/// @return an empty string, or what went wrong
inline std::string read_staged_file(const std::string &file, std::string &content) {
#ifdef WIN32
  std::ifstream in(utf8::cvt<std::wstring>(file).c_str(), std::ios::binary);
  if (!in) return "cannot open the file";
  std::ostringstream buffer;
  buffer << in.rdbuf();
  content = buffer.str();
  if (content.size() > max_size) return "the file is larger than any configuration";
  return "";
#else
  const int fd = ::open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return errno == ELOOP ? "it is a symbolic link" : errno_text(errno);
  struct stat info {};
  if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
    ::close(fd);
    return "it is not a regular file";
  }
  // A second name for a file somewhere else: where hard links to files of
  // others are allowed (macOS, Linux without fs.protected_hardlinks) the
  // service account could stage a file only root may read, and have its
  // content installed where the service's group reads it.
  if (info.st_nlink != 1) {
    ::close(fd);
    return "it has more than one name (a hard link)";
  }
  // For the same reason it has to be the file of whoever owns the folder it
  // is in - the service account, which is the only one meant to stage.
  {
    std::string dir = boost::filesystem::path(file).parent_path().string();
    if (dir.empty()) dir = ".";
    struct stat folder {};
    if (::stat(dir.c_str(), &folder) != 0 || folder.st_uid != info.st_uid) {
      ::close(fd);
      return "it does not belong to the owner of the folder it is in";
    }
  }
  if (static_cast<std::size_t>(info.st_size) > max_size) {
    ::close(fd);
    return "the file is larger than any configuration";
  }
  content.clear();
  char chunk[65536];
  for (;;) {
    const ssize_t n = ::read(fd, chunk, sizeof(chunk));
    if (n < 0) {
      if (errno == EINTR) continue;
      const std::string error = errno_text(errno);
      ::close(fd);
      return error;
    }
    if (n == 0) break;
    content.append(chunk, static_cast<std::size_t>(n));
    if (content.size() > max_size) {
      ::close(fd);
      return "the file is larger than any configuration";
    }
  }
  ::close(fd);
  return "";
#endif
}

struct key_change {
  enum class kind { added, removed, modified };
  kind what;
  std::string path;
  std::string key;
};

//////////////////////////////////////////////////////////////////////////
/// Which keys differ between two INI documents. Names only: the point is to
/// let whoever installs a staged configuration see what it changes, and the
/// values are the credentials this whole arrangement keeps off the screen.
///
/// @return false when either document does not parse
inline bool changed_keys(const std::string &before, const std::string &after, std::list<key_change> &out) {
  CSimpleIni a(false, false, false), b(false, false, false);
  a.SetUnicode();
  b.SetUnicode();
  if (a.LoadData(before) < 0 || b.LoadData(after) < 0) return false;

  typedef std::pair<std::wstring, std::wstring> name;
  const auto collect = [](const CSimpleIni &ini, std::set<name> &names) {
    CSimpleIni::TNamesDepend sections;
    ini.GetAllSections(sections);
    for (const CSimpleIni::Entry &section : sections) {
      CSimpleIni::TNamesDepend keys;
      ini.GetAllKeys(section.pItem, keys);
      for (const CSimpleIni::Entry &key : keys) names.insert(name(section.pItem, key.pItem));
    }
  };
  std::set<name> names;
  collect(a, names);
  collect(b, names);
  for (const name &n : names) {
    const wchar_t *old_value = a.GetValue(n.first.c_str(), n.second.c_str(), nullptr);
    const wchar_t *new_value = b.GetValue(n.first.c_str(), n.second.c_str(), nullptr);
    key_change change;
    change.path = utf8::cvt<std::string>(n.first);
    change.key = utf8::cvt<std::string>(n.second);
    if (old_value == nullptr && new_value != nullptr) {
      change.what = key_change::kind::added;
    } else if (old_value != nullptr && new_value == nullptr) {
      change.what = key_change::kind::removed;
    } else if (old_value != nullptr && new_value != nullptr && std::wstring(old_value) != new_value) {
      change.what = key_change::kind::modified;
    } else {
      continue;
    }
    out.push_back(change);
  }
  return true;
}

struct apply_result {
  bool ok = false;
  // Why not, or - with ok - nothing.
  std::string error;
  std::list<key_change> changes;
};

//////////////////////////////////////////////////////////////////////////
/// Install the configuration staged at `staged` as `target`.
///
/// The new file takes the owner, group and mode of the one it replaces, so
/// applying a change does not also change who may read the credentials; it
/// is written beside the target and renamed over it, so a reader sees the old
/// file or the new one and never half of either. The staged file is removed
/// once it has been installed.
///
/// Refused, unless `force`, when the target was changed after the
/// configuration was staged: the staged file is a whole configuration and
/// would silently undo an edit made by hand in between.
///
/// `dry_run` stops after working out what would change.
inline apply_result apply(const std::string &staged, const std::string &target_name, const bool force, const bool dry_run) {
  // A configuration that is a link - to a file configuration management
  // keeps elsewhere, or on a shared volume - is installed where the link
  // points. Renaming over the name would leave a regular file in its place
  // and the file everybody else reads unchanged.
  std::string target = target_name;
  {
    boost::system::error_code link_ec;
    if (boost::filesystem::is_symlink(fs_path(target_name), link_ec)) {
      const boost::filesystem::path real = boost::filesystem::canonical(fs_path(target_name), link_ec);
      if (link_ec) {
        apply_result broken;
        broken.error = target_name + " is a link that cannot be followed: " + utf8::utf8_from_native(link_ec.message());
        return broken;
      }
      target = real.string();
    }
  }
  apply_result result;
  std::string content;
  const std::string read_error = read_staged_file(staged, content);
  if (!read_error.empty()) {
    result.error = "Cannot read the staged configuration " + staged + ": " + read_error;
    return result;
  }
  std::string built_on;
  content = without_built_on(content, built_on);

  std::string current;
  boost::system::error_code ec;
  const boost::filesystem::path target_path = fs_path(target);
  const bool target_exists = boost::filesystem::is_regular_file(target_path, ec);
  if (target_exists) {
    std::ifstream in(target_path.c_str(), std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    if (!in) {
      result.error = "Cannot read " + target;
      return result;
    }
    current = buffer.str();
  }
  if (!changed_keys(current, content, result.changes)) {
    result.error = "The staged configuration " + staged + " is not a valid INI file; nothing was changed";
    return result;
  }

  if (!force) {
    bool changed = false;
    if (!built_on.empty()) {
      changed = built_on != fingerprint(current);
    } else if (target_exists) {
      // A staged file that does not say what it was built on: the times are
      // all there is to go by.
      const std::time_t target_time = boost::filesystem::last_write_time(target_path, ec);
      const std::time_t staged_time = ec ? 0 : boost::filesystem::last_write_time(fs_path(staged), ec);
      changed = !ec && target_time > staged_time;
    }
    if (changed) {
      result.error = target + " was changed after the configuration was staged, and applying it would undo that change. Save again from the web UI to stage "
                              "a fresh one, or repeat this with --force to overwrite.";
      return result;
    }
  }
  if (dry_run) {
    result.ok = true;
    return result;
  }

  const std::string temporary = target + ".new";
#ifdef WIN32
  const std::string write_error = write_private_file(temporary, content);
  if (!write_error.empty()) {
    result.error = "Cannot write " + temporary + ": " + write_error;
    return result;
  }
#else
  if (::unlink(temporary.c_str()) != 0 && errno != ENOENT) {
    result.error = "Cannot replace " + temporary + ": " + errno_text(errno);
    return result;
  }
  const int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) {
    result.error = "Cannot create " + temporary + ": " + errno_text(errno);
    return result;
  }
  const auto fail = [&](const std::string &what) {
    result.error = what + ": " + errno_text(errno);
    ::close(fd);
    ::unlink(temporary.c_str());
    return result;
  };
  struct stat previous {};
  if (target_exists && ::stat(target.c_str(), &previous) == 0) {
    // Owner first: a chown clears nothing we set afterwards. A caller that
    // may not chown (not root) keeps its own ownership, which is the best
    // that can be done - and the mode below still holds.
    if (::fchown(fd, previous.st_uid, previous.st_gid) != 0 && errno != EPERM) return fail("Cannot set the owner of " + temporary);
    if (::fchmod(fd, previous.st_mode & 07777) != 0) return fail("Cannot set the mode of " + temporary);
  } else {
    // No file to take them from: the group of the folder, which the packages
    // give to the service account, and the mode they install the file with.
    // Left root-only, the agent could not read its own configuration.
    std::string dir = boost::filesystem::path(target).parent_path().string();
    if (dir.empty()) dir = ".";
    struct stat folder {};
    if (::stat(dir.c_str(), &folder) == 0) {
      if (::fchown(fd, static_cast<uid_t>(-1), folder.st_gid) != 0 && errno != EPERM) return fail("Cannot set the group of " + temporary);
      if (::fchmod(fd, 0640) != 0) return fail("Cannot set the mode of " + temporary);
    }
  }
  std::size_t done = 0;
  while (done < content.size()) {
    const ssize_t n = ::write(fd, content.data() + done, content.size() - done);
    if (n < 0) {
      if (errno == EINTR) continue;
      return fail("Cannot write " + temporary);
    }
    done += static_cast<std::size_t>(n);
  }
  if (::fsync(fd) != 0) return fail("Cannot write " + temporary);
  if (::close(fd) != 0) {
    result.error = "Cannot write " + temporary + ": " + errno_text(errno);
    ::unlink(temporary.c_str());
    return result;
  }
#endif
  boost::filesystem::rename(fs_path(temporary), target_path, ec);
  if (ec) {
    result.error = "Cannot replace " + target + ": " + utf8::utf8_from_native(ec.message());
    boost::filesystem::remove(fs_path(temporary), ec);
    return result;
  }
#ifndef WIN32
  // The rename is in the folder, so that is what has to reach the disk for
  // the new configuration to survive a power cut. Best effort.
  {
    std::string dir = boost::filesystem::path(target).parent_path().string();
    if (dir.empty()) dir = ".";
    const int dir_fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir_fd >= 0) {
      ::fsync(dir_fd);
      ::close(dir_fd);
    }
  }
#endif
  boost::filesystem::remove(fs_path(staged), ec);
  result.ok = true;
  return result;
}

}  // namespace pending
}  // namespace settings
