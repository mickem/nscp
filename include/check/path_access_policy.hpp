// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/filesystem.hpp>
#include <boost/filesystem/detail/utf8_codecvt_facet.hpp>
#include <check/access_policy.hpp>
#include <files/safe_file.hpp>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// The path-shaped variant of check::access::policy, for arguments which name a
// file (`check_logfile file=`).
//
// A path cannot be matched as a plain string. `C:/logs/../../Windows/x.log`
// and a symlink planted inside an allowed directory both read as "under
// C:/logs" to a glob and are not, so every candidate is resolved with
// weakly_canonical first - which flattens `..` and follows symlinks, including
// Windows junctions - and the *resolved* path is what gets matched and what
// the check then opens. Matching one path and opening another is the bug this
// exists to prevent, so in a restricted mode the check reads the resolved path
// even when that spells the name differently than the caller did.
//
// The resolver alone is not enough for that, because it only follows links in
// the longest prefix which exists and appends the rest of the path lexically.
// So after resolving, the result is walked once more and refused if any of
// its elements is still a link (see resolve_physical for the full list of
// what is refused and why).
//
// Allow-list entries come in two shapes, distinguished by whether they contain
// a wildcard:
//
//   /var/log            a directory: everything beneath it, at any depth
//   /var/log/*.log      a glob: matched against the whole resolved path
//
// A bare entry which names an existing regular file is that one file. A bare
// entry which names nothing yet is treated as a directory: the volume may be
// mounted, or the application may create its log directory, after the
// service has started, and an entry which is silently demoted to an exact
// file name at load time would then refuse everything beneath it until the
// next reload. Treating it as a directory costs nothing - a directory entry
// covers the path itself too - and matches what the documentation promises.
//
// Separators are folded to `/` before anything is resolved, and only on the
// platforms where `\` actually separates. Folding afterwards is what let
// `/var/log/..\..\etc/passwd` through on Linux: the resolver saw one odd
// file name, said it was under `/var/log`, and the fold then turned it into a
// `..` the kernel walked after the match had already passed.
//
// In a path glob `*` and `?` do not cross a directory separator, so
// `/var/log/*.log` names the files in that directory and not those in
// `/var/log/private/`; `**` matches across separators for the cases where
// the whole subtree is meant (`/var/log/**.log`).

namespace check {
namespace access {

class path_policy {
 public:
  path_policy(std::string noun, std::string nouns, std::string settings_path)
      : base_(std::move(noun), std::move(nouns), std::move(settings_path),
// Path comparison follows the platform: case-insensitive where the
// filesystem is, case-sensitive where /var/log/App.log and
// /var/log/app.log are two different files and an allow list must not
// conflate them.
#ifdef WIN32
              false
#else
              true
#endif
        ) {
  }

  path_policy(const path_policy &other) : base_(other.base_) {
    std::lock_guard<std::mutex> lock(other.mutex_);
    entries_ = other.entries_;
    remote_any_ = other.remote_any_;
    remote_hosts_ = other.remote_hosts_;
  }
  path_policy &operator=(const path_policy &other) {
    if (this == &other) return *this;
    path_policy copy(other);
    base_ = copy.base_;
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.swap(copy.entries_);
    remote_any_ = copy.remote_any_;
    remote_hosts_.swap(copy.remote_hosts_);
    return *this;
  }

  // --- configuration -------------------------------------------------------

  void set_mode(const std::string &value) { base_.set_mode(value); }
  void add_predefined(const std::string &name, const std::string &value) { base_.add_predefined(name, value); }
  void clear_predefined() { base_.clear_predefined(); }

  // Built beside the live list and swapped in whole, for the same reason as
  // policy::set_allow_list.
  void set_allow_list(const std::string &value) {
    std::vector<entry> entries;
    std::vector<std::string> raw;
    boost::algorithm::split(raw, value, boost::algorithm::is_any_of(","));
    for (std::string &item : raw) {
      boost::algorithm::trim(item);
      if (item.empty()) continue;
      entries.push_back(make_entry(item));
    }
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.swap(entries);
  }

  // Which servers a caller may name in a UNC path (`\\server\share\x`), as a
  // comma separated list; `*` is any server, and `none` (or an empty list)
  // is no server at all.
  //
  // Opening a UNC path makes the agent log on to the server it names with its
  // own account (the machine account, for a service running as SYSTEM), so a
  // caller who may name any server can point that logon at a machine of their
  // choosing. This is the knob for that, and it is separate from the mode: it
  // holds in `any` and in `allowed` alike, because an allow list written as
  // a glob says nothing about servers. A predefined entry is the operator's
  // own and is not held against it.
  //
  // A name is matched exactly, ignoring case: `fs01`, `fs01.corp.example` and
  // its address are three entries, and a server spelled another way than the
  // list has it is refused rather than guessed at.
  void set_remote_hosts(const std::string &value) {
    std::vector<std::string> hosts;
    std::vector<std::string> raw;
    bool any = false;
    boost::algorithm::split(raw, value, boost::algorithm::is_any_of(","));
    for (std::string &item : raw) {
      boost::algorithm::trim(item);
      boost::algorithm::to_lower(item);
      if (item.empty() || item == "none") continue;
      if (item == "*") any = true;
      hosts.push_back(item);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    remote_any_ = any;
    remote_hosts_.swap(hosts);
  }

  // True when the list is anything but `*`.
  bool restricts_remote() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return !remote_any_;
  }

  // refuses_remote() for a path which may reach a server without saying so:
  // a drive letter mapped to a share is held against the list by the UNC name
  // it stands for, and refused when Windows will not say what that is.
  bool refuses_remote_target(const std::string &path, std::string &why) const {
    if (refuses_remote(path, why)) return true;
    if (!restricts_remote()) return false;
    std::string unc;
    if (!safe_file::network_drive(path, unc)) return false;
    if (unc.empty()) {
      why = "it is on a network drive whose server could not be determined, so it cannot be held against 'remote hosts'";
      return true;
    }
    return refuses_remote(unc, why);
  }

  // True, with the reason, when `token` is a UNC path on a server which is
  // not in `remote hosts`. Lexical and the same on every platform so it can
  // be tested anywhere; resolve() consults it on Windows only, where such a
  // path reaches the network.
  bool refuses_remote(const std::string &token, std::string &why) const {
    std::string host;
    if (!safe_file::unc_host(token, host)) return false;
    boost::algorithm::to_lower(host);
    std::lock_guard<std::mutex> lock(mutex_);
    if (remote_any_) return false;
    for (const std::string &allowed : remote_hosts_) {
      if (allowed == host) return false;
    }
    why = "the server '" + host + "' is not in 'remote hosts'";
    return true;
  }

  // Only the predefined entries are appended to by the settings callbacks;
  // the mode and the allow list are replaced by theirs, and clearing them
  // here would open the gate until notify() has run (see policy::reset).
  void reset() { base_.reset(); }

  // --- state ---------------------------------------------------------------

  mode get_mode() const { return base_.get_mode(); }
  bool is_restricted() const { return base_.is_restricted(); }
  std::string get_config_error() const { return base_.get_config_error(); }
  std::size_t allow_list_size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
  }

  // A name is UTF-8 from the wire to the open, and has to stay that through
  // the resolver. boost::filesystem reads and writes a narrow string in the
  // ANSI code page on Windows, so a path that went in as UTF-8 came back out
  // of weakly_canonical in ANSI - and the reader then had to guess, per
  // string, which of the two it had been handed. These two are the only way
  // a string becomes a path and back, so there is nothing left to guess. Text
  // that is not UTF-8 at all (a setting saved in the code page) is read the
  // old way rather than refused.
  static boost::filesystem::path to_path(const std::string &text) {
#ifdef WIN32
    try {
      return boost::filesystem::path(text, utf8_facet());
    } catch (const std::exception &) {
      return boost::filesystem::path(text);
    }
#else
    return boost::filesystem::path(text);
#endif
  }
  static std::string from_path(const boost::filesystem::path &path) {
#ifdef WIN32
    try {
      return path.string(utf8_facet());
    } catch (const std::exception &) {
      return path.string();
    }
#else
    return path.string();
#endif
  }
#ifdef WIN32
  static const boost::filesystem::detail::utf8_codecvt_facet &utf8_facet() {
    static const boost::filesystem::detail::utf8_codecvt_facet facet;
    return facet;
  }
#endif

  // Normalise a path the way resolve() does, so a caller can match a candidate
  // without going through the mode machinery (used by the tests).
  static std::string canonical(const std::string &path) {
    // Fold the separators *first*. weakly_canonical only flattens a `..` it
    // recognises as a path element, so on a platform where `\` separates, a
    // `..\` has to reach it already spelled `../` - and on a platform where
    // `\` does not separate, it must not be folded at all.
    const std::string input = to_separators(path);
    boost::system::error_code ec;
    const boost::filesystem::path resolved = boost::filesystem::weakly_canonical(to_path(input), ec);
    // weakly_canonical needs the filesystem to resolve symlinks; when it
    // cannot (a path on a volume which is gone, a permission error on a parent
    // directory) fall back to a purely lexical normalisation. That still
    // flattens `..`, so the traversal case stays closed; only symlink
    // resolution is lost, and an entry which is not reachable cannot be read
    // by the check either.
    const boost::filesystem::path out = ec ? to_path(input).lexically_normal() : resolved;
    return trim_trailing_separator(to_separators(from_path(out)));
  }

  // Resolve a caller-supplied token into the physical path the check would
  // open, or say why it cannot be. This is what stands between the token and
  // the allow list, so it is the place where every way of making the two
  // disagree has to be closed:
  //
  //   * A NUL byte. Every API the check goes on to call takes a C string, so
  //     the OS opens the part before the NUL while the match saw the whole
  //     token; `notes.txt\0.log` passes a `*.log` entry and opens notes.txt.
  //   * A relative path. The match would run against whatever the current
  //     directory happens to be and a degenerate entry such as `*` would
  //     accept it; only an absolute path names one thing.
  //   * A resolver error. weakly_canonical gives up on an over-long element
  //     (ENAMETOOLONG), a symlink loop, or a junction it cannot read, and a
  //     lexical fallback would then leave every link in the path for the
  //     kernel to follow after the match had passed. A path the resolver
  //     cannot stat is one the check cannot read either, so refusing costs
  //     nothing.
  //   * A `..` element left behind, for the same reason.
  //   * A symbolic link anywhere in the result. weakly_canonical resolves the
  //     longest *existing* prefix and appends the rest lexically, so in
  //     `logs/nonexist/../out/shadow` the `..` cancels `nonexist` and the
  //     `out` link is never looked at: the result reads as inside `logs` and
  //     opens wherever `out` points. Walking the result and refusing any
  //     element which is still a link is what makes "what was matched is
  //     what gets opened" true whatever the resolver did.
  //   * On Windows, an element ending in a space or a period. Win32 strips
  //     those before the file system sees the name, so `logs\.. ` is one odd
  //     name to the resolver and `logs\..` to the kernel.
  //   * On Windows, a name in the device namespace (`\\.\pipe\x`,
  //     `\\host\pipe\x`, `\\.\C:`, `CON`; see files/device_path.hpp).
  //     Refused before the resolver runs, not after: weakly_canonical opens
  //     what it resolves, and a pipe is connected to by being opened - so a
  //     gate that refused the pipe only once it had resolved it would
  //     already have told the pipe's server that the agent came calling.
  static bool resolve_physical(const std::string &token, std::string &resolved, std::string &why) {
    if (token.find('\0') != std::string::npos) {
      why = "it contains a NUL character";
      return false;
    }
    const std::string input = to_separators(token);
#ifdef WIN32
    // Checked on the input as well as on the result below: the resolver
    // treats `.. ` as an ordinary name, so in `logs/.. /../secret` the `..`
    // that follows cancels it and the result reads as `logs/secret` with no
    // odd element left to spot - while the kernel strips the space, reads
    // `logs/../../secret` and walks out of `logs`.
    if (has_element_win32_would_trim(input)) {
      why = "it contains a path element ending in a space or a period, which Windows would silently rewrite";
      return false;
    }
    if (safe_file::is_win32_device_path(input)) {
      why = "it names a device or a pipe, not a file";
      return false;
    }
#endif
    boost::system::error_code ec;
    const boost::filesystem::path canonical_path = boost::filesystem::weakly_canonical(to_path(input), ec);
    if (ec) {
      why = "it could not be resolved (" + ec.message() + ")";
      return false;
    }
    resolved = trim_trailing_separator(to_separators(from_path(canonical_path)));
    if (resolved.empty() || !to_path(resolved).is_absolute()) {
      why = "it is not an absolute path";
      return false;
    }
    if (has_parent_element(resolved)) {
      why = "it could not be resolved to a path without a '..' element";
      return false;
    }
#ifdef WIN32
    if (has_element_win32_would_trim(resolved)) {
      why = "it contains a path element ending in a space or a period, which Windows would silently rewrite";
      return false;
    }
#endif
    if (has_symlink_element(resolved)) {
      why = "it passes through a symbolic link the resolver did not follow";
      return false;
    }
    return true;
  }

  // True when any prefix of the (slash-normalised) path is a symbolic link or
  // junction, or cannot be examined. The walk stops at the first element
  // which does not exist: nothing beyond it can be a link.
  static bool has_symlink_element(const std::string &path) {
    std::string::size_type pos = 0;
    for (;;) {
      const std::string::size_type end = path.find('/', pos + 1);
      const std::string prefix = end == std::string::npos ? path : path.substr(0, end);
      // Skip the root name (`C:`, `//server`) and the root itself: they are
      // not links, and asking the OS about a bare server name is an error.
      const bool root_name = prefix.empty() || prefix == "/" || is_root(prefix) || prefix.back() == ':' ||
                             (prefix.size() > 2 && prefix[0] == '/' && prefix[1] == '/' && prefix.find('/', 2) == std::string::npos);
      if (!root_name) {
        boost::system::error_code ec;
        const boost::filesystem::file_status st = boost::filesystem::symlink_status(to_path(prefix), ec);
        // Not found is the normal end of the walk (a file which does not
        // exist yet); boost reports it with the error code set as well as
        // through the status, so test the status first.
        if (st.type() == boost::filesystem::file_not_found) return false;
        if (ec || st.type() == boost::filesystem::status_error) return true;
        if (boost::filesystem::is_symlink(st)) return true;
      }
      if (end == std::string::npos) return false;
      pos = end;
    }
  }

  // True when an element of the path ends in a space or a period. Win32 path
  // normalisation drops those (`x.log. ` opens `x.log`, and `.. ` becomes
  // `..`), so the name the resolver matched is not the name the file system
  // gets. Only consulted on Windows, but written portably so it can be tested
  // anywhere.
  static bool has_element_win32_would_trim(const std::string &path) {
    std::string::size_type start = 0;
    for (;;) {
      const std::string::size_type end = path.find('/', start);
      const std::string element = end == std::string::npos ? path.substr(start) : path.substr(start, end - start);
      // `.` and `..` are the two names Win32 does not trim: they are path
      // syntax, and the resolver folds them before anything is opened.
      if (!element.empty() && element != "." && element != ".." && (element.back() == ' ' || element.back() == '.')) return true;
      if (end == std::string::npos) return false;
      start = end + 1;
    }
  }

  // True when the path still carries a parent-directory element. Nothing
  // should reach the allow list in that state, so this is belt and braces: if
  // the resolver ever leaves one behind, the check would open a path the
  // match never saw, which is the whole failure this class exists to prevent.
  static bool has_parent_element(const std::string &path) {
    std::string::size_type start = 0;
    for (;;) {
      const std::string::size_type end = path.find('/', start);
      const std::string element = end == std::string::npos ? path.substr(start) : path.substr(start, end - start);
      if (element == "..") return true;
      if (end == std::string::npos) return false;
      start = end + 1;
    }
  }

  // Translate a path glob into a regular expression. Unlike the generic
  // glob_to_regex, `*` and `?` stop at a directory separator (the candidate
  // is slash-normalised by canonical(), so `/` is the only one to consider)
  // and `**` is the spelling which crosses them.
  static std::string glob_to_regex(const std::string &glob) {
    std::string re;
    re.reserve(glob.size() * 2);
    for (std::string::size_type i = 0; i < glob.size(); ++i) {
      const char c = glob[i];
      switch (c) {
        case '*':
          if (i + 1 < glob.size() && glob[i + 1] == '*') {
            re += ".*";
            ++i;
          } else {
            re += "[^/]*";
          }
          break;
        case '?':
          re += "[^/]";
          break;
        case '.':
        case '\\':
        case '+':
        case '^':
        case '$':
        case '(':
        case ')':
        case '[':
        case ']':
        case '{':
        case '}':
        case '|':
          re += '\\';
          re += c;
          break;
        default:
          re += c;
          break;
      }
    }
    return re;
  }

  bool matches_allow_list(const std::string &resolved_path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return matches_allow_list_unlocked(resolved_path);
  }

  // --- resolution ----------------------------------------------------------

  // Resolve one caller-supplied file argument. On success `value` holds the
  // path the check should open: the token untouched when nothing is
  // restricted, the configured path when the token named a predefined entry,
  // and the resolved path when it had to pass the allow list.
  decision resolve(const std::string &token) const {
    std::string configured;
    if (base_.lookup_predefined(token, configured)) return decision::accept(configured);

    const std::string config_error = base_.get_config_error();
    if (!config_error.empty()) return decision::refuse(config_error);

#ifdef WIN32
    {
      // Held as written, and then as it resolves: a path which names no
      // server can still land on one, through a mapped drive or a link. The
      // second look only happens when the list is narrower than `*`, and
      // never on a device name - resolving one would open it.
      std::string why;
      bool refused = refuses_remote_target(token, why);
      if (!refused && restricts_remote() && !safe_file::is_win32_device_path(token)) refused = refuses_remote_target(canonical(token), why);
      if (refused) {
        return decision::refuse("Refusing file '" + token + "': " + why + " (see [" + base_.get_settings_path() + "] in the configuration)");
      }
    }
#endif

    {
      // Whatever the mode: a name which is a device or a pipe, or which is on
      // a share that is not a file system, is not a file (safe_file::admit).
      // Asked here so that every check refuses it the same way, and before
      // the mode gets to resolve the name - resolving a pipe opens it. A
      // share which could not be examined passes: whatever goes on to open
      // the path asks again, and reports it as one it could not open.
      std::string why;
      if (safe_file::admit(token, why) == safe_file::admission::refused) return decision::refuse("Refusing file '" + token + "': " + why);
    }

    switch (base_.get_mode()) {
      case mode::any:
        return decision::accept(token);
      case mode::allowed: {
        std::string resolved, why;
        if (!resolve_physical(token, resolved, why)) {
          return decision::refuse("Refusing file '" + token + "': " + why + " (see [" + base_.get_settings_path() + "] in the configuration)");
        }
#ifdef WIN32
        // What is opened is the resolved path, so that is what must be on a
        // listed server too.
        if (refuses_remote_target(resolved, why)) {
          return decision::refuse("Refusing file '" + token + "': " + why + " (see [" + base_.get_settings_path() + "] in the configuration)");
        }
#endif
        if (matches_allow_list(resolved)) return decision::accept(resolved);
        return decision::refuse("Refusing file '" + token + "': it is not in 'allowed files' (see [" + base_.get_settings_path() + "] in the configuration)");
      }
      case mode::predefined:
      default:
        return decision::refuse("Refusing file '" + token + "': 'file access' is set to predefined, so only a configured file name may be used (see [" +
                                base_.get_settings_path() + "] in the configuration)");
    }
  }

 private:
  struct entry {
    bool is_directory;
    std::string text;      // directory entries: the resolved directory
    boost::regex pattern;  // glob entries
    entry() : is_directory(false) {}
  };

  bool matches_allow_list_unlocked(const std::string &resolved_path) const {
    for (const entry &e : entries_) {
      if (e.is_directory) {
        if (is_under(e.text, resolved_path)) return true;
      } else if (boost::regex_match(resolved_path, e.pattern)) {
        return true;
      }
    }
    return false;
  }

  // Windows spells a separator either way, so the two have to be folded into
  // one before anything is compared. POSIX does not: there `\` is an ordinary
  // character in a file name, and folding it would invent a separator the
  // kernel will not honour - the match would then describe a different path
  // than the one the check goes on to open.
  static std::string to_separators(std::string s) {
#ifdef WIN32
    std::replace(s.begin(), s.end(), '\\', '/');
#endif
    return s;
  }

  // A root keeps its trailing separator: it is part of the name. Dropping it
  // turns `C:\` into `C:`, which Win32 reads as the current directory *on*
  // drive C rather than its root, so the check would then scan a tree nobody
  // matched.
  static bool is_root(const std::string &s) {
    if (s == "/") return true;
    return s.size() == 3 && s[1] == ':' && s[2] == '/';
  }

  static std::string trim_trailing_separator(std::string s) {
    // A trailing separator would make the containment test compare an empty
    // final element; drop it so "/var/log/" and "/var/log" behave alike.
    while (s.size() > 1 && s.back() == '/' && !is_root(s)) s.pop_back();
    return s;
  }

  static bool has_wildcard(const std::string &s) { return s.find('*') != std::string::npos || s.find('?') != std::string::npos; }

  static entry make_entry(const std::string &item) {
    entry e;
    if (!has_wildcard(item)) {
      // Everything which is not an existing regular file is a directory
      // entry: an existing directory obviously, and a path which does not
      // exist yet (see the header comment). Only a file which is there now is
      // pinned to that one file.
      boost::system::error_code ec;
      const boost::filesystem::file_status status = boost::filesystem::status(to_path(item), ec);
      const bool is_file = !ec && boost::filesystem::exists(status) && !boost::filesystem::is_directory(status);
      e.is_directory = !is_file;
      e.text = canonical(item);
      if (e.is_directory) return e;
    } else {
      // Resolve the literal directory prefix of the glob, so a pattern written
      // through a symlinked or `..`-bearing path still matches the resolved
      // candidates it is meant to cover. Everything from the first wildcard on
      // is left alone - it is a pattern, not a path.
      e.text = resolve_glob_prefix(item);
    }
    boost::regex::flag_type flags = boost::regex::perl;
#ifdef WIN32
    flags |= boost::regex::icase;
#endif
    e.pattern = boost::regex(glob_to_regex(e.text), flags);
    return e;
  }

  static std::string resolve_glob_prefix(const std::string &item) {
    const std::string normalised = trim_trailing_separator(to_separators(item));
    const std::string::size_type wild = normalised.find_first_of("*?");
    const std::string::size_type slash = normalised.rfind('/', wild);
    if (slash == std::string::npos || slash == 0) return normalised;
    const std::string prefix = normalised.substr(0, slash);
    const std::string rest = normalised.substr(slash);
    if (has_wildcard(prefix)) return normalised;
    return canonical(prefix) + rest;
  }

  // Compare two path fragments the way the platform's filesystem does: the
  // glob entries are compiled case-insensitively on Windows, and a directory
  // entry has to agree with them or the same tree is allowed under one
  // spelling and refused under another. weakly_canonical keeps whatever
  // case the caller wrote for the elements it resolves lexically, so this
  // cannot be left to it.
  static bool same_text(const std::string &a, const std::string &b) {
#ifdef WIN32
    return boost::algorithm::iequals(a, b);
#else
    return a == b;
#endif
  }

  // True when `file` sits inside `dir` (or is `dir` itself). Both are already
  // resolved and slash-normalised, so this is a plain element-wise prefix
  // test: comparing the strings would let "/var/logger/x" pass for "/var/log".
  static bool is_under(const std::string &dir, const std::string &file) {
    // An empty entry contains nothing; without this the separator test below
    // would index off the front of the string.
    if (dir.empty()) return false;
    if (same_text(file, dir)) return true;
    if (file.size() <= dir.size()) return false;
    if (!same_text(file.substr(0, dir.size()), dir)) return false;
    // `/` and `C:/` already end in the separator, so what follows is the first
    // element of the contained path. Requiring another one there refused
    // everything beneath an allow list of `/`.
    if (dir[dir.size() - 1] == '/') return true;
    return file[dir.size()] == '/';
  }

  policy base_;
  mutable std::mutex mutex_;
  std::vector<entry> entries_;
  // `remote hosts`: any server until an operator says otherwise, which is
  // how every earlier release behaved.
  bool remote_any_ = true;
  std::vector<std::string> remote_hosts_;
};

}  // namespace access
}  // namespace check
