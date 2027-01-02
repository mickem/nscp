// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/optional.hpp>
#include <list>
#include <memory>
#include <settings/settings_validation.hpp>
#include <settings/settings_value.hpp>
#include <string>
#include <utility>

namespace settings {
class settings_exception : public std::exception {
  const char* file_;
  int line_;
  std::string error_;

 public:
  //////////////////////////////////////////////////////////////////////////
  /// Constructor takes an error message.
  /// @param file THe file in which the error occurred
  /// @param line The line in which the error occurred
  /// @param error the error message
  settings_exception(const char* file, const int line, std::string error) noexcept : file_(file), line_(line), error_(std::move(error)) {}
  settings_exception(const settings_exception& other) noexcept : settings_exception(other.file_, other.line_, other.error_) {}
  ~settings_exception() noexcept override = default;

  //////////////////////////////////////////////////////////////////////////
  /// Retrieve the error message from the exception.
  /// @return the error message
  const char* what() const throw() { return error_.c_str(); }
  // std::string reason() const throw() { return utf8::utf8_from_native(what()); }
  const char* file() const { return file_; }
  int line() const { return line_; }
};

class settings_interface;
typedef std::shared_ptr<settings_interface> instance_ptr;
typedef std::shared_ptr<settings_interface> instance_raw_ptr;

class settings_interface {
 public:
  virtual ~settings_interface() = default;
  typedef std::list<std::string> string_list;
  typedef boost::optional<std::string> op_string;
  typedef boost::optional<int> op_int;
  typedef boost::optional<bool> op_bool;

  /// Describes a single difference between the in-memory configuration
  /// and the persisted (saved) configuration.
  struct change_entry {
    enum class change_kind {
      modified,      // existing key whose value was changed
      added,         // new key not present in the saved configuration
      removed,       // key present in the saved configuration that was removed
      path_added,    // new section/path not present in the saved configuration
      path_removed,  // section/path that was removed
    };
    std::string path;
    std::string key;
    std::string old_value;
    std::string new_value;
    change_kind kind;
  };
  typedef std::list<change_entry> change_list;

  virtual void ensure_exists() = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Empty all cached settings values and force a reload.
  /// Notice this does not save so any "active" values will be flushed and new ones read from file.
  virtual void clear_cache() = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Get a string value if it does not exist exception will be thrown
  ///
  /// @param path the path to look up
  /// @param key the key to lookup
  /// @return the string value
  virtual op_string get_string(std::string path, std::string key) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Get a string value if it does not exist the default value will be returned
  ///
  /// @param path the path to look up
  /// @param key the key to lookup
  /// @param def the default value to use when no value is found
  /// @return the string value
  virtual std::string get_string(std::string path, std::string key, std::string def) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Get a string value as the store holds it, whatever the environment says.
  ///
  /// get_string() answers with an environment override when there is one
  /// (settings/settings_env.hpp), which is what a reader wants. Anything that
  /// writes a value it read back to a store - filling in defaults, copying one
  /// store to another - has to read this instead, or the override, which may
  /// well be a secret, ends up in the file.
  ///
  /// @param path the path to look up
  /// @param key the key to lookup
  /// @return the stored string value
  virtual op_string get_stored_string(std::string path, std::string key) { return get_string(path, key); }
  //////////////////////////////////////////////////////////////////////////
  /// Set or update a string value
  ///
  /// @param path the path to look up
  /// @param key the key to lookup
  /// @param value the value to set
  virtual void set_string(std::string path, std::string key, std::string value) = 0;

  virtual void remove_key(std::string path, std::string key) = 0;
  virtual void remove_path(std::string path) = 0;

  // Meta Functions
  //////////////////////////////////////////////////////////////////////////
  /// Get all (sub) sections (given a path).
  /// If the path is empty all root sections will be returned
  ///
  /// @param path The path to get sections from (if empty root sections will be returned)
  /// @return a list of sections
  virtual string_list get_sections(std::string path) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Get the (sub) sections that come from THIS store only, ignoring any
  /// included files.
  ///
  /// get_sections merges the includes in, which is what a reader wants but
  /// makes it impossible to ask "has anyone configured this host locally?" -
  /// a fleet-managed host has a fleet.ini include full of sections that are
  /// not local configuration at all.
  ///
  /// @param path The path to get sections from (if empty root sections will be returned)
  /// @return a list of sections defined in this store
  virtual string_list get_local_sections(std::string path) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Get all keys for a path.
  ///
  /// @param path The path to get keys under
  /// @return a list of keys
  virtual string_list get_keys(std::string path) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Does the section exists?
  ///
  /// @param path The path of the section
  /// @return true/false
  virtual bool has_section(std::string path) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Does the key exists?
  ///
  /// @param path The path of the section
  /// @param key The key to check
  /// @return true/false
  virtual bool has_key(std::string path, std::string key) = 0;

  virtual void add_path(std::string path) = 0;
  // Misc Functions
  //////////////////////////////////////////////////////////////////////////
  /// Get a context.
  /// The context is an identifier for the settings store for INI/XML it is the filename.
  ///
  /// @return the context
  virtual std::string get_context() = 0;

  // Save/Load Functions
  //////////////////////////////////////////////////////////////////////////
  /// Reload the settings store
  virtual void reload() = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Copy the settings store to another settings store
  ///
  /// @param other the settings store to save to
  virtual void save_to(instance_ptr other) = 0;
  virtual void save_to(std::string alias, std::string other) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Save the settings store
  virtual void save(bool re_save_all) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Re-emit the settings store with sections (and keys within each section)
  /// in alphabetical order. Backends that have no concept of ordering
  /// (anything other than the INI backend) treat this as a regular save.
  ///
  /// Triggered by `nscp settings --sort` (issue #205); intentionally NOT a
  /// default of --generate/--update so that explicit user ordering of the
  /// nsclient.ini file is preserved unless the user asks otherwise.
  virtual void save_sorted() { save(true); }
  //////////////////////////////////////////////////////////////////////////
  /// Whether save() can be expected to work, asked without writing anything.
  ///
  /// The packages install nsclient.ini root-owned and only readable by the
  /// service account, so on a packaged Unix install the answer for the agent
  /// is "no" - and a client (the web UI) is better off knowing that before it
  /// collects a page of changes than after. `file` is the store that refuses
  /// and `reason` the operating system's words for it. A store that has no notion of this
  /// (registry, dummy, http) reports writable: its save() says what it thinks.
  struct save_status {
    bool writable = true;
    std::string file;
    std::string reason;
  };
  virtual save_status get_save_status() { return {}; }
  /// The file this store is kept in, for a store that is one file; empty
  /// otherwise.
  virtual std::string get_store_file() { return ""; }
  //////////////////////////////////////////////////////////////////////////
  /// Save the included stores that have unsaved changes, and only those:
  /// what save() does for the includes, for when this store itself cannot be
  /// saved. A change to a key an include defines is kept in that include,
  /// so it is in no file save_pending_to() writes.
  ///
  /// @return the includes that have changes and could not be saved
  virtual std::list<std::string> save_changed_includes() { return {}; }
  /// Whether this store itself - its includes left out - has changes that
  /// are not saved.
  virtual bool has_own_changes() { return false; }
  //////////////////////////////////////////////////////////////////////////
  /// Write what save() would have written to `target` instead, and leave
  /// everything else alone: the store on disk, the pending markers and the
  /// includes. This is the way out when get_save_status() says no - the
  /// agent stages the configuration where it can write, and somebody who may
  /// write the real file installs it (`nscp settings --apply-pending`).
  ///
  /// @return false when this kind of store cannot do it
  virtual bool save_pending_to(const std::string& target) {
    (void)target;
    return false;
  }
  //////////////////////////////////////////////////////////////////////////
  /// Load settings from the context.
  virtual void load() = 0;

  virtual std::string get_type() = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Append every section this store holds on disk, with the keys under it,
  /// followed by those of the stores it includes. Unsaved changes are not part
  /// of it: this is what the agent reads at its next start. The settings core
  /// compares it against the registry (settings_core::validate()).
  virtual void get_inventory(settings::inventory& out) = 0;

  virtual std::string to_string() = 0;

  virtual std::string get_info() = 0;

  static bool string_to_bool(std::string str) {
    std::string tmp = boost::to_lower_copy(str);
    return tmp == "true" || tmp == "1";
  }

  virtual std::list<std::shared_ptr<settings_interface> > get_children() = 0;

  virtual void house_keeping() = 0;

  virtual void enable_credentials() = 0;
  virtual bool supports_updates() = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Compute the difference between the in-memory configuration and the
  /// persisted (saved) configuration.  An empty list means there are no
  /// pending (unsaved) changes.
  ///
  /// @return list of pending changes
  virtual change_list get_changes() = 0;
};
}  // namespace settings
