// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Unix implementation of check_file_security: owner, group, mode bits and
// metadata of a path via stat(2), names via getpwuid_r/getgrgid_r, and the
// program behind a systemd unit. The POSIX ACL comes from read_acl(), which is
// the one piece that differs per kernel (check_file_security_linux.cpp).

#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>

#include <boost/algorithm/string.hpp>
#include <boost/filesystem.hpp>

#include "check_file_security_unix.hpp"

namespace file_security_posix {

using file_security_filter::ace;

bool parse_acl(const std::vector<unsigned char> &blob, std::vector<acl_entry> &entries) {
  entries.clear();
  if (blob.empty()) return true;
  // A 4 byte little-endian version (2) followed by 8 byte entries:
  // u16 tag, u16 permissions, u32 id.
  if (blob.size() < 4 || (blob.size() - 4) % 8 != 0) return false;
  const auto u16 = [&blob](const std::size_t at) { return static_cast<unsigned>(blob[at]) | (static_cast<unsigned>(blob[at + 1]) << 8); };
  const auto u32 = [&blob](const std::size_t at) {
    return static_cast<unsigned long>(blob[at]) | (static_cast<unsigned long>(blob[at + 1]) << 8) | (static_cast<unsigned long>(blob[at + 2]) << 16) |
           (static_cast<unsigned long>(blob[at + 3]) << 24);
  };
  if (u32(0) != 2) return false;
  for (std::size_t at = 4; at < blob.size(); at += 8) entries.emplace_back(u16(at), u16(at + 2) & 7u, u32(at + 4));
  return true;
}

std::string mode_string(const unsigned long mode) {
  char buffer[8];
  std::snprintf(buffer, sizeof(buffer), "%04lo", mode & 07777ul);
  return buffer;
}

std::string rights_string(const unsigned perm) {
  std::string rights = "---";
  if ((perm & 4u) != 0) rights[0] = 'r';
  if ((perm & 2u) != 0) rights[1] = 'w';
  if ((perm & 1u) != 0) rights[2] = 'x';
  return rights;
}

namespace {

unsigned long rights_mask(const unsigned perm) {
  unsigned long mask = 0;
  if ((perm & 4u) != 0) mask |= file_security_filter::mask_read_data;
  if ((perm & 2u) != 0) mask |= file_security_filter::mask_write_data | file_security_filter::mask_append;
  if ((perm & 1u) != 0) mask |= file_security_filter::mask_execute;
  return mask;
}

std::string name_or_id(const name_lookup &lookup, const unsigned long id) {
  const std::string name = lookup ? lookup(id) : std::string();
  return name.empty() ? std::to_string(id) : name;
}

// `prefix` is "" for the access ACL and "default:" for a directory's default
// ACL. uid 0 and gid 0 are the system itself, the Unix counterpart of the
// SYSTEM/Administrators entries the Windows side never questions.
ace user_entry(const std::string &prefix, const unsigned long uid, const unsigned perm, const name_lookup &user_name) {
  ace entry(prefix + "user:" + name_or_id(user_name, uid), "uid:" + std::to_string(uid), rights_mask(perm), true);
  entry.rights = rights_string(perm);
  entry.trusted = uid == 0;
  return entry;
}
ace group_entry(const std::string &prefix, const unsigned long gid, const unsigned perm, const name_lookup &group_name) {
  ace entry(prefix + "group:" + name_or_id(group_name, gid), "gid:" + std::to_string(gid), rights_mask(perm), true);
  entry.rights = rights_string(perm);
  entry.trusted = gid == 0;
  return entry;
}
ace other_entry(const std::string &prefix, const unsigned perm) {
  ace entry(prefix + "other", "", rights_mask(perm), true);
  entry.rights = rights_string(perm);
  entry.world = true;
  return entry;
}

unsigned acl_mask(const std::vector<acl_entry> &acl) {
  for (const acl_entry &entry : acl) {
    if (entry.tag == tag_mask) return entry.perm;
  }
  return 7u;
}

}  // namespace

bool build_entries(const identity &id, const std::vector<acl_entry> &access, const std::vector<acl_entry> &defaults, const name_lookup &user_name,
                   const name_lookup &group_name, std::vector<ace> &out) {
  const unsigned owner_perm = static_cast<unsigned>((id.mode >> 6) & 7ul);
  unsigned group_perm = static_cast<unsigned>((id.mode >> 3) & 7ul);
  const unsigned other_perm = static_cast<unsigned>(id.mode & 7ul);

  bool extended = false;
  for (const acl_entry &entry : access) {
    if (entry.tag == tag_user || entry.tag == tag_group || entry.tag == tag_mask) extended = true;
  }
  const unsigned mask = acl_mask(access);
  if (extended) {
    // With an ACL the group mode bits hold the mask, not the owning group's
    // permissions: those are the ACL's own group entry, capped by the mask.
    for (const acl_entry &entry : access) {
      if (entry.tag == tag_group_obj) group_perm = entry.perm & mask;
    }
  }

  ace owner = user_entry("", id.uid, owner_perm, user_name);
  owner.owner = true;
  out.push_back(owner);
  if (extended) {
    for (const acl_entry &entry : access) {
      if (entry.tag != tag_user) continue;
      ace named = user_entry("", entry.id, entry.perm & mask, user_name);
      // The kernel stops at the owner class for the file's owner and never
      // reaches a named entry for the same uid: shown as it is stored, but it
      // grants nothing, so it must not make the owner a writer.
      if (entry.id == id.uid) named.mask = 0;
      out.push_back(named);
    }
  }
  out.push_back(group_entry("", id.gid, group_perm, group_name));
  if (extended) {
    for (const acl_entry &entry : access) {
      if (entry.tag == tag_group) out.push_back(group_entry("", entry.id, entry.perm & mask, group_name));
    }
  }
  out.push_back(other_entry("", other_perm));

  if (id.is_dir && !defaults.empty()) {
    // A default ACL grants nothing on the directory itself; it is what every
    // file created inside starts out with - the counterpart of an inherit-only
    // entry on a Windows folder, which is kept for the same reason. Its owner
    // and owning-group entries describe whoever creates the file (CREATOR
    // OWNER), so only the named entries and "other" say who else gets in.
    extended = true;
    const unsigned default_mask = acl_mask(defaults);
    for (const acl_entry &entry : defaults) {
      if (entry.tag == tag_user) out.push_back(user_entry("default:", entry.id, entry.perm & default_mask, user_name));
    }
    for (const acl_entry &entry : defaults) {
      if (entry.tag == tag_group) out.push_back(group_entry("default:", entry.id, entry.perm & default_mask, group_name));
    }
    for (const acl_entry &entry : defaults) {
      if (entry.tag == tag_other) out.push_back(other_entry("default:", entry.perm));
    }
  }
  return extended;
}

std::vector<std::string> split_exec_start(const std::string &value) {
  std::vector<std::string> commands;
  std::size_t start = 0, at = 0;
  const auto cut = [&](std::size_t end) {
    const std::string command = boost::trim_copy(value.substr(start, end - start));
    if (!command.empty()) commands.push_back(command);
  };
  while (at < value.size()) {
    while (at < value.size() && (value[at] == ' ' || value[at] == '\t')) ++at;
    const std::size_t word = at;
    char quote = 0;
    for (; at < value.size(); ++at) {
      const char c = value[at];
      if (quote != 0) {
        if (c == '\\' && at + 1 < value.size())
          ++at;
        else if (c == quote)
          quote = 0;
      } else if (c == '"' || c == '\'') {
        quote = c;
      } else if (c == ' ' || c == '\t') {
        break;
      }
    }
    // Only a semicolon which is a word of its own separates; `a;b`, `\;` and
    // a quoted one are arguments.
    if (at - word == 1 && value[word] == ';') {
      cut(word);
      start = at;
    }
  }
  cut(value.size());
  return commands;
}

std::string exec_start_program(const std::string &value) {
  std::size_t at = 0;
  while (at < value.size() && (value[at] == ' ' || value[at] == '\t')) ++at;
  // systemd's executable prefixes; any combination may precede the path.
  while (at < value.size() && std::strchr("@-:+!|", value[at]) != nullptr) ++at;
  if (at >= value.size()) return {};
  if (value[at] == '"' || value[at] == '\'') {
    const char quote = value[at];
    const std::size_t end = value.find(quote, at + 1);
    return end == std::string::npos ? value.substr(at + 1) : value.substr(at + 1, end - at - 1);
  }
  const std::size_t end = value.find_first_of(" \t", at);
  return end == std::string::npos ? value.substr(at) : value.substr(at, end - at);
}

std::string resolve_program(const std::string &program, const std::vector<std::string> &search, std::string &error) {
  if (program.find('%') != std::string::npos || program.find('$') != std::string::npos) {
    error = "program '" + program + "' holds a specifier or variable only systemd can expand";
    return {};
  }
  if (!program.empty() && program[0] == '/') return program;
  if (program.find('/') == std::string::npos) {
    for (const std::string &dir : search) {
      boost::system::error_code ec;
      const std::string candidate = dir + "/" + program;
      if (boost::filesystem::is_regular_file(candidate, ec) && !ec) return candidate;
    }
    error = "program '" + program + "' is not on systemd's search path";
    return {};
  }
  error = "program '" + program + "' is not an absolute path";
  return {};
}

namespace {

// Fold the ExecStart= assignments of one unit file (or drop-in) into `commands`.
// An empty assignment clears what came before, which is how a drop-in replaces
// the command of the unit it extends.
void read_exec_start(const std::string &file, std::vector<std::string> &commands) {
  std::ifstream in(file.c_str());
  std::string line, pending, section;
  while (std::getline(in, line)) {
    boost::trim_right_if(line, boost::is_any_of("\r"));
    if (!pending.empty()) {
      line = pending + " " + boost::trim_left_copy(line);
      pending.clear();
    }
    if (!line.empty() && line.back() == '\\') {
      pending = line.substr(0, line.size() - 1);
      continue;
    }
    boost::trim(line);
    if (line.empty() || line[0] == '#' || line[0] == ';') continue;
    if (line[0] == '[') {
      section = line;
      continue;
    }
    if (section != "[Service]") continue;
    const std::size_t equals = line.find('=');
    if (equals == std::string::npos || boost::trim_copy(line.substr(0, equals)) != "ExecStart") continue;
    const std::string value = boost::trim_copy(line.substr(equals + 1));
    if (value.empty()) {
      commands.clear();
    } else {
      // One assignment may hold several commands (`a ; b`).
      for (const std::string &command : split_exec_start(value)) commands.push_back(command);
    }
  }
}

// What one directory of the search path holds under a unit's name.
enum class unit_state { absent, usable, masked };
unit_state probe_unit(const std::string &path) {
  boost::system::error_code ec;
  const boost::filesystem::file_status link = boost::filesystem::symlink_status(path, ec);
  if (ec || !boost::filesystem::exists(link)) return unit_state::absent;
  // `systemctl mask` leaves a link to /dev/null, and systemd reads an empty
  // file the same way. Either one ends the search: the copy further down the
  // path is exactly what it is there to hide.
  if (boost::filesystem::is_symlink(link)) {
    const boost::filesystem::path target = boost::filesystem::canonical(path, ec);
    if (!ec && target == "/dev/null") return unit_state::masked;
  }
  if (!boost::filesystem::is_regular_file(path, ec) || ec) return unit_state::absent;
  const boost::uintmax_t size = boost::filesystem::file_size(path, ec);
  return !ec && size == 0 ? unit_state::masked : unit_state::usable;
}

// The unit types systemd knows. A name ending in none of them is a service
// whose own name has dots in it ("snap.lxd.daemon").
bool has_unit_suffix(const std::string &name) {
  static const char *suffixes[] = {".service", ".socket", ".device", ".mount", ".automount", ".swap", ".target", ".path", ".timer", ".slice", ".scope"};
  for (const char *suffix : suffixes) {
    if (boost::ends_with(name, suffix)) return true;
  }
  return false;
}

}  // namespace

std::vector<unit_command> unit_programs(const std::vector<std::string> &dirs, const std::vector<std::string> &search, const std::string &service,
                                        std::string &error) {
  // A unit name is a file name, never a path: do not let one walk out of the
  // unit directories.
  if (service.empty() || service.find('/') != std::string::npos || service == "." || service == "..") {
    error = "Service not found: " + service;
    return {};
  }
  std::string unit = service;
  if (!has_unit_suffix(unit)) unit += ".service";
  // An instance ("getty@tty1.service") is started from its template
  // ("getty@.service") unless it has a unit file of its own.
  std::vector<std::string> names = {unit};
  const std::size_t at = unit.find('@');
  const std::size_t dot = unit.rfind('.');
  if (at != std::string::npos && dot != std::string::npos && dot > at + 1) names.push_back(unit.substr(0, at + 1) + unit.substr(dot));

  std::string unit_file;
  for (const std::string &name : names) {
    for (const std::string &dir : dirs) {
      const unit_state state = probe_unit(dir + "/" + name);
      if (state == unit_state::absent) continue;
      if (state == unit_state::masked) {
        error = "Service " + service + " is masked";
        return {};
      }
      unit_file = dir + "/" + name;
      break;
    }
    if (!unit_file.empty()) break;
  }
  if (unit_file.empty()) {
    error = "Service not found: " + service;
    return {};
  }

  std::vector<std::string> commands;
  read_exec_start(unit_file, commands);
  // Drop-ins apply in file name order whichever directory they live in; when
  // two directories hold the same file name the earlier directory wins. The
  // template's drop-ins come before the instance's own.
  for (auto name = names.rbegin(); name != names.rend(); ++name) {
    std::map<std::string, std::string> drop_ins;
    for (const std::string &dir : dirs) {
      boost::system::error_code ec;
      boost::filesystem::directory_iterator it(dir + "/" + *name + ".d", ec);
      const boost::filesystem::directory_iterator end;
      while (!ec && it != end) {
        const std::string file = it->path().filename().string();
        if (boost::ends_with(file, ".conf")) drop_ins.insert(std::make_pair(file, it->path().string()));
        it.increment(ec);
      }
    }
    for (const auto &drop_in : drop_ins) read_exec_start(drop_in.second, commands);
  }

  if (commands.empty()) {
    error = "Service " + service + " has no ExecStart command";
    return {};
  }
  // Every command, not the first: a oneshot unit runs them all, and a writable
  // second program is as good a way in as a writable first one.
  std::vector<unit_command> programs;
  for (const std::string &command : commands) {
    unit_command entry;
    const std::string named = exec_start_program(command);
    if (named.empty()) {
      entry.error = "Could not determine the program of service " + service;
    } else {
      entry.program = resolve_program(named, search, entry.error);
      if (entry.program.empty()) entry.error = "Service " + service + ": " + entry.error;
    }
    bool seen = false;
    for (const unit_command &other : programs) {
      if (other.program == entry.program && other.error == entry.error) seen = true;
    }
    if (!seen) programs.push_back(entry);
  }
  return programs;
}

}  // namespace file_security_posix

namespace file_security_source {

using file_security_filter::ace;
using file_security_filter::filter_obj;

namespace {

std::string user_name(const unsigned long uid) {
  std::vector<char> buffer(1024);
  for (;;) {
    struct passwd entry;
    struct passwd *found = nullptr;
    const int rc = ::getpwuid_r(static_cast<uid_t>(uid), &entry, buffer.data(), buffer.size(), &found);
    if (rc == ERANGE && buffer.size() < 1024 * 1024) {
      buffer.resize(buffer.size() * 4);
      continue;
    }
    return rc == 0 && found != nullptr && found->pw_name != nullptr ? std::string(found->pw_name) : std::string();
  }
}

std::string group_name(const unsigned long gid) {
  std::vector<char> buffer(1024);
  for (;;) {
    struct group entry;
    struct group *found = nullptr;
    const int rc = ::getgrgid_r(static_cast<gid_t>(gid), &entry, buffer.data(), buffer.size(), &found);
    // A group's member list is part of the record, so this one does outgrow
    // the first buffer on real hosts.
    if (rc == ERANGE && buffer.size() < 1024 * 1024) {
      buffer.resize(buffer.size() * 4);
      continue;
    }
    return rc == 0 && found != nullptr && found->gr_name != nullptr ? std::string(found->gr_name) : std::string();
  }
}

}  // namespace

std::vector<service_target> service_binaries(const std::string &service) {
  // systemd's unit search path, highest precedence first.
  static const std::vector<std::string> dirs = {"/etc/systemd/system", "/run/systemd/system", "/usr/local/lib/systemd/system", "/usr/lib/systemd/system",
                                                "/lib/systemd/system"};
  // Where systemd looks for a program named without a path. Compiled into
  // systemd, and deliberately not the agent's $PATH.
  static const std::vector<std::string> search = {"/usr/local/sbin", "/usr/local/bin", "/usr/sbin", "/usr/bin", "/sbin", "/bin"};
  std::vector<service_target> targets;
  service_target failure;
  for (const file_security_posix::unit_command &command : file_security_posix::unit_programs(dirs, search, service, failure.error)) {
    service_target target;
    target.path = command.program;
    target.error = command.error;
    targets.push_back(target);
  }
  if (targets.empty()) {
    if (failure.error.empty()) failure.error = "Could not determine the program of service " + service;
    targets.push_back(failure);
  }
  return targets;
}

void inspect(filter_obj &obj, std::vector<ace> &aces) {
  // "deploy" and "Deploy" are two accounts here.
  obj.case_sensitive = true;
  // stat, not lstat: a path the caller names is judged by what it leads to.
  struct stat st;
  if (::stat(obj.path.c_str(), &st) != 0) {
    const int code = errno;
    obj.exists = 0;
    obj.readable = 0;
    // "Not there" is reported through exists/state; anything else (a parent
    // directory the agent may not search, a stale mount) is worth spelling out.
    if (code != ENOENT && code != ENOTDIR) obj.error = std::strerror(code);
    return;
  }
  obj.exists = 1;
  obj.readable = 1;
  obj.is_dir = S_ISDIR(st.st_mode) ? 1 : 0;

  obj.owner_sid = std::to_string(static_cast<unsigned long>(st.st_uid));
  obj.owner = user_name(st.st_uid);
  if (obj.owner.empty()) obj.owner = obj.owner_sid;
  obj.group_sid = std::to_string(static_cast<unsigned long>(st.st_gid));
  obj.group = group_name(st.st_gid);
  if (obj.group.empty()) obj.group = obj.group_sid;

  obj.mode = file_security_posix::mode_string(st.st_mode);
  obj.setuid = (st.st_mode & S_ISUID) != 0 ? 1 : 0;
  obj.setgid = (st.st_mode & S_ISGID) != 0 ? 1 : 0;
  obj.sticky = (st.st_mode & S_ISVTX) != 0 ? 1 : 0;
  obj.size = static_cast<long long>(st.st_size);
  obj.written = static_cast<long long>(st.st_mtime);
  obj.access = static_cast<long long>(st.st_atime);
  obj.creation = static_cast<long long>(st.st_ctime);

  // An ACL that cannot be read (or decoded) leaves the mode bits as the only
  // evidence, and those can understate who has access - so the path is
  // reported as unreadable rather than judged on half the picture.
  std::vector<file_security_posix::acl_entry> access, defaults;
  std::vector<unsigned char> blob;
  std::string error;
  if (!file_security_posix::read_acl(obj.path, false, blob, error)) {
    obj.readable = 0;
    obj.error = error;
  } else if (!file_security_posix::parse_acl(blob, access)) {
    obj.readable = 0;
    obj.error = "Failed to read the POSIX ACL: unknown format";
  }
  if (obj.is_dir != 0 && obj.readable != 0) {
    if (!file_security_posix::read_acl(obj.path, true, blob, error)) {
      obj.readable = 0;
      obj.error = error;
    } else if (!file_security_posix::parse_acl(blob, defaults)) {
      obj.readable = 0;
      obj.error = "Failed to read the POSIX ACL: unknown format";
    }
  }

  file_security_posix::identity id;
  id.uid = st.st_uid;
  id.gid = st.st_gid;
  id.mode = st.st_mode;
  id.is_dir = obj.is_dir != 0;
  obj.has_acl = file_security_posix::build_entries(id, access, defaults, user_name, group_name, aces) ? 1 : 0;
}

}  // namespace file_security_source
