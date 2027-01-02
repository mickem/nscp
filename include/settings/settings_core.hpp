// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/filesystem/path.hpp>
#include <map>
#include <nsclient/logger/logger.hpp>
#include <nscp/path_rooting.hpp>
#include <set>
#include <settings/settings_env.hpp>
#include <settings/settings_interface.hpp>
#include <string>

#define BUFF_LEN 4096

namespace settings {
inline std::string key_to_string(std::string path, std::string key) { return path + "." + key; }

inline std::string join_path(const std::string &p1, const std::string &p2) {
  if (p1.size() > 0 && p1[p1.size() - 1] == '/' && p2.size() > 1 && p2[0] == '/') {
    // .../, /...
    return p1 + p2.substr(1);
  } else if (p1.size() > 0 && p1[p1.size() - 1] == '/') {
    // .../, ...
    return p1 + p2;
  } else if (p2.size() > 1 && p2[0] == '/') {
    // ..., /...
    return p1 + p2;
  }
  // ..., ...
  return p1 + "/" + p2;
}

class settings_core {
 public:
  typedef std::list<std::string> string_list;
  typedef std::pair<std::string, std::string> key_path_type;
  struct key_description {
    std::string type;
    std::string title;
    std::string description;
    std::string default_value;
    bool advanced;
    bool is_sample;
    std::set<unsigned int> plugins;
    key_description(unsigned int plugin_id, std::string type_, std::string title_, std::string description_, std::string default_value, bool advanced_,
                    bool is_sample_)
        : type(type_), title(title_), description(description_), default_value(default_value), advanced(advanced_), is_sample(is_sample_) {
      append_plugin(plugin_id);
    }
    key_description() : advanced(false), is_sample(false) {}
    key_description &operator=(const key_description &other) = default;
    bool has_plugin(unsigned int plugin_id) const { return plugins.find(plugin_id) != plugins.end(); }
    void append_plugin(unsigned int plugin_id) { plugins.insert(plugin_id); }
  };

  struct subkey_description {
    bool is_subkey;
    std::string title;
    std::string description;
    bool advanced;
    bool is_sample;
    subkey_description(std::string title_, std::string description_, bool advanced_, bool is_sample_)
        : is_subkey(true), title(title_), description(description_), advanced(advanced_), is_sample(is_sample_) {}
    subkey_description() : is_subkey(false), advanced(false), is_sample(false) {}
    void update(std::string title_, std::string description_, bool advanced_, bool is_sample_) {
      is_subkey = true;
      title = title_;
      description = description_;
      advanced = advanced_;
      is_sample = is_sample_;
    }
  };
  struct path_description {
    std::string title;
    std::string description;
    bool advanced;
    bool is_sample;
    subkey_description subkey;
    typedef std::map<std::string, key_description> keys_type;
    keys_type keys;
    std::set<unsigned int> plugins;
    // Keys here are named by the user (register_user_keys); read by validate().
    bool user_keys = false;
    path_description(unsigned int plugin_id, std::string title_, std::string description_, bool advanced_, bool is_sample_)
        : title(title_), description(description_), advanced(advanced_), is_sample(is_sample_) {
      append_plugin(plugin_id);
    }
    path_description(unsigned int plugin_id) : advanced(false), is_sample(false) { append_plugin(plugin_id); }
    path_description() : advanced(false), is_sample(false) {}
    void update(unsigned int plugin_id, std::string title_, std::string description_, bool advanced_, bool is_sample_) {
      title = title_;
      description = description_;
      advanced = advanced_;
      is_sample = is_sample_;
      append_plugin(plugin_id);
    }
    void append_plugin(unsigned int plugin_id) { plugins.insert(plugin_id); }
  };

  struct tpl_description {
    unsigned int plugin_id;
    std::string path;
    std::string title;
    std::string data;

    tpl_description() : plugin_id(0) {}
    tpl_description(unsigned int plugin_id, std::string path, std::string title, std::string data)
        : plugin_id(plugin_id), path(path), title(title), data(data) {}
  };

  struct mapped_key {
    mapped_key(key_path_type src_, key_path_type dst_) : src(src_), dst(dst_) {}
    key_path_type src;
    key_path_type dst;
  };
  typedef std::list<mapped_key> mapped_key_list_type;

  //////////////////////////////////////////////////////////////////////////
  /// Register a path with the settings module.
  /// A registered key or path will be nicely documented in some of the settings files when converted.
  ///
  /// @param path The path to register
  /// @param title The title to use
  /// @param description the description to use
  /// @param advanced advanced options will only be included if they are changed
  virtual void register_path(unsigned int plugin_id, std::string path, std::string title, std::string description, bool advanced, bool is_sample,
                             bool update_existing = true) = 0;

  virtual void register_subkey(unsigned int plugin_id, std::string path, std::string title, std::string description, bool advanced, bool is_sample,
                               bool update_existing = true) = 0;

  /// Mark a path whose keys are named by the user (see
  /// settings_impl_interface::register_user_keys).
  virtual void register_user_keys(unsigned int plugin_id, const std::string &path) {}

  //////////////////////////////////////////////////////////////////////////
  /// Register a key with the settings module.
  /// A registered key or path will be nicely documented in some of the settings files when converted.
  ///
  /// @param path The path to register
  /// @param key The key to register
  /// @param type The type of value
  /// @param title The title to use
  /// @param description the description to use
  /// @param defValue the default value
  /// @param advanced advanced options will only be included if they are changed
  virtual void register_key(unsigned int plugin_id, std::string path, std::string key, std::string type, std::string title, std::string description,
                            std::string defValue, bool advanced, bool is_sample, bool update_existing = true) = 0;
  virtual void add_sensitive_key(unsigned int plugin_id, std::string path, std::string key) = 0;

  virtual void register_tpl(unsigned int plugin_id, std::string path, std::string title, std::string data) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Get info about a registered key.
  /// Used when writing settings files.
  ///
  /// @param path The path of the key
  /// @param key The key of the key
  /// @return the key description
  virtual boost::optional<key_description> get_registered_key(std::string path, std::string key) = 0;
  // Two questions, deliberately not one.
  //
  // is_sensitive_key answers "must this value be hidden from a reader" and
  // errs towards yes: it takes the name heuristic as well as the registry, so
  // a password left behind for a module that is not loaded is still masked.
  //
  // is_registered_sensitive_key answers "did the owning module declare this a
  // credential" - registry only. That is the one to ask before *moving* a
  // value somewhere else (the Windows Credential Manager), where a guess is
  // not free: acting on a name that merely reads like a credential rewrote the
  // key in nsclient.ini and, for a value that was never a secret, achieved
  // nothing but that.
  virtual bool is_sensitive_key(std::string path, std::string key) = 0;
  virtual bool is_registered_sensitive_key(std::string path, std::string key) = 0;

  virtual settings_core::path_description get_registered_path(const std::string &path) = 0;

  virtual std::list<settings_core::tpl_description> get_registered_templates() = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Get all registered sections
  ///
  /// @return a list of section paths
  virtual string_list get_reg_sections(std::string path, bool fetch_samples) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Get all keys for a registered section.
  ///
  /// @param path the path to find keys under
  /// @return a list of key names
  virtual string_list get_reg_keys(std::string path, bool fetch_samples) = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Get the currently active settings interface.
  ///
  /// @return the currently active interface
  virtual instance_ptr get() = 0;
  virtual instance_ptr get_no_wait() = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Get a settings interface
  ///
  /// @param type the type of settings interface to get
  /// @return the settings interface
  // virtual settings_interface* get(settings_core::settings_type type) = 0;
  //  Conversion Functions
  virtual void migrate_to(std::string alias, std::string to) = 0;
  virtual void migrate_from(std::string alias, std::string from) = 0;

  virtual void set_primary(std::string context) = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Compare what the active store (and its includes) holds against what the
  /// loaded modules registered: sections and keys nothing reads, and the near
  /// misses among them. See validate_inventory() for what counts as a warning.
  ///
  /// @param complete_registry every installed module has registered its
  /// settings (the caller loaded them all), so anything unclaimed is wrong
  /// rather than possibly another module's.
  virtual settings::validation_result validate(bool complete_registry = false) = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Fill the (current) settings store with the registered default values.
  /// include_samples also materializes the keys registered as samples (the
  /// sample schedules, targets and real-time filters modules register via
  /// add_samples) - the CLI exposes it as `settings ... --use-samples`.
  /// Existing values are never overwritten either way.
  virtual void update_defaults(bool include_samples = false) = 0;
  virtual void remove_defaults() = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Boot the settings subsystem from the given file (boot.ini).
  ///
  /// @param file the file to use when booting.
  virtual void boot(std::string file = "boot.ini") = 0;
  virtual void set_ready(bool is_read = true) = 0;
  virtual bool is_ready() = 0;

  virtual void house_keeping() = 0;

  virtual std::string find_file(std::string file, std::string fallback) = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Create an instance of a given type.
  /// Used internally to create instances of various settings types.
  ///
  /// @param context the context to use
  /// @return a new instance of given type.
  virtual instance_raw_ptr create_instance(std::string alias, std::string context) = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Check if a given context can be updated.
  ///
  /// @param context the context to check
  /// @return if the given store supports updates
  virtual bool supports_edit(const std::string key) = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Set the basepath for the settings subsystem.
  /// In other words set where the settings files reside
  ///
  /// @param path the path to the settings files
  virtual void set_base(boost::filesystem::path path) = 0;

  virtual std::string to_string() = 0;

  virtual std::string expand_path(std::string key) = 0;

  // expand_path, then root the answer at `default_root` if it does not name a
  // location of its own - for a value whose consumer owns a folder and whose
  // bare names belong in it, such as an [/attachments] target. See
  // nscp/path_rooting.hpp for why expansion and rooting are separate jobs.
  //
  // Non-virtual and composed from expand_path so no implementer has to grow a
  // method that could only ever be written this one way.
  std::string resolve_path(std::string key, const std::string &default_root) {
    return nscp::paths::root_path(std::move(key), default_root, [this](std::string value) { return this->expand_path(std::move(value)); });
  }

  virtual std::string expand_context(const std::string &key) = 0;

  // The environment variable that overrides `key` in `path`, with its value;
  // none when the key is read from the store. A core without an overlay (the
  // unit tests) overrides nothing. See settings/settings_env.hpp.
  virtual boost::optional<env_override> get_env_override(const std::string &path, const std::string &key) {
    static_cast<void>(path);
    static_cast<void>(key);
    return boost::none;
  }

  virtual void set_dirty(bool flag = true) = 0;
  virtual bool is_dirty() = 0;
  virtual void set_reload(bool flag = true) = 0;
  virtual bool needs_reload() = 0;

  virtual bool supports_updates() = 0;
  virtual bool use_sensitive_keys() = 0;

  virtual nsclient::logging::logger_instance get_logger() const = 0;

  virtual std::string get_tls_version() const = 0;
  virtual std::string get_tls_verify_mode() const = 0;
  virtual std::string get_tls_ca() const = 0;

  /// True when boot.ini opts this host into fetching settings over plain
  /// http://. False (the default) refuses such a fetch outright: the remote
  /// store is the agent's whole configuration, [/modules] and external script
  /// definitions included, so an unauthenticated transport hands whoever can
  /// answer for the host name code execution as SYSTEM or root.
  virtual bool get_allow_plaintext() const = 0;

  virtual std::string get_proxy_url() const = 0;
  virtual std::string get_no_proxy() const = 0;
};

}  // namespace settings
