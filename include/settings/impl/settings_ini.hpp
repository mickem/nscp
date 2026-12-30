// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <simpleini/simpleini.h>

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <cerrno>
#include <cwchar>
#include <cwctype>
#include <list>
#include <error/error.hpp>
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

  // The overlay: a second file, in a folder the agent owns, laid over this
  // one. Named by [/overlay] file in this file - so whoever may write this
  // file decides whether there is one - and empty when there is none.
  //
  // It is how an agent that may read its configuration and not write it
  // (the packaged Unix layout) can still save: what a client changes is
  // written to the overlay, the overlay wins when both set a key, and this
  // file is never rewritten by the agent. A key the overlay takes away from
  // this file is recorded there as removed (removed_section()).
  //
  // Everything below that reads or writes "the real store" goes through both,
  // so the base class - the cache, the pending markers, the change list - sees
  // one store and does not know.
  CSimpleIni overlay_;
  std::string overlay_file_;
  // The overlay differs from its file.
  bool overlay_dirty_;
  // Where the pending changes are being written: decided by save() each
  // time, from whether this file can be written.
  bool save_to_overlay_;

  typedef std::pair<std::wstring, std::wstring> wide_key;
  static wide_key widen(const settings_core::key_path_type &key) { return wide_key(utf8::cvt<std::wstring>(key.first), utf8::cvt<std::wstring>(key.second)); }
  // The overlay section listing the keys of [path] it takes away from this
  // file. No settings path starts with '~', and the prefix keeps these out of
  // every listing.
  static std::wstring removed_section(const std::wstring &path) { return std::wstring(removed_prefix()) + path; }
  static const wchar_t *removed_prefix() { return L"~removed:"; }
  static bool is_removed_section(const std::wstring &section) { return section.compare(0, std::wcslen(removed_prefix()), removed_prefix()) == 0; }

  bool has_overlay() const { return !overlay_file_.empty(); }
  bool is_removed(const wide_key &key) const { return has_overlay() && overlay_.GetValue(removed_section(key.first).c_str(), key.second.c_str()) != nullptr; }
  // A value as the agent sees it: the overlay's, else this file's unless the
  // overlay took it away.
  const wchar_t *lookup(const wide_key &key) const {
    if (has_overlay()) {
      if (const wchar_t *value = overlay_.GetValue(key.first.c_str(), key.second.c_str(), nullptr)) return value;
      if (is_removed(key)) return nullptr;
    }
    return ini.GetValue(key.first.c_str(), key.second.c_str(), nullptr);
  }
  // The keys of a section as the agent sees them: this file's in the order
  // GetAllKeys gives them, less the removed ones, then those only the overlay
  // has.
  std::list<std::wstring> visible_keys(const std::wstring &path) const {
    std::list<std::wstring> keys;
    CSimpleIni::TNamesDepend own;
    ini.GetAllKeys(path.c_str(), own);
    for (const CSimpleIni::Entry &e : own) {
      if (!is_removed(wide_key(path, e.pItem))) keys.emplace_back(e.pItem);
    }
    if (has_overlay()) {
      CSimpleIni::TNamesDepend extra;
      overlay_.GetAllKeys(path.c_str(), extra);
      for (const CSimpleIni::Entry &e : extra) {
        if (ini.GetValue(path.c_str(), e.pItem, nullptr) == nullptr || is_removed(wide_key(path, e.pItem))) keys.emplace_back(e.pItem);
      }
    }
    return keys;
  }
  // Every section name, this file's first.
  std::list<std::string> visible_sections() const {
    std::list<std::string> names;
    CSimpleIni::TNamesDepend own;
    ini.GetAllSections(own);
    for (const CSimpleIni::Entry &e : own) names.push_back(utf8::cvt<std::string>(e.pItem));
    if (has_overlay()) {
      CSimpleIni::TNamesDepend extra;
      overlay_.GetAllSections(extra);
      for (const CSimpleIni::Entry &e : extra) {
        if (is_removed_section(e.pItem) || ini.GetSectionSize(e.pItem) >= 0) continue;
        names.push_back(utf8::cvt<std::string>(e.pItem));
      }
    }
    return names;
  }
  // Forget what the overlay says about a key, because this file is about to
  // say it instead: the last one to write a key wins, whichever file it
  // wrote.
  void drop_from_overlay(const wide_key &key) {
    if (!has_overlay()) return;
    if (overlay_.Delete(key.first.c_str(), key.second.c_str(), true)) overlay_dirty_ = true;
    if (overlay_.Delete(removed_section(key.first).c_str(), key.second.c_str(), true)) overlay_dirty_ = true;
  }

 public:
  INISettings(settings_core *core, std::string alias, std::string context)
      : settings_interface_impl(core, alias, context),
        ini(false, false, false),
        is_loaded_(false),
        use_credentials_(false),
        overlay_(false, false, false),
        overlay_dirty_(false),
        save_to_overlay_(false) {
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
    const wchar_t *val = lookup(widen(key));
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
  bool has_real_key(settings_core::key_path_type key) override { return lookup(widen(key)) != nullptr; }

  // FIXME: this treats an existing but empty section as missing.
  // CSimpleIni::GetSectionSize returns -1 when the section is not there and 0
  // when it is there without any keys, so the test should be `>= 0`. As it
  // stands, a section that exists in the file with no keys under it reads as
  // absent: has_section() says false and get_changes() keeps reporting it as
  // path_added even after a save. Not changed here because has_section() has
  // no production callers today and the correction widens what
  // get_real_sections()/get_changes() consider real - it wants its own change
  // with coverage for the empty-section case.
  bool has_real_path(std::string path) override {
    const std::wstring section = utf8::cvt<std::wstring>(path);
    if (!has_overlay()) return ini.GetSectionSize(section.c_str()) > 0;
    return !visible_keys(section).empty();
  }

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
      const std::wstring comment = utf8::cvt<std::wstring>(render_comment(desc));
      const wide_key name = widen(key);
      std::wstring text = utf8::cvt<std::wstring>(value.get_string());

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
        text = utf8::cvt<std::wstring>(CREDENTIAL_MARKER + "Se credential manager: " + alias);
#else
        get_logger()->warning(
            "settings", __FILE__, __LINE__,
            "Credential mapping currently only supported on windows (storing key as clerar text): " + make_skey(key.first, key.second) + " in clear text");
#endif
      }
      if (save_to_overlay_) {
        overlay_.Delete(name.first.c_str(), name.second.c_str());
        overlay_.Delete(removed_section(name.first).c_str(), name.second.c_str(), true);
        // A value this file already has needs no entry: without one the
        // overlay simply stops having an opinion, which also keeps a key set
        // back to what it was out of the overlay.
        const wchar_t *own = ini.GetValue(name.first.c_str(), name.second.c_str(), nullptr);
        if (own == nullptr || text != own) overlay_.SetValue(name.first.c_str(), name.second.c_str(), text.c_str(), comment.c_str());
        overlay_dirty_ = true;
        return;
      }
      drop_from_overlay(name);
      ini.Delete(name.first.c_str(), name.second.c_str());
      ini.SetValue(name.first.c_str(), name.second.c_str(), text.c_str(), comment.c_str());
    } catch (settings_exception &e) {
      get_logger()->error("settings", __FILE__, __LINE__, "Failure when writing key: " + make_skey(key.first, key.second) + ": " + e.what());
    } catch (...) {
      get_logger()->error("settings", __FILE__, __LINE__, "Unknown failure when writing key: " + make_skey(key.first, key.second));
    }
  }

  void set_real_path(std::string path) override {
    // A section with nothing in it only matters to the file that is being
    // written; in the overlay it would be an empty header.
    if (save_to_overlay_) return;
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
    const wide_key name = widen(key);
    if (save_to_overlay_) {
      overlay_.Delete(name.first.c_str(), name.second.c_str(), true);
      // This file still has it and the agent may not take it out, so the
      // overlay says it is gone.
      if (ini.GetValue(name.first.c_str(), name.second.c_str(), nullptr) != nullptr) {
        overlay_.SetValue(removed_section(name.first).c_str(), name.second.c_str(), L"1");
      }
      overlay_dirty_ = true;
      return;
    }
    drop_from_overlay(name);
    ini.Delete(name.first.c_str(), name.second.c_str(), true);
  }
  void remove_real_path(std::string path) override {
    const std::wstring section = utf8::cvt<std::wstring>(path);
    if (save_to_overlay_) {
      overlay_.Delete(section.c_str(), NULL, true);
      CSimpleIni::TNamesDepend own;
      ini.GetAllKeys(section.c_str(), own);
      for (const CSimpleIni::Entry &e : own) overlay_.SetValue(removed_section(section).c_str(), e.pItem, L"1");
      overlay_dirty_ = true;
      return;
    }
    if (has_overlay()) {
      if (overlay_.Delete(section.c_str(), NULL, true)) overlay_dirty_ = true;
      if (overlay_.Delete(removed_section(section).c_str(), NULL, true)) overlay_dirty_ = true;
    }
    ini.Delete(section.c_str(), NULL, true);
  }

  //////////////////////////////////////////////////////////////////////////
  /// Get all (sub) sections (given a path).
  /// If the path is empty all root sections will be returned
  ///
  /// @param path The path to get sections from (if empty root sections will be returned)
  /// @param list The list to append nodes to
  /// @return a list of sections
  void get_real_sections(std::string path, string_list &list) override {
    const std::list<std::string> lst = visible_sections();
    std::string::size_type path_len = path.length();
    if (path.empty()) {
      for (std::string key : lst) {
        if (key.length() > 1) {
          const std::string::size_type pos = key.find('/', 1);
          if (pos != std::string::npos) key = key.substr(0, pos);
        }
        list.push_back(key);
      }
    } else {
      for (std::string key : lst) {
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
    for (const std::wstring &key : visible_keys(utf8::cvt<std::wstring>(path))) {
      list.push_back(utf8::cvt<std::string>(key));
    }
  }
  //////////////////////////////////////////////////////////////////////////
  /// Save the settings store
  void save(bool re_save_all) override {
    // Where this save goes. This file, whenever it can be written - so an
    // administrator's `nscp settings` and an agent that owns its
    // configuration behave as they always have - and the overlay when there
    // is one and this file is not ours to write.
    save_to_overlay_ = writes_go_to_overlay();
    settings_interface_impl::save(re_save_all);

    // A directory include ([/includes] pointing at a folder) is a container
    // store: the files inside it are its children, which the base save above
    // already flushed. It has no file of its own, and handing the directory
    // path to SaveFile fails with EISDIR - which, since child saves propagate,
    // used to abort every settings write on an agent with a directory include.
    if (boost::filesystem::is_directory(get_file_name())) return;

    if (save_to_overlay_) {
      save_to_overlay_ = false;
      write_overlay();
      return;
    }
    const SI_Error rc = ini.SaveFile(get_file_name().string().c_str());
    if (rc < 0) throw_SI_error(rc, "Failed to save file");
    // Keys this save took back from the overlay (drop_from_overlay).
    if (overlay_dirty_) write_overlay();
  }

  //////////////////////////////////////////////////////////////////////////
  /// The overlay file this store is configured with, or empty.
  std::string get_overlay_file() override {
    MUTEX_GUARD();
    load_data();
    return overlay_file_;
  }

  //////////////////////////////////////////////////////////////////////////
  /// Write what the overlay holds into this file and remove the overlay
  /// file: its values replace this file's, and the keys it took away are
  /// taken out. For whoever may write this file, when the overlay is being
  /// turned off - without this, everything saved through it would stop
  /// applying.
  ///
  /// @return how many keys were moved, or -1 when there is no overlay
  int fold_overlay() override {
    MUTEX_GUARD();
    load_data();
    if (!has_overlay()) return -1;
    int moved = 0;
    CSimpleIni::TNamesDepend sections;
    overlay_.GetAllSections(sections);
    sections.sort(CSimpleIni::Entry::LoadOrder());
    for (const CSimpleIni::Entry &section : sections) {
      const std::wstring name = section.pItem;
      CSimpleIni::TNamesDepend keys;
      overlay_.GetAllKeys(section.pItem, keys);
      keys.sort(CSimpleIni::Entry::LoadOrder());
      for (const CSimpleIni::Entry &key : keys) {
        if (is_removed_section(name)) {
          ini.Delete(name.substr(std::wcslen(removed_prefix())).c_str(), key.pItem, true);
        } else {
          ini.SetValue(section.pItem, key.pItem, overlay_.GetValue(section.pItem, key.pItem, L""), nullptr, true);
        }
        ++moved;
      }
    }
    const SI_Error rc = ini.SaveFile(get_file_name().string().c_str());
    if (rc < 0) throw_SI_error(rc, "Failed to save file");
    boost::system::error_code ec;
    boost::filesystem::remove(pending::fs_path(overlay_file_), ec);
    if (ec) throw settings_exception(__FILE__, __LINE__, "Failed to remove " + overlay_file_ + ": " + utf8::utf8_from_native(ec.message()));
    overlay_.Reset();
    overlay_file_.clear();
    overlay_dirty_ = false;
    // Every cached value was read through the overlay; the file is the
    // truth now.
    clear_cached_values_unsafe();
    return moved;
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
  ///
  /// With an overlay the question is about whichever file a save would
  /// write: this one when it can be written, the overlay otherwise.
  save_status get_save_status() override {
    save_status status;
    const boost::filesystem::path file = get_file_name();
    if (file.empty() || boost::filesystem::is_directory(file)) return status;
    pending::probe_result probe = pending::probe_writable(file.string());
    if (probe.writable) return status;
    std::string refused = file.string();
    std::string overlay;
    {
      MUTEX_GUARD();
      overlay = overlay_file_;
    }
    if (!overlay.empty()) {
      probe = pending::probe_writable(overlay);
      if (probe.writable) return status;
      refused = overlay;
    }
    status.writable = false;
    status.file = refused;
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
    std::string on_disk, overlay_on_disk;
    if (ini.Save(on_disk) < 0 || overlay_.Save(overlay_on_disk) < 0) throw settings_exception(__FILE__, __LINE__, "Failed to render the settings");
    const bool overlay_was_dirty = overlay_dirty_;
    // Into this file's image: the staged file is what replaces this file.
    save_to_overlay_ = false;
    flush_pending_unsafe();
    std::string staged;
    const SI_Error rc = ini.Save(staged, true);
    ini.Reset();
    ini.SetUnicode();
    overlay_.Reset();
    overlay_.SetUnicode();
    overlay_dirty_ = overlay_was_dirty;
    if (ini.LoadData(on_disk) < 0 || overlay_.LoadData(overlay_on_disk) < 0) {
      // Not expected - it is what this parser wrote a moment ago - but the
      // files themselves are still the truth, so read those.
      ini.Reset();
      overlay_.Reset();
      is_loaded_ = false;
      load_data();
    }
    if (rc < 0) throw settings_exception(__FILE__, __LINE__, "Failed to render the settings");
    const std::string error = pending::write_private_file(target, staged);
    if (!error.empty()) throw settings_exception(__FILE__, __LINE__, "Failed to write " + target + ": " + error);
    return true;
  }

  //////////////////////////////////////////////////////////////////////////
  /// Re-emit the INI file with sections, and keys within each section,
  /// sorted alphabetically (issue #205). Section comments and per-key
  /// comments are preserved. The exception is the special `/modules`
  /// section, which is kept as the first section (the convention in
  /// generated configs is for `[/modules]` to come first).
  void save_sorted() override {
    // Sorting rewrites this file, so that is where the pending changes go.
    save_to_overlay_ = false;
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
    if (!has_overlay()) return;
    // What the overlay adds or replaces is read at the next start as well,
    // and a misspelled section in it is as unread as one in this file.
    CSimpleIni::TNamesDepend overlaid;
    overlay_.GetAllSections(overlaid);
    overlaid.sort(CSimpleIni::Entry::LoadOrder());
    for (const CSimpleIni::Entry &ePath : overlaid) {
      if (is_removed_section(ePath.pItem)) continue;
      CSimpleIni::TNamesDepend keys;
      overlay_.GetAllKeys(ePath.pItem, keys);
      keys.sort(CSimpleIni::Entry::LoadOrder());
      std::list<std::string> key_names;
      for (const CSimpleIni::Entry &eKey : keys) key_names.push_back(utf8::cvt<std::string>(eKey.pItem));
      if (key_names.empty()) continue;
      out.emplace_back(overlay_file_, utf8::cvt<std::string>(ePath.pItem), key_names);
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

    load_overlay();

    get_core()->register_path(999, "/includes", "INCLUDED FILES", "Files to be included in the configuration", false, false);
    CSimpleIni::TNamesDepend lst;
    ini.GetAllKeys(L"/includes", lst);
    // GetAllKeys hands the keys back sorted by name, but the first include
    // that sets a key wins, so they must be attached in the order the file
    // lists them (#565).
    lst.sort(CSimpleIni::Entry::LoadOrder());
    // Includes the overlay adds come after this file's; one it replaces or
    // takes away is read through lookup() like any other key.
    std::list<std::wstring> aliases;
    for (const auto &cit : lst) aliases.emplace_back(cit.pItem);
    if (has_overlay()) {
      CSimpleIni::TNamesDepend extra;
      overlay_.GetAllKeys(L"/includes", extra);
      extra.sort(CSimpleIni::Entry::LoadOrder());
      for (const auto &cit : extra) {
        if (ini.GetValue(L"/includes", cit.pItem, nullptr) == nullptr) aliases.emplace_back(cit.pItem);
      }
    }
    for (const std::wstring &name : aliases) {
      const wchar_t *value = lookup(wide_key(L"/includes", name));
      if (value == nullptr) continue;
      const std::string alias = utf8::cvt<std::string>(name);
      const std::string child = utf8::cvt<std::string>(value);
      get_core()->register_key(999, "/includes", alias, "string", "INCLUDED FILE", "Included configuration", "", true, false);
      if (!child.empty()) add_child_unsafe(alias, child);
    }
    is_loaded_ = true;
  }

  // Read the overlay this file names, if it names one. From this file alone:
  // the overlay is written by the agent, and whether the agent has one is
  // for whoever may write this file to say.
  void load_overlay() {
    overlay_.Reset();
    overlay_.SetUnicode();
    overlay_file_.clear();
    overlay_dirty_ = false;
    const wchar_t *configured = ini.GetValue(utf8::cvt<std::wstring>(pending::overlay_section()).c_str(), utf8::cvt<std::wstring>(pending::overlay_key()).c_str(), nullptr);
    if (configured == nullptr || *configured == 0) return;
    get_core()->register_path(999, pending::overlay_section(), "OVERLAY", "A second configuration file, kept where the agent can write, that is laid over this one",
                              false, false);
    get_core()->register_key(999, pending::overlay_section(), pending::overlay_key(), "string", "OVERLAY FILE",
                             "Where the agent saves changes when it may not write this file. What it holds wins over this file.", "", true, false);
    const std::string file = core_->expand_path(utf8::cvt<std::string>(configured));
    if (!pending::fs_path(file).is_absolute()) {
      get_logger()->error("settings", __FILE__, __LINE__, "Ignoring the overlay '" + file + "': it has to be an absolute path");
      return;
    }
    overlay_file_ = file;
    boost::system::error_code ec;
    if (!boost::filesystem::is_regular_file(pending::fs_path(file), ec)) return;
    get_logger()->debug("settings", __FILE__, __LINE__, "Loading overlay: " + file);
    const SI_Error rc = overlay_.LoadFile(file.c_str());
    if (rc < 0) {
      // Not fatal: the agent still has the configuration its administrator
      // wrote, and says what it could not read on top of it.
      overlay_.Reset();
      get_logger()->error("settings", __FILE__, __LINE__, "Failed to read the overlay " + file + ": what was saved through it does not apply");
    }
  }

  bool writes_go_to_overlay() {
    if (!has_overlay()) return false;
    const boost::filesystem::path file = get_file_name();
    if (file.empty() || boost::filesystem::is_directory(file)) return false;
    return !pending::probe_writable(file.string()).writable;
  }

  // Write the overlay to its file. A file that is there is rewritten in
  // place, so it stays the service account's when root takes a key back
  // from it; a new one is made private, since it holds what nsclient.ini
  // holds.
  void write_overlay() {
    boost::system::error_code ec;
    if (!boost::filesystem::exists(pending::fs_path(overlay_file_), ec)) {
      const std::string error = pending::write_private_file(overlay_file_, "");
      if (!error.empty()) throw settings_exception(__FILE__, __LINE__, "Failed to create the overlay " + overlay_file_ + ": " + error);
    }
    const SI_Error rc = overlay_.SaveFile(overlay_file_.c_str());
    if (rc < 0) throw settings_exception(__FILE__, __LINE__, "Failed to save the overlay " + overlay_file_);
    overlay_dirty_ = false;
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
