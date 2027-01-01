// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <simpleini/simpleini.h>

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <cerrno>
#include <cwctype>
#include <error/error.hpp>
#include <fstream>
#include <sstream>
#include <file_helpers.hpp>
#include <settings/pending_config.hpp>
#include <settings/settings_core.hpp>
#include <settings/settings_interface_impl.hpp>
#include <str/utils.hpp>
#include <tuple>
#include <vector>
#ifdef WIN32
#include <win/credentials.hpp>
#endif

#include <string>
const std::string CREDENTIAL_MARKER = "$CRED$; ";

inline std::string make_credential_alias(const std::string &path, const std::string &key) { return "NSClient++-" + path + "." + key; }

namespace settings {
class INISettings : public settings_interface_impl {
 private:
  CSimpleIni ini;
  bool is_loaded_;
  std::string filename_;
  bool use_credentials_;
  // save_pending_to() has staged this process's changes at least once.
  bool staged_here_ = false;
  std::string staged_file_;
  // What was staged already when this process first staged - by an agent
  // that has since been restarted - and the fingerprint of the file that was
  // built on. It holds changes this process never heard of, so every later
  // staging starts from it, and giving up what this process staged puts it
  // back rather than removing it.
  bool inherited_ = false;
  std::string inherited_base_;
  std::string inherited_built_on_;

  void forget_staging() {
    staged_here_ = false;
    staged_file_.clear();
    inherited_ = false;
    inherited_base_.clear();
    inherited_built_on_.clear();
  }

  // What this process staged is overtaken: its changes were thrown away.
  // Only what this process staged - a file from another one may hold changes
  // nobody here knows of, and is its administrator's to install or discard.
  // For the same reason, what an earlier process had staged is put back as
  // that process left it.
  void drop_own_staged_file() {
    if (!staged_here_) return;
    if (inherited_) {
      pending::write_private_file(staged_file_, pending::with_built_on(inherited_base_, inherited_built_on_));
    } else {
      boost::system::error_code ec;
      boost::filesystem::remove(pending::fs_path(staged_file_), ec);
    }
    forget_staging();
  }

  // The file behind this store as it is on disk; false when it is not a
  // file that can be read.
  bool read_own_file(std::string &content) {
    const boost::filesystem::path file = get_file_name();
    boost::system::error_code ec;
    if (!boost::filesystem::is_regular_file(file, ec)) return false;
    std::ifstream in(file.c_str(), std::ios::binary);
    if (!in) return false;
    std::ostringstream buffer;
    buffer << in.rdbuf();
    if (in.bad()) return false;
    content = buffer.str();
    return true;
  }

  // `base` with the pending changes applied, rendered. The parsed file is
  // borrowed for it and put back as `on_disk`, so the store still reports
  // the changes as unsaved - which they are. Call with the mutex held.
  std::string render_pending_on(const std::string &base, const std::string &on_disk) {
    ini.Reset();
    ini.SetUnicode();
    bool usable = ini.LoadData(base) >= 0;
    if (!usable) {
      ini.Reset();
      ini.SetUnicode();
      usable = ini.LoadData(on_disk) >= 0;
    }
    std::string rendered;
    SI_Error rc = SI_FAIL;
    if (usable) {
      flush_pending_unsafe();
      rc = ini.Save(rendered, true);
    }
    ini.Reset();
    ini.SetUnicode();
    if (ini.LoadData(on_disk) < 0) {
      // Not expected - it is what this parser wrote a moment ago - but the
      // file itself is still the truth, so read that.
      ini.Reset();
      is_loaded_ = false;
      load_data();
    }
    if (rc < 0) throw settings_exception(__FILE__, __LINE__, "Failed to render the settings");
    return rendered;
  }

 public:
  INISettings(settings_core *core, std::string alias, std::string context)
      : settings_interface_impl(core, alias, context), ini(false, false, false), is_loaded_(false), use_credentials_(false) {
    load_data();
  }

  bool supports_updates() override { return true; }

  //////////////////////////////////////////////////////////////////////////
  /// Get a string value if it does not exist exception will be thrown
  ///
  /// @param path the path to look up
  /// @param key the key to lookup
  /// @return the string value
  op_string get_real_string(settings_core::key_path_type key) override {
    load_data();
    const wchar_t *val = ini.GetValue(utf8::cvt<std::wstring>(key.first).c_str(), utf8::cvt<std::wstring>(key.second).c_str(), NULL);
    if (val == nullptr) return {};
    const auto value = utf8::cvt<std::string>(val);
    if (boost::starts_with(value, CREDENTIAL_MARKER)) {
#ifdef WIN32
      const auto alias = make_credential_alias(key.first, key.second);
      return read_credential(alias);
#else
      core_->get_logger()->error("settings", __FILE__, __LINE__, "Credentials not supported on this platform: " + key.first + "." + key.second);
#endif
    }
    return op_string(utf8::cvt<std::string>(val));
  }
  //////////////////////////////////////////////////////////////////////////
  /// Check if a key exists
  ///
  /// @param path the path to look up
  /// @param key the key to lookup
  /// @return true/false if the key exists.
  bool has_real_key(settings_core::key_path_type key) override {
    return ini.GetValue(utf8::cvt<std::wstring>(key.first).c_str(), utf8::cvt<std::wstring>(key.second).c_str()) != nullptr;
  }

  // FIXME: this treats an existing but empty section as missing.
  // CSimpleIni::GetSectionSize returns -1 when the section is not there and 0
  // when it is there without any keys, so the test should be `>= 0`. As it
  // stands, a section that exists in the file with no keys under it reads as
  // absent: has_section() says false and get_changes() keeps reporting it as
  // path_added even after a save. Not changed here because has_section() has
  // no production callers today and the correction widens what
  // get_real_sections()/get_changes() consider real - it wants its own change
  // with coverage for the empty-section case.
  bool has_real_path(std::string path) override { return ini.GetSectionSize(utf8::cvt<std::wstring>(path).c_str()) > 0; }

  static std::string render_comment(const boost::optional<settings_core::key_description> &desc) {
    if (!desc.has_value()) {
      return "";
    }
    std::string comment = "; ";
    if (!desc.value().title.empty()) comment += desc.value().title + " - ";
    if (!desc.value().description.empty()) comment += desc.value().description;
    str::utils::replace(comment, "\n", " ");
    return comment;
  }

  static std::string render_comment(const settings_core::path_description &desc) {
    std::string comment = "; ";
    if (!desc.title.empty()) comment += desc.title + " - ";
    if (!desc.description.empty()) comment += desc.description;
    str::utils::replace(comment, "\n", " ");
    return comment;
  }

  //////////////////////////////////////////////////////////////////////////
  /// Write a value to the resulting context.
  ///
  /// @param key The key to write to
  /// @param value The value to write
  void set_real_value(settings_core::key_path_type key, conainer value) override {
    if (!value.is_dirty()) return;
    try {
      const auto desc = get_core()->get_registered_key(key.first, key.second);
      const std::string comment = render_comment(desc);
      ini.Delete(utf8::cvt<std::wstring>(key.first).c_str(), utf8::cvt<std::wstring>(key.second).c_str());

      // The registered set, not the masking heuristic: diverting a value here
      // rewrites the key in the file and, off Windows, logs that the mapping is
      // unsupported. A key whose *name* reads like a credential is masked when
      // it is read out (is_sensitive_key) but is not moved on that basis - the
      // core's own `use credential manager` boolean matched the "credential"
      // needle, so with the option on the switch itself was written into the
      // Credential Manager, leaving a $CRED$ marker in nsclient.ini for a
      // value that was never a secret.
      if (use_credentials_ && get_core()->is_registered_sensitive_key(key.first, key.second)) {
#ifdef WIN32
        const auto alias = make_credential_alias(key.first, key.second);
        save_credential(alias, value.get_string());
        ini.SetValue(utf8::cvt<std::wstring>(key.first).c_str(), utf8::cvt<std::wstring>(key.second).c_str(),
                     utf8::cvt<std::wstring>(CREDENTIAL_MARKER + "Se credential manager: " + alias).c_str(), utf8::cvt<std::wstring>(comment).c_str());
        return;
#else
        get_logger()->warning(
            "settings", __FILE__, __LINE__,
            "Credential mapping currently only supported on windows (storing key as clerar text): " + make_skey(key.first, key.second) + " in clear text");
#endif
      }
      ini.SetValue(utf8::cvt<std::wstring>(key.first).c_str(), utf8::cvt<std::wstring>(key.second).c_str(), utf8::cvt<std::wstring>(value.get_string()).c_str(),
                   utf8::cvt<std::wstring>(comment).c_str());
    } catch (settings_exception &e) {
      get_logger()->error("settings", __FILE__, __LINE__, "Failure when writing key: " + make_skey(key.first, key.second) + ": " + e.what());
    } catch (...) {
      get_logger()->error("settings", __FILE__, __LINE__, "Unknown failure when writing key: " + make_skey(key.first, key.second));
    }
  }

  void set_real_path(std::string path) override {
    try {
      const settings_core::path_description desc = get_core()->get_registered_path(path);
      const std::string comment = render_comment(desc);
      if (!comment.empty()) {
        ini.SetValue(utf8::cvt<std::wstring>(path).c_str(), NULL, NULL, utf8::cvt<std::wstring>(comment).c_str());
      }
    } catch (settings_exception &) {
      ini.SetValue(utf8::cvt<std::wstring>(path).c_str(), NULL, NULL, L"; Undocumented section");
    } catch (...) {
      get_logger()->error("settings", __FILE__, __LINE__, "Unknown failure when writing section: " + path);
    }
  }

  void remove_real_value(settings_core::key_path_type key) override {
    ini.Delete(utf8::cvt<std::wstring>(key.first).c_str(), utf8::cvt<std::wstring>(key.second).c_str(), true);
  }
  void remove_real_path(std::string path) override { ini.Delete(utf8::cvt<std::wstring>(path).c_str(), NULL, true); }

  //////////////////////////////////////////////////////////////////////////
  /// Get all (sub) sections (given a path).
  /// If the path is empty all root sections will be returned
  ///
  /// @param path The path to get sections from (if empty root sections will be returned)
  /// @param list The list to append nodes to
  /// @return a list of sections
  void get_real_sections(std::string path, string_list &list) override {
    CSimpleIni::TNamesDepend lst;
    std::string::size_type path_len = path.length();
    ini.GetAllSections(lst);
    if (path.empty()) {
      for (const CSimpleIni::Entry &e : lst) {
        std::string key = utf8::cvt<std::string>(e.pItem);
        if (key.length() > 1) {
          const std::string::size_type pos = key.find('/', 1);
          if (pos != std::string::npos) key = key.substr(0, pos);
        }
        list.push_back(key);
      }
    } else {
      for (const CSimpleIni::Entry &e : lst) {
        std::string key = utf8::cvt<std::string>(e.pItem);
        if (key.length() > path_len + 1 && key.substr(0, path_len) == path) {
          const std::string::size_type pos = key.find('/', path_len + 1);
          if (pos == std::string::npos && path_len > 1) {
            if (key[path_len] == '/' || key[path_len] == '\\') {
              key = key.substr(path_len + 1);
            } else {
              key = key.substr(path_len);
            }
          } else if (pos == std::string::npos)
            key = key.substr(path_len);
          else if (path_len > 1) {
            if (key[path_len] == '/' || key[path_len] == '\\') {
              key = key.substr(path_len + 1, pos - path_len - 1);
            } else {
              key = key.substr(path_len, pos - path_len);
            }
          } else
            key = key.substr(path_len, pos - path_len);
          list.push_back(key);
        }
      }
    }
  }
  //////////////////////////////////////////////////////////////////////////
  /// Get all keys given a path/section.
  /// If the path is empty all root sections will be returned
  ///
  /// @param path The path to get sections from (if empty root sections will be returned)
  /// @param list The list to append nodes to
  /// @return a list of sections
  void get_real_keys(std::string path, string_list &list) override {
    load_data();
    CSimpleIni::TNamesDepend lst;
    ini.GetAllKeys(utf8::cvt<std::wstring>(path).c_str(), lst);
    for (const CSimpleIni::Entry &e : lst) {
      list.push_back(utf8::cvt<std::string>(e.pItem));
    }
  }
  //////////////////////////////////////////////////////////////////////////
  /// Save the settings store
  void save(bool re_save_all) override {
    // What an earlier process staged holds changes that are not this
    // process's to save or to drop. So when this save goes through, the
    // staged file is kept as those changes on top of the file just written -
    // rendered now, while this process's own changes are still pending.
    std::string restaged;
    bool restage = false;
    if (staged_here_ && inherited_) {
      MUTEX_GUARD();
      std::string current;
      if (read_own_file(current) && inherited_built_on_ == pending::fingerprint(current)) {
        load_data();
        std::string on_disk;
        if (ini.Save(on_disk) >= 0) {
          restaged = render_pending_on(inherited_base_, on_disk);
          restage = true;
        }
      } else {
        // The file was replaced since: what was staged on the old one is
        // stale, and installing it would have been refused.
        inherited_ = false;
      }
    }
    settings_interface_impl::save(re_save_all);

    // A directory include ([/includes] pointing at a folder) is a container
    // store: the files inside it are its children, which the base save above
    // already flushed. It has no file of its own, and handing the directory
    // path to SaveFile fails with EISDIR - which, since child saves propagate,
    // used to abort every settings write on an agent with a directory include.
    if (boost::filesystem::is_directory(get_file_name())) return;

    const SI_Error rc = ini.SaveFile(get_file_name().string().c_str());
    if (rc < 0) throw_SI_error(rc, "Failed to save file");
    std::string saved;
    if (restage && read_own_file(saved)) {
      pending::write_private_file(staged_file_, pending::with_built_on(restaged, pending::fingerprint(saved)));
      forget_staging();
    } else {
      inherited_ = false;
      drop_own_staged_file();
    }
  }

  //////////////////////////////////////////////////////////////////////////
  /// Throw the unsaved changes away - and with them the configuration this
  /// process staged from them, which nobody should install any more. What
  /// an earlier process had staged is put back as it was.
  void load() override {
    settings_interface_impl::load();
    MUTEX_GUARD();
    drop_own_staged_file();
  }

  //////////////////////////////////////////////////////////////////////////
  /// The file behind this store; a directory include has none of its own.
  std::string get_store_file() override {
    const boost::filesystem::path file = get_file_name();
    if (file.empty() || boost::filesystem::is_directory(file)) return "";
    return file.string();
  }
  //////////////////////////////////////////////////////////////////////////
  /// Whether the file behind this store can be written. This store's own
  /// file and not those it includes: what a client edits lands here, and an
  /// include the agent may not write (a fragment configuration management
  /// owns) fails a save the way it always has, after this file was written.
  save_status get_save_status() override {
    save_status status;
    const boost::filesystem::path file = get_file_name();
    if (file.empty() || boost::filesystem::is_directory(file)) return status;
    const pending::probe_result probe = pending::probe_writable(file.string());
    if (probe.writable) return status;
    status.writable = false;
    status.file = file.string();
    status.reason = probe.reason;
    return status;
  }

  //////////////////////////////////////////////////////////////////////////
  /// Write the file save() would have written to `target`, private to this
  /// account, and change nothing else.
  ///
  /// The pending changes are applied to the parsed file for long enough to
  /// render it and the file as it is on disk is then parsed back in, so the
  /// store still reports them as unsaved - which they are.
  bool save_pending_to(const std::string &target) override {
    MUTEX_GUARD();
    load_data();
    std::string on_disk;
    if (ini.Save(on_disk) < 0) throw settings_exception(__FILE__, __LINE__, "Failed to render the settings");
    // Onto the file as it is now, not as it was when the agent read it: the
    // staged file replaces the whole configuration, and built on the old
    // image it would quietly take back whatever was changed by hand since
    // the agent started. A file that cannot be read any more leaves the
    // image, which is the next best thing - an empty base would stage a
    // configuration with nothing but the changes in it.
    std::string current;
    if (!read_own_file(current)) current = on_disk;
    const std::string current_print = pending::fingerprint(current);

    // And onto what is already staged, when that was built on this file:
    // a configuration staged before the agent was restarted holds changes
    // this process never heard of, and replacing it would lose them without
    // a word. It is read once, the first time this process stages, and kept:
    // what this process stages afterwards has its own changes in it, and
    // building on that would keep a change that was since taken back. One
    // the file has overtaken is stale - installing it is refused - so that
    // one is replaced.
    if (!staged_here_) {
      inherited_ = false;
      std::string earlier, earlier_built_on;
      if (pending::read_staged_file(target, earlier).empty()) {
        earlier = pending::without_built_on(earlier, earlier_built_on);
        bool usable = false;
        if (!earlier_built_on.empty()) {
          usable = earlier_built_on == current_print;
        } else {
          // Staged before the file said what it was built on.
          boost::system::error_code ec;
          const std::time_t file_time = boost::filesystem::last_write_time(get_file_name(), ec);
          const std::time_t staged_time = ec ? 0 : boost::filesystem::last_write_time(pending::fs_path(target), ec);
          usable = !ec && staged_time >= file_time;
        }
        if (usable) {
          inherited_ = true;
          inherited_base_ = earlier;
          inherited_built_on_ = current_print;
        }
      }
    } else if (inherited_ && inherited_built_on_ != current_print) {
      inherited_ = false;
    }
    const std::string staged = render_pending_on(inherited_ ? inherited_base_ : current, on_disk);
    const std::string error = pending::write_private_file(target, pending::with_built_on(staged, current_print));
    if (!error.empty()) throw settings_exception(__FILE__, __LINE__, "Failed to write " + target + ": " + error);
    staged_here_ = true;
    staged_file_ = target;
    return true;
  }

  //////////////////////////////////////////////////////////////////////////
  /// Re-emit the INI file with sections, and keys within each section,
  /// sorted alphabetically (issue #205). Section comments and per-key
  /// comments are preserved. The exception is the special `/modules`
  /// section, which is kept as the first section (the convention in
  /// generated configs is for `[/modules]` to come first).
  void save_sorted() override {
    settings_interface_impl::save(true);

    // Same as save(): a directory include has no file of its own to rewrite.
    if (boost::filesystem::is_directory(get_file_name())) return;

    // Snapshot every (section, key) -> value/comment pair from the live
    // CSimpleIni then re-insert them in alphabetical order into a fresh
    // CSimpleIni. CSimpleIni's Save uses LoadOrder (insertion order), so
    // re-inserting alphabetically yields alphabetical output.
    CSimpleIni::TNamesDepend sections;
    ini.GetAllSections(sections);

    // Portable case-insensitive less-than for wchar_t strings (CSimpleIni's
    // own KeyOrder is class-template-private so we replicate the same notion
    // here).
    auto wstr_iless = [](const std::wstring &lhs, const std::wstring &rhs) {
      return std::lexicographical_compare(lhs.begin(), lhs.end(), rhs.begin(), rhs.end(),
                                          [](wchar_t a, wchar_t b) { return std::towlower(a) < std::towlower(b); });
    };

    struct section_data {
      std::wstring name;
      const wchar_t *comment{};  // owned by `ini`; valid for the lifetime of this method
      std::vector<std::tuple<std::wstring, std::wstring, const wchar_t *>> entries;
    };
    std::vector<section_data> ordered;
    ordered.reserve(sections.size());
    for (const CSimpleIni::Entry &eSection : sections) {
      section_data sd;
      sd.name = eSection.pItem;
      sd.comment = eSection.pComment;
      CSimpleIni::TNamesDepend keys;
      ini.GetAllKeys(eSection.pItem, keys);
      for (const CSimpleIni::Entry &eKey : keys) {
        const wchar_t *value = ini.GetValue(eSection.pItem, eKey.pItem);
        sd.entries.emplace_back(std::wstring(eKey.pItem), std::wstring(value ? value : L""), eKey.pComment);
      }
      // Keys: alphabetical (case-insensitive to match CSimpleIni KeyOrder).
      std::sort(sd.entries.begin(), sd.entries.end(),
                [&wstr_iless](const auto &lhs, const auto &rhs) { return wstr_iless(std::get<0>(lhs), std::get<0>(rhs)); });
      ordered.push_back(std::move(sd));
    }
    // Sections: alphabetical, but pin `/modules` first (the convention of
    // generated configs is for `[/modules]` to come at the top; users
    // requesting alphabetisation in #205 explicitly noted this).
    auto section_rank = [](const std::wstring &n) -> int { return n == L"/modules" ? 0 : 1; };
    std::sort(ordered.begin(), ordered.end(), [&](const section_data &lhs, const section_data &rhs) {
      const int lr = section_rank(lhs.name);
      const int rr = section_rank(rhs.name);
      if (lr != rr) return lr < rr;
      return wstr_iless(lhs.name, rhs.name);
    });

    CSimpleIni sorted_ini(false, false, false);
    sorted_ini.SetUnicode();
    for (const auto &sd : ordered) {
      // SetValue(section, NULL, NULL, comment) registers the section header
      // (and its comment) so empty sections survive too.
      sorted_ini.SetValue(sd.name.c_str(), nullptr, nullptr, sd.comment);
      for (const auto &e : sd.entries) {
        sorted_ini.SetValue(sd.name.c_str(), std::get<0>(e).c_str(), std::get<1>(e).c_str(), std::get<2>(e));
      }
    }

    const SI_Error rc = sorted_ini.SaveFile(get_file_name().string().c_str());
    if (rc < 0) throw_SI_error(rc, "Failed to save sorted file");

    // Reload the live ini so subsequent operations see the same insertion
    // order (otherwise nOrder would still reflect the pre-sort order).
    ini.Reset();
    is_loaded_ = false;
    load_data();
  }

  void get_real_inventory(settings::inventory &out) override {
    load_data();
    // Named by file rather than by context: the context of an include is the
    // alias it was given, and the operator needs to know which file to edit.
    std::string source = get_file_name().string();
    if (source.empty()) source = context_;
    CSimpleIni::TNamesDepend sections;
    ini.GetAllSections(sections);
    // GetAllSections hands sections back in hash order; the file's own order
    // is what the operator reads them in.
    sections.sort(CSimpleIni::Entry::LoadOrder());
    for (const CSimpleIni::Entry &ePath : sections) {
      CSimpleIni::TNamesDepend keys;
      ini.GetAllKeys(ePath.pItem, keys);
      keys.sort(CSimpleIni::Entry::LoadOrder());
      std::list<std::string> key_names;
      for (const CSimpleIni::Entry &eKey : keys) key_names.push_back(utf8::cvt<std::string>(eKey.pItem));
      // The unnamed section holds keys written above the first header. It is
      // listed even when empty, which is no finding.
      const std::string path = utf8::cvt<std::string>(ePath.pItem);
      if (path.empty() && key_names.empty()) continue;
      out.emplace_back(source, path, key_names);
    }
  }

  void real_clear_cache() override {
    is_loaded_ = false;
    load_data();
  }

 private:
  void load_data() {
    if (is_loaded_) return;
    if (boost::filesystem::is_directory(get_file_name())) {
      const boost::filesystem::directory_iterator it(get_file_name());
      const boost::filesystem::directory_iterator eod;

      for (boost::filesystem::path const &p : boost::make_iterator_range(it, eod)) {
        add_child_unsafe(file_helpers::meta::get_filename(p), "ini:///" + p.string());
      }
    }
    if (!file_exists()) {
      is_loaded_ = true;
      return;
    }
    auto f = utf8::cvt<std::string>(get_file_name().string());
    ini.SetUnicode();
    get_logger()->debug("settings", __FILE__, __LINE__, "Loading: " + get_file_name().string());
    const SI_Error rc = ini.LoadFile(f.c_str());
    if (rc < 0) throw_SI_error(rc, "Failed to load file");

    get_core()->register_path(999, "/includes", "INCLUDED FILES", "Files to be included in the configuration", false, false);
    CSimpleIni::TNamesDepend lst;
    ini.GetAllKeys(L"/includes", lst);
    // GetAllKeys hands the keys back sorted by name, but the first include
    // that sets a key wins, so they must be attached in the order the file
    // lists them (#565).
    lst.sort(CSimpleIni::Entry::LoadOrder());
    for (const auto &cit : lst) {
      const std::string alias = utf8::cvt<std::string>(cit.pItem);
      const std::string child = utf8::cvt<std::string>(ini.GetValue(L"/includes", cit.pItem));
      get_core()->register_key(999, "/includes", utf8::cvt<std::string>(cit.pItem), "string", "INCLUDED FILE", "Included configuration", "", true, false);
      if (!child.empty()) add_child_unsafe(alias, child);
    }
    is_loaded_ = true;
  }
  void throw_SI_error(SI_Error err, std::string msg) {
    std::string error_str = "unknown error";
    if (err == SI_NOMEM) error_str = "Out of memory";
    if (err == SI_FAIL) error_str = "General failure";
    if (err == SI_FILE) {
#ifdef WIN32
      error_str = "I/O error: " + error::lookup::last_error();
#else
      const int saved_errno = errno;
      if (saved_errno != 0) {
        error_str = "I/O error: " + error::format::from_system(saved_errno) + " (errno=" + std::to_string(saved_errno) + ")";
        if (saved_errno == EACCES || saved_errno == EPERM || saved_errno == EROFS) {
          error_str += " - check that the user running nscp has write access to the settings file and its directory";
        }
      } else {
        error_str = "I/O error";
      }
#endif
    }
    // get_file_name() fills in filename_ before any load or save can fail,
    // so the context_ fallback is not expected to run. It reads the member
    // rather than calling get_context() all the same: get_context() is
    // virtual and this runs from the constructor (load_data() is its last
    // statement), which CodeQL flags as cpp/unsafe-use-of-this; and it takes
    // the settings mutex, which clear_cache() and getter<> already hold when
    // they reach load_data(), and that mutex is not recursive.
    const std::string file_hint = filename_.empty() ? context_ : filename_;
    throw settings_exception(__FILE__, __LINE__, msg + " '" + file_hint + "': " + error_str);
  }
  boost::filesystem::path get_file_name() {
    if (filename_.empty()) {
      filename_ = get_file_from_context();
      if (!filename_.empty()) {
        if (boost::filesystem::is_regular_file(filename_)) {
        } else if (boost::filesystem::is_regular_file(filename_.substr(1))) {
          filename_ = filename_.substr(1);
        } else if (boost::filesystem::is_directory(filename_)) {
        } else if (boost::filesystem::is_directory(filename_.substr(1))) {
          filename_ = filename_.substr(1);
        } else {
          std::string tmp = core_->find_file("${exe-path}/" + filename_, "");
          if (boost::filesystem::exists(tmp)) {
            filename_ = tmp;
          } else {
            tmp = core_->find_file("${exe-path}/" + filename_.substr(1), "");
            if (boost::filesystem::exists(tmp)) {
              filename_ = tmp;
            } else {
              get_logger()->debug("settings", __FILE__, __LINE__, "Configuration file not found: " + filename_);
            }
          }
        }
      }
    }
    return utf8::cvt<std::string>(filename_);
  }
  bool file_exists() { return boost::filesystem::is_regular_file(get_file_name()); }
  std::string get_info() override { return "INI settings: (" + context_ + ", " + get_file_name().string() + ")"; }

 public:
  static bool context_exists(settings_core *core, std::string key) {
    const net::url url = net::parse(key);
    const std::string file = url.host + url.path;
    std::string tmp = core->expand_path(file);
    if (tmp.size() > 1 && tmp[0] == '/') {
      if (boost::filesystem::is_regular_file(tmp) || boost::filesystem::is_directory(tmp)) return true;
      tmp = tmp.substr(1);
    }
    return boost::filesystem::is_regular_file(tmp) || boost::filesystem::is_directory(tmp);
  }
  void ensure_exists() override { save(false); }
  std::string get_type() override { return "ini"; }

  void enable_credentials() override { use_credentials_ = true; }
};
}  // namespace settings
