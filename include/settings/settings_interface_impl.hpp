// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <algorithms/pair_hash.h>

#include <boost/thread/thread.hpp>
#include <map>
#include <net/net.hpp>
#include <nsclient/logger/logger.hpp>
#include <set>
#include <settings/settings_core.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>

#define MUTEX_GUARD()                                                                                             \
  boost::unique_lock<boost::timed_mutex> mutex(mutex_, boost::get_system_time() + boost::posix_time::seconds(5)); \
  if (!mutex.owns_lock()) throw settings_exception(__FILE__, __LINE__, "Failed to get mutex, cant get settings instance");

namespace settings {
class settings_interface_impl : public settings_interface {
 protected:
  settings_core *core_;
  std::string alias_;
  std::string context_;
  net::url url_;

  typedef std::list<instance_raw_ptr> parent_list_type;
  parent_list_type children_;
  boost::timed_mutex mutex_;

 public:
  struct conainer {
   private:
    boost::optional<int> int_val;
    boost::optional<std::string> string_val;
    boost::optional<bool> bool_val;
    bool is_dirty_;

   public:
    conainer(int value, bool dirty) : int_val(value), is_dirty_(dirty) {}
    conainer(bool value, bool dirty) : bool_val(value), is_dirty_(dirty) {}
    conainer(std::string value, bool dirty) : string_val(value), is_dirty_(dirty) {}
    conainer() : is_dirty_(false) {}

    void make_dirty() { is_dirty_ = true; }
    void make_clean() { is_dirty_ = false; }

    bool is_dirty() const { return is_dirty_; }
    std::string get_string() const {
      if (string_val) return string_val.value();
      if (int_val) return str::xtos(int_val.value());
      if (bool_val) return bool_val.value() ? "true" : "false";
      return "UNKNOWN TYPE";
    }
    int get_int() const {
      try {
        if (string_val) return str::stox<int>(string_val.value());
        if (int_val) return int_val.value();
        if (bool_val) return bool_val.value() ? 1 : 0;
        return -1;
      } catch (const std::exception &) {
        return -1;
      }
    }
    bool get_bool() const {
      if (string_val) return string_to_bool(string_val.value());
      if (int_val) return int_val.value() == 1 ? true : false;
      if (bool_val) return bool_val.value();
      return false;
    }
  };
  typedef settings_core::key_path_type cache_key_type;
  typedef std::unordered_map<cache_key_type, conainer, pair_hash> cache_type;
  typedef std::unordered_set<std::string> path_cache_type;
  typedef std::unordered_set<cache_key_type, pair_hash> path_delete_cache_type;
  typedef std::unordered_map<std::string, std::set<std::string>> key_cache_type;

  cache_type settings_cache_;
  path_delete_cache_type settings_delete_cache_;
  path_cache_type path_cache_;
  path_cache_type settings_delete_path_cache_;
  key_cache_type key_cache_;

  settings_interface_impl(settings_core *core, std::string alias, std::string context)
      : core_(core), alias_(alias), context_(context), url_(net::parse(context_)) {}

  //////////////////////////////////////////////////////////////////////////
  /// Empty all cached settings values and force a reload.
  /// Notice this does not save so anhy "active" values will be flushed and new ones read from file.
  void clear_cache() {
    MUTEX_GUARD();
    clear_cached_values_unsafe();
    children_.clear();
    real_clear_cache();
    get_core()->set_reload(false);
  }
  // Drop every cached value and staged change. The caller holds mutex_.
  void clear_cached_values_unsafe() {
    settings_cache_.clear();
    settings_delete_cache_.clear();
    path_cache_.clear();
    settings_delete_path_cache_.clear();
    key_cache_.clear();
  }

  //////////////////////////////////////////////////////////////////////////
  /// Set the core module to use
  ///
  /// @param core The core to use
  virtual void set_core(settings_core *core) {
    MUTEX_GUARD();
    core_ = core;
  }
  settings_core *get_core() const {
    if (core_ == NULL) throw settings_exception(__FILE__, __LINE__, "FATAL ERROR: Settings subsystem not initialized");
    return core_;
  }
  nsclient::logging::logger_instance get_logger() const { return core_->get_logger(); }

  // A child store for `context`, or null (logged) when it cannot be created -
  // an include that cannot be read, a cached copy antivirus still holds. The
  // one place children are created, so every path logs the same way. The
  // context is logged as written (operators and the integration tests look
  // for the include's own name), less any query string: an http include is
  // free to carry a token there, as net::url::to_log_safe_string() explains.
  instance_raw_ptr create_child(const std::string &alias, const std::string &context) {
    try {
      return get_core()->create_instance(alias, context);
    } catch (const std::exception &e) {
      get_logger()->error("settings", __FILE__, __LINE__,
                          "Failed to load child " + context.substr(0, context.find('?')) + ": " + utf8::utf8_from_native(e.what()));
    }
    return instance_raw_ptr();
  }

  instance_raw_ptr add_child(std::string alias, std::string context) {
    instance_raw_ptr child = create_child(alias, context);
    if (!child) return child;
    try {
      MUTEX_GUARD();
      children_.push_back(child);
    } catch (const std::exception &e) {
      get_logger()->error("settings", __FILE__, __LINE__, "Failed to attach child: " + utf8::utf8_from_native(e.what()));
      return instance_raw_ptr();
    }
    return child;
  }

  void add_child_unsafe(std::string alias, std::string context) {
    instance_raw_ptr child = create_child(alias, context);
    if (child) children_.push_back(child);
  }

  // children_ is cleared and refilled under mutex_ by clear_cache() (a
  // settings reload) while other threads walk it. The walks that only recurse
  // (get_children, to_string, house_keeping, get_changes) take a copy under
  // the lock and recurse after releasing it, so a slow child - an http
  // include downloading in house_keeping() - does not hold this store's lock
  // meanwhile; the copy holds shared_ptrs, so the children it names stay alive
  // even if a reload drops them. The lookups (getter, setter, get_sections,
  // get_keys, save) still consult children_ under mutex_.
  //
  // Untimed, unlike MUTEX_GUARD: these walks never threw before they took the
  // lock, and a reload may hold it for longer than 5 s (clear_cache() on an
  // INI store builds its http includes, which download).
  parent_list_type snapshot_children() {
    boost::unique_lock<boost::timed_mutex> lock(mutex_);
    return children_;
  }

  virtual std::list<std::shared_ptr<settings_interface>> get_children() { return snapshot_children(); }

  void get_inventory(settings::inventory &out) override {
    {
      MUTEX_GUARD();
      get_real_inventory(out);
    }
    for (const instance_raw_ptr &child : snapshot_children()) {
      if (child) child->get_inventory(out);
    }
  }
  // What this store itself holds on disk, includes left out; called under
  // mutex_. A backend that cannot enumerate its contents contributes nothing,
  // which validates as clean rather than as wrong.
  virtual void get_real_inventory(settings::inventory &) {}

  template <class T>
  typename T::op_type getter(std::string path, std::string key) {
    MUTEX_GUARD();
    settings_core::key_path_type lookup(path, key);
    // Honor staged deletions: remove_key / remove_path only mark the entry
    // pending until save(). Without this guard, the next read hits
    // get_real_* (the on-disk file) and re-populates settings_cache_,
    // effectively un-deleting the value. The caller would then see the
    // pre-delete state until a save flushes the cache to disk.
    if (settings_delete_cache_.find(cache_key_type(path, key)) != settings_delete_cache_.end()) {
      return typename T::op_type();
    }
    if (settings_delete_path_cache_.find(path) != settings_delete_path_cache_.end()) {
      return typename T::op_type();
    }
    cache_type::const_iterator cit = settings_cache_.find(lookup);
    if (cit != settings_cache_.end()) return T::get_value((*cit).second);
    typename T::op_type val = T::get_real(this, lookup);
    if (!val) {
      instance_raw_ptr child = find_child_unsafe(lookup);
      if (child) {
        return T::get_from_child(child, lookup);
      }
    }
    if (val) settings_cache_[lookup] = conainer(val.value(), false);
    return val;
  }

  template <class T>
  void setter(std::string path, std::string key, typename T::type value) {
    MUTEX_GUARD();
    // Re-setting a key that was just deleted has to clear the pending
    // delete or the next read will still see "deleted" via the guards in
    // getter / get_keys.
    settings_delete_cache_.erase(cache_key_type(path, key));
    settings_delete_path_cache_.erase(path);
    cache_type::const_iterator cit = settings_cache_.find(cache_key_type(path, key));
    if (cit != settings_cache_.end()) {
      if (!T::has_changed(cit->second, value)) return;
    }

    settings_core::key_path_type lookup(path, key);
    typename T::op_type current = T::get_real(this, lookup);
    if (!current) {
      instance_raw_ptr child = find_child_unsafe(lookup);
      if (child) {
        T::set_in_child(child, lookup, value);
        return;
      }
    }

    bool unchanged = (current && current.value() == value) || (!current && T::is_default(value));
    settings_cache_[cache_key_type(path, key)] = conainer(value, !unchanged);
    path_cache_.insert(path);
    core_->register_path(99, path, "in flight", "TODO", true, false, false);

    if (unchanged) return;
    add_key_unsafe(path, key);
  }

  instance_raw_ptr find_child_unsafe(settings_core::key_path_type key) {
    for (instance_raw_ptr child : children_) {
      if (child->has_key(key.first, key.second)) return child;
    }
    return instance_raw_ptr();
  }

  struct StringHandler {
    typedef std::string type;
    typedef boost::optional<type> op_type;
    static type get_value(const conainer &c) { return c.get_string(); }
    static op_type get_real(settings_interface_impl *ptr, settings_core::key_path_type &lookup) { return ptr->get_real_string(lookup); }
    static op_type get_from_child(instance_raw_ptr child, settings_core::key_path_type &lookup) { return child->get_string(lookup.first, lookup.second); }
    static bool has_changed(const conainer &c, type val) { return c.get_string() != val; }
    static void set_in_child(instance_raw_ptr child, settings_core::key_path_type &lookup, type value) {
      child->set_string(lookup.first, lookup.second, value);
    }
    static bool is_default(const type &value) { return value.empty(); }
  };
  // The same read as the store holds it. A key that lives in an included
  // file is answered by that child, and asking it through get_string() would
  // hand back the environment override this read exists to leave out.
  struct StoredStringHandler : StringHandler {
    static op_type get_from_child(instance_raw_ptr child, settings_core::key_path_type &lookup) {
      return child->get_stored_string(lookup.first, lookup.second);
    }
  };

  //////////////////////////////////////////////////////////////////////////
  /// Get a string value if it does not exist exception will be thrown
  ///
  /// @param path the path to look up
  /// @param key the key to lookup
  /// @return the string value
  ///
  /// An environment override wins over everything the store holds, a value
  /// set but not yet saved included, and is never cached: the cache is what
  /// save() writes.
  virtual op_string get_string(std::string path, std::string key) {
    if (core_ != NULL) {
      if (const boost::optional<env_override> env = core_->get_env_override(path, key)) return env.value().value;
    }
    return getter<StringHandler>(path, key);
  }
  op_string get_stored_string(std::string path, std::string key) override { return getter<StoredStringHandler>(path, key); }
  //////////////////////////////////////////////////////////////////////////
  /// Get a string value if it does not exist the default value will be returned
  ///
  /// @param path the path to look up
  /// @param key the key to lookup
  /// @param def the default value to use when no value is found
  /// @return the string value
  virtual std::string get_string(std::string path, std::string key, std::string def) {
    op_string val = get_string(path, key);
    if (val) return val.value();
    return def;
  }
  //////////////////////////////////////////////////////////////////////////
  /// Set or update a string value
  ///
  /// @param path the path to look up
  /// @param key the key to lookup
  /// @param value the value to set
  virtual void set_string(std::string path, std::string key, std::string value) { setter<StringHandler>(path, key, value); }

  virtual void remove_key(std::string path, std::string key) {
    MUTEX_GUARD();
    settings_core::key_path_type lookup(path, key);
    cache_type::iterator it = settings_cache_.find(lookup);
    if (it != settings_cache_.end()) {
      settings_cache_.erase(it);
    }
    // Forget the name too. set_string() records every key it writes here so
    // get_keys() can list it before a save; the staged deletion below masks it
    // only until save() drops that marker, after which the key came back as
    // one with no value.
    key_cache_type::iterator kit = key_cache_.find(path);
    if (kit != key_cache_.end()) {
      kit->second.erase(key);
    }
    settings_delete_cache_.insert(cache_key_type(path, key));
    get_core()->set_dirty(true);
  }
  virtual void remove_path(std::string path) {
    MUTEX_GUARD();
    path_cache_type::iterator it = path_cache_.find(path);
    if (it != path_cache_.end()) {
      path_cache_.erase(it);
    }
    // The keys written to it at runtime go with it, for the reason remove_key()
    // gives.
    key_cache_.erase(path);
    settings_delete_path_cache_.insert(path);
    get_core()->set_dirty(true);
  }

  virtual void add_path(std::string path) {
    {
      MUTEX_GUARD();
      path_cache_.insert(path);
    }
    get_core()->set_dirty(true);
  }
  virtual void add_key(std::string path, std::string key) {
    MUTEX_GUARD();
    add_key_unsafe(path, key);
  }
  void add_key_unsafe(std::string path, std::string key) {
    key_cache_type::iterator it = key_cache_.find(path);
    if (it == key_cache_.end()) {
      std::set<std::string> s;
      s.insert(key);
      key_cache_[path] = s;
    } else {
      if ((*it).second.find(key) == (*it).second.end()) {
        (*it).second.insert(key);
      }
    }
    get_core()->set_dirty(true);
  }

  // Meta Functions
  //////////////////////////////////////////////////////////////////////////
  /// Get all (sub) sections (given a path).
  /// If the path is empty all root sections will be returned
  ///
  /// @param path The path to get sections from (if empty root sections will be returned)
  /// @return a list of sections
  // Everything this store defines itself: the cache (values set but not yet
  // saved) plus what is on disk, with the includes deliberately left out.
  virtual string_list get_local_sections(std::string path) {
    MUTEX_GUARD();
    string_list ret;
    get_cached_sections_unsafe(path, ret);
    get_real_sections(path, ret);
    ret.sort();
    ret.unique();
    return ret;
  }

  virtual string_list get_sections(std::string path) {
    MUTEX_GUARD();
    string_list ret;
    get_cached_sections_unsafe(path, ret);
    get_real_sections(path, ret);
    for (const instance_raw_ptr &c : children_) {
      string_list itm = c->get_sections(path);
      ret.insert(ret.end(), itm.begin(), itm.end());
    }
    ret.sort();
    ret.unique();
    // Drop sub-paths that have been staged for deletion. Without this a
    // recursive walk after a path delete still descends into the doomed
    // subtree (and recurse_find / get_keys would then fight over which
    // half of the cache is authoritative).
    if (!settings_delete_path_cache_.empty()) {
      const std::string base = path.empty() ? std::string() : (path.back() == '/' ? path : path + "/");
      ret.remove_if([&](const std::string &section) {
        const std::string full = base + section;
        return settings_delete_path_cache_.find(full) != settings_delete_path_cache_.end();
      });
    }
    return ret;
  }
  std::string clean_path(std::string tmp) {
    if (tmp.size() > 0 && tmp[0] == '/') {
      tmp = tmp.substr(1);
    }
    if (tmp.size() > 0 && tmp[tmp.size() - 1] == '/') {
      tmp = tmp.substr(0, tmp.size() - 1);
    }
    return tmp;
  }
  // The direct children of `path` among the paths set since the last load,
  // so a section written but not yet saved is listed. Only the first segment
  // below `path` is a child: `/settings/disk/files` under `/settings` is
  // `disk`, never `disk/files`, and at the root it is `/settings` - a
  // recursive walk would otherwise reach the grandchild twice (once through
  // `disk`) and list its keys twice.
  void get_cached_sections_unsafe(std::string path, string_list &list) {
    const std::string base = clean_path(path);
    for (const std::string &s : path_cache_) {
      std::string rest = clean_path(s);
      if (!base.empty()) {
        if (rest.size() <= base.size() + 1 || rest.compare(0, base.size(), base) != 0 || rest[base.size()] != '/') continue;
        rest = rest.substr(base.size() + 1);
      }
      if (rest.empty()) continue;
      // At the root a section keeps its leading slash, as the backends list
      // it (`/settings`); below it a child is a bare name (`disk`).
      list.push_back((base.empty() ? "/" : "") + rest.substr(0, rest.find('/')));
    }
  }
  //////////////////////////////////////////////////////////////////////////
  /// Get all keys for a path.
  ///
  /// @param path The path to get keys under
  /// @return a list of keys
  virtual string_list get_keys(std::string path) {
    if (path.size() > 0 && path[path.size() - 1] == '/') {
      path = path.substr(0, path.size() - 1);
    }
    MUTEX_GUARD();
    // Whole path staged for deletion: report no keys (matches what callers
    // will see after the next save).
    if (settings_delete_path_cache_.find(path) != settings_delete_path_cache_.end()) {
      return string_list();
    }
    string_list ret;
    get_cached_keys_unsafe(path, ret);
    get_real_keys(path, ret);
    for (const instance_raw_ptr &c : children_) {
      string_list itm = c->get_keys(path);
      ret.insert(ret.end(), itm.begin(), itm.end());
    }
    ret.sort();
    ret.unique();
    // Drop keys that have a pending per-key delete - get_real_keys still
    // reports them because the on-disk file has not been rewritten yet.
    ret.remove_if([&](const std::string &k) { return settings_delete_cache_.find(cache_key_type(path, k)) != settings_delete_cache_.end(); });
    return ret;
  }
  void get_cached_keys_unsafe(std::string path, string_list &list) {
    key_cache_type::iterator it = key_cache_.find(path);
    if (it != key_cache_.end()) {
      for (std::string s : (*it).second) {
        list.push_back(s);
      }
    }
  }
  //////////////////////////////////////////////////////////////////////////
  /// Does the section exists?
  ///
  /// @param path The path of the section
  /// @return true/false
  virtual bool has_section(std::string path) {
    MUTEX_GUARD();
    if (settings_delete_path_cache_.find(path) != settings_delete_path_cache_.end()) return false;
    path_cache_type::const_iterator cit = path_cache_.find(path);
    if (cit != path_cache_.end()) return true;
    return has_real_path(path);
  }
  //////////////////////////////////////////////////////////////////////////
  /// Does the key exists?
  ///
  /// @param path The path of the section
  /// @param key The key to check
  /// @return true/false
  virtual bool has_key(std::string path, std::string key) {
    MUTEX_GUARD();
    settings_core::key_path_type lookup(path, key);
    // Honor staged deletions, the same way getter() and get_keys() do. Without
    // this, a key removed but not yet saved still reads as present here while
    // every read path says it is gone - and a caller that checks before
    // reading (settings_handler_impl::update_defaults does) takes the
    // key-exists branch only to get nothing back from get_string().
    if (settings_delete_cache_.find(cache_key_type(path, key)) != settings_delete_cache_.end()) return false;
    if (settings_delete_path_cache_.find(path) != settings_delete_path_cache_.end()) return false;
    cache_type::const_iterator cit = settings_cache_.find(lookup);
    if (cit != settings_cache_.end()) return true;
    if (has_real_key(lookup)) {
      return true;
    }
    instance_raw_ptr child = find_child_unsafe(lookup);
    if (child) {
      return true;
    }
    return false;
  }

  // Misc Functions
  //////////////////////////////////////////////////////////////////////////
  /// Get a context.
  /// The context is an identifier for the settings store for INI/XML it is the filename.
  ///
  /// @return the context
  virtual std::string get_context() {
    MUTEX_GUARD();
    return context_;
  }
  virtual std::string get_context_unsafe() { return context_; }
  virtual std::string get_file_from_context() { return core_->find_file(url_.host + url_.path, ""); }
  //////////////////////////////////////////////////////////////////////////
  /// Set the context.
  /// The context is an identifier for the settings store for INI/XML it is the filename.
  ///
  /// @param context the new context
  virtual void set_context(std::string context) {
    MUTEX_GUARD();
    context_ = context;
  }

  // Save/Load Functions
  //////////////////////////////////////////////////////////////////////////
  /// Reload the settings store
  virtual void reload() { load(); }
  //////////////////////////////////////////////////////////////////////////
  /// Copy the settings store to another settings store
  ///
  /// @param other the settings store to save to
  virtual void save_to(std::string alias, std::string other) {
    const instance_ptr i = get_core()->create_instance(alias, other);
    if (!i) throw settings_exception(__FILE__, __LINE__, "Failed to create new instance!");
    save_to(i);
  }
  virtual void save_to(instance_ptr other) {
    if (!other) throw settings_exception(__FILE__, __LINE__, "Cant migrate to NULL instance!");
    if (this->get_context() == other->get_context()) {
      this->save(false);
      return;
    }
    other->clear_cache();
    st_copy_section("", other);
    other->save(true);
  }
  void st_copy_section(std::string path, instance_ptr other) {
    if (!other) throw settings_exception(__FILE__, __LINE__, "No target instance: Cant copy settings");
    get_logger()->trace("settings", __FILE__, __LINE__, "In " + alias_ + " copying section " + path);

    string_list list;
    {
      MUTEX_GUARD();
      get_cached_sections_unsafe(path, list);
      get_real_sections(path, list);
    }

    std::string subpath = path;
    // TODO: check trailing / instead!
    if (!subpath.empty()) subpath += "/";
    for (string_list::const_iterator cit = list.begin(); cit != list.end(); ++cit) {
      st_copy_section(subpath + *cit, other);
    }
    list.clear();
    {
      MUTEX_GUARD();
      get_cached_keys_unsafe(path, list);
      get_real_keys(path, list);
    }
    for (const std::string &key : list) {
      // As stored: an environment override is not part of this store, and
      // copying it would write it into the target.
      settings_interface::op_string val = get_stored_string(path, key);
      if (val)
        other->set_string(path, key, val.value());
      else
        other->set_string(path, key, "");
    }
  }
  //////////////////////////////////////////////////////////////////////////
  /// Hand every pending change to the backend's image of the store: the
  /// deletions, the new sections and the values. The pending markers are left
  /// as they are - save() drops them once the backend agrees, and
  /// save_pending_to() keeps them, because there the store on disk has not
  /// changed.
  ///
  /// @return the sections that hold a cached value
  std::set<std::string> flush_pending_unsafe() {
    for (const cache_key_type &v : settings_delete_cache_) {
      remove_real_value(v);
    }
    for (const std::string &v : settings_delete_path_cache_) {
      remove_real_path(v);
    }
    for (std::string path : path_cache_) {
      set_real_path(path);
    }
    std::set<std::string> paths;
    for (cache_type::const_iterator cit = settings_cache_.begin(); cit != settings_cache_.end(); ++cit) {
      set_real_value((*cit).first, (*cit).second);
      paths.insert((*cit).first.first);
    }
    return paths;
  }
  //////////////////////////////////////////////////////////////////////////
  /// Save the settings store
  virtual void save(bool re_save_all) {
    MUTEX_GUARD();

    if (re_save_all) {
      for (cache_type::iterator it = settings_cache_.begin(); it != settings_cache_.end(); ++it) {
        it->second.make_dirty();
      }
    }
    const std::set<std::string> paths = flush_pending_unsafe();
    if (re_save_all) {
      for (const auto &path : paths) {
        set_real_path(path);
      }
    }
    // Everything above was handed to the backend, so drop the pending markers
    // the backend now agrees with. Without this the entries stay dirty for the
    // lifetime of the store and get_changes() keeps reporting edits that were
    // already written - as a `modified` entry whose old_value equals its
    // new_value, since the key now exists in the backend and no longer reads
    // as an addition.
    //
    // Only the pending markers are dropped, and each one is verified against
    // the backend rather than assumed persisted: a store that discards writes
    // (settings_dummy backs `nscp unit` and one-shot client runs) answers
    // has_real_path() with false, and for it path_cache_ IS the section store
    // - clearing it unconditionally made every section written before save()
    // vanish from get_sections(), which silently dropped all of the
    // Scheduler's enumerated schedules in the python unit tests.
    // settings_cache_ keeps its values because it is also the read cache.
    for (cache_type::iterator it = settings_cache_.begin(); it != settings_cache_.end(); ++it) {
      if (has_real_key(it->first)) it->second.make_clean();
    }
    for (path_delete_cache_type::iterator it = settings_delete_cache_.begin(); it != settings_delete_cache_.end();) {
      if (!has_real_key(*it))
        it = settings_delete_cache_.erase(it);
      else
        ++it;
    }
    for (path_cache_type::iterator it = settings_delete_path_cache_.begin(); it != settings_delete_path_cache_.end();) {
      if (!has_real_path(*it))
        it = settings_delete_path_cache_.erase(it);
      else
        ++it;
    }
    for (path_cache_type::iterator it = path_cache_.begin(); it != path_cache_.end();) {
      if (has_real_path(*it))
        it = path_cache_.erase(it);
      else
        ++it;
    }
    for (instance_raw_ptr &child : children_) {
      child->save(re_save_all);
    }
    get_core()->set_dirty(false);
  }
  //////////////////////////////////////////////////////////////////////////
  /// Load settings from the context.
  virtual void load() {
    MUTEX_GUARD();
    settings_delete_cache_.clear();
    settings_delete_path_cache_.clear();
    path_cache_.clear();
    key_cache_.clear();
    settings_cache_.clear();

    real_clear_cache();

    get_core()->set_dirty(false);
  }

  //////////////////////////////////////////////////////////////////////////
  ///                       VIRTUAL FUNCTIONS                           ////
  //////////////////////////////////////////////////////////////////////////

  //////////////////////////////////////////////////////////////////////////
  /// Get all (sub) sections (given a path).
  /// If the path is empty all root sections will be returned
  ///
  /// @param path The path to get sections from (if empty root sections will be returned)
  /// @param list The list to append nodes to
  /// @return a list of sections
  virtual void get_real_sections(std::string path, string_list &list) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Get all keys given a path/section.
  /// If the path is empty all root sections will be returned
  ///
  /// @param path The path to get sections from (if empty root sections will be returned)
  /// @param list The list to append nodes to
  /// @return a list of sections
  virtual void get_real_keys(std::string path, string_list &list) = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Get a string value if it does not exist exception will be thrown
  ///
  /// @param key the key to lookup
  /// @return the string value
  virtual op_string get_real_string(settings_core::key_path_type key) = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Write a value to the resulting context.
  ///
  /// @param key The key to write to
  /// @param value The value to write
  virtual void set_real_value(settings_core::key_path_type key, conainer value) = 0;

  virtual void remove_real_value(settings_core::key_path_type key) = 0;
  virtual void remove_real_path(std::string path) = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Write a value to the resulting context.
  ///
  /// @param key The key to write to
  /// @param value The value to write
  virtual void set_real_path(std::string path) = 0;

  //////////////////////////////////////////////////////////////////////////
  /// Check if a key exists
  ///
  /// @param key the key to lookup
  /// @return true/false if the key exists.
  virtual bool has_real_key(settings_core::key_path_type key) = 0;
  virtual bool has_real_path(std::string path) = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Get the type this settings store represent.
  ///
  /// @return the type of settings store
  // 		virtual settings_core::settings_type get_type() = 0;
  //////////////////////////////////////////////////////////////////////////
  /// Is this the active settings store
  ///
  /// @return
  // 		virtual bool is_active() = 0;

  virtual void real_clear_cache() = 0;

  virtual std::string to_string() {
    std::string ret = get_info();
    const parent_list_type children = snapshot_children();
    if (!children.empty()) {
      ret += "parents = [";
      for (parent_list_type::value_type i : children) {
        ret += i->to_string();
      }
      ret += "]";
    }
    return ret + "}";
  }

  inline std::string make_skey(std::string path, std::string key) { return path + "." + key; }

  virtual void house_keeping() {
    for (parent_list_type::value_type i : snapshot_children()) {
      i->house_keeping();
    }
  }

  //////////////////////////////////////////////////////////////////////////
  /// Compute the difference between the in-memory configuration and the
  /// persisted (saved) configuration.  This walks both this store's caches
  /// and any child stores (e.g. included files) so the result represents
  /// the full pending change-set.
  ///
  /// Sensitive keys are still reported but their values are redacted in
  /// the resulting payload (see settings_query_handler).
  ///
  /// @return list of pending changes
  bool has_own_changes() override {
    MUTEX_GUARD();
    if (!settings_delete_cache_.empty() || !settings_delete_path_cache_.empty()) return true;
    for (const auto &entry : settings_cache_) {
      if (entry.second.is_dirty()) return true;
    }
    for (const std::string &p : path_cache_) {
      try {
        if (!has_real_path(p)) return true;
      } catch (...) {
        return true;
      }
    }
    return false;
  }

  std::list<std::string> save_changed_includes() override {
    std::list<std::string> failed;
    for (const instance_raw_ptr &child : snapshot_children()) {
      if (!child) continue;
      try {
        if (child->get_changes().empty()) continue;
        if (!child->get_save_status().writable) {
          failed.push_back(child->get_context());
          continue;
        }
        child->save(false);
      } catch (const std::exception &e) {
        get_logger()->error("settings", __FILE__, __LINE__, "Failed to save " + child->get_context() + ": " + utf8::utf8_from_native(e.what()));
        failed.push_back(child->get_context());
      }
    }
    // Every save() ends by telling the core nothing is unsaved, an
    // include's as well. That is only true when it is true of this store
    // and of every include.
    get_core()->set_dirty(!failed.empty() || has_own_changes());
    return failed;
  }

  virtual change_list get_changes() {
    change_list result;
    {
      MUTEX_GUARD();

      // Modified / added keys (cache entries marked dirty)
      for (const auto &entry : settings_cache_) {
        if (!entry.second.is_dirty()) {
          continue;
        }
        change_entry ce;
        ce.path = entry.first.first;
        ce.key = entry.first.second;
        ce.new_value = entry.second.get_string();
        op_string current;
        try {
          current = get_real_string(entry.first);
        } catch (...) {
          current = op_string();
        }
        if (current) {
          ce.old_value = current.value();
          ce.kind = change_entry::change_kind::modified;
        } else {
          ce.kind = change_entry::change_kind::added;
        }
        result.push_back(ce);
      }

      // Removed keys
      for (const cache_key_type &v : settings_delete_cache_) {
        change_entry ce;
        ce.path = v.first;
        ce.key = v.second;
        try {
          op_string current = get_real_string(v);
          if (current) {
            ce.old_value = current.value();
          }
        } catch (...) {
        }
        ce.kind = change_entry::change_kind::removed;
        result.push_back(ce);
      }

      // Removed paths
      for (const std::string &v : settings_delete_path_cache_) {
        change_entry ce;
        ce.path = v;
        ce.kind = change_entry::change_kind::path_removed;
        result.push_back(ce);
      }

      // Added paths (paths in the cache that don't exist in the persisted store)
      for (const std::string &p : path_cache_) {
        bool exists = false;
        try {
          exists = has_real_path(p);
        } catch (...) {
          exists = false;
        }
        if (exists) {
          continue;
        }
        change_entry ce;
        ce.path = p;
        ce.kind = change_entry::change_kind::path_added;
        result.push_back(ce);
      }
    }

    // Recurse into child stores (e.g. included config files)
    for (parent_list_type::value_type i : snapshot_children()) {
      change_list child_changes = i->get_changes();
      result.insert(result.end(), child_changes.begin(), child_changes.end());
    }
    return result;
  }
};

}  // namespace settings
