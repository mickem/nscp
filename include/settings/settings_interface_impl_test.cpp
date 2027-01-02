// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <settings/settings_interface_impl.hpp>
#include <settings/test_helpers.hpp>
#include <string>
#include <thread>
#include <utility>

using settings_test::mock_settings_core;

namespace {

// Minimal in-memory backend: implements every pure virtual on
// settings_interface_impl by reading/writing two STL containers.  Used to
// drive the base class through realistic save/load/diff scenarios without
// touching disk or the network.
class memory_backend : public settings::settings_interface_impl {
 public:
  using kv_map = std::map<std::pair<std::string, std::string>, std::string>;
  using path_set = std::set<std::string>;

  // Public so tests can pre-seed or read back what the backend persisted.
  kv_map persisted_values;
  path_set persisted_paths;

  memory_backend(settings::settings_core *core, std::string alias, std::string context) : settings::settings_interface_impl(core, alias, context) {}

  // ---- Real (backend) operations ---------------------------------------
  op_string get_real_string(settings::settings_core::key_path_type key) override {
    auto it = persisted_values.find(key);
    if (it == persisted_values.end()) return op_string();
    return it->second;
  }
  void set_real_value(settings::settings_core::key_path_type key, conainer value) override {
    if (!value.is_dirty()) return;
    persisted_values[key] = value.get_string();
    persisted_paths.insert(key.first);
  }
  void set_real_path(std::string path) override { persisted_paths.insert(path); }
  void remove_real_value(settings::settings_core::key_path_type key) override { persisted_values.erase(key); }
  void remove_real_path(std::string path) override {
    persisted_paths.erase(path);
    for (auto it = persisted_values.begin(); it != persisted_values.end();) {
      if (it->first.first == path)
        it = persisted_values.erase(it);
      else
        ++it;
    }
  }
  bool has_real_key(settings::settings_core::key_path_type key) override { return persisted_values.find(key) != persisted_values.end(); }
  bool has_real_path(std::string path) override { return persisted_paths.find(path) != persisted_paths.end(); }
  void get_real_sections(std::string path, string_list &list) override {
    // Mimic the production backends: return top-level sections when path is
    // empty, and direct sub-sections (paths strictly starting with "path/")
    // otherwise.  This prevents st_copy_section from recursing forever when
    // called with an existing section as its argument.
    if (path.empty()) {
      for (const auto &p : persisted_paths) list.push_back(p);
      return;
    }
    const std::string prefix = path + "/";
    for (const auto &p : persisted_paths) {
      if (p.size() > prefix.size() && p.compare(0, prefix.size(), prefix) == 0) list.push_back(p);
    }
  }
  void get_real_keys(std::string path, string_list &list) override {
    for (const auto &kv : persisted_values) {
      if (kv.first.first == path) list.push_back(kv.first.second);
    }
  }
  void real_clear_cache() override {}

  // ---- settings_interface boilerplate ----------------------------------
  std::string get_info() override { return "memory backend"; }
  std::string get_type() override { return "memory"; }
  void ensure_exists() override {}
  void enable_credentials() override {}
  bool supports_updates() override { return true; }

  // Attach a child the way add_child() does, without going through the core.
  void push_child(settings::instance_raw_ptr child) {
    boost::unique_lock<boost::timed_mutex> lock(mutex_);
    children_.push_back(child);
  }
};

// Compose a (path,key) pair.  Wrapping the brace-list in a function call lets
// us pass it through gtest's variadic-style EXPECT_EQ macros — `[{a, b}]`
// directly inside a macro splits on the inner comma because square brackets
// don't shield it from the preprocessor.
inline std::pair<std::string, std::string> pk(const std::string &p, const std::string &k) { return {p, k}; }

// Helper: look for a change_entry of the given kind at (path,key) in a list.
const settings::settings_interface::change_entry *find_change(const settings::settings_interface::change_list &list, const std::string &path,
                                                              const std::string &key, settings::settings_interface::change_entry::change_kind kind) {
  for (const auto &c : list) {
    if (c.kind == kind && c.path == path && c.key == key) return &c;
  }
  return nullptr;
}

}  // namespace

// ============================================================================
// get / set caching round-trip
// ============================================================================

TEST(settings_interface_impl, get_string_returns_persisted_value) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/foo", "bar"}] = "baz";
  auto v = b.get_string("/foo", "bar");
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(*v, "baz");
}

TEST(settings_interface_impl, get_string_default_used_when_missing) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  EXPECT_EQ(b.get_string("/foo", "bar", "fallback"), "fallback");
}

TEST(settings_interface_impl, set_string_then_get_returns_new_value_before_save) {
  // The cache layer should serve writes back immediately, even though they
  // aren't yet flushed to the backend.
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/foo", "bar", "value");
  auto v = b.get_string("/foo", "bar");
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(*v, "value");
  // Backend has NOT been written to yet.
  EXPECT_TRUE(b.persisted_values.empty());
}

TEST(settings_interface_impl, save_flushes_pending_writes_to_backend) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/section", "key", "value");
  b.save(false);
  ASSERT_EQ(b.persisted_values.count({"/section", "key"}), 1u);
  EXPECT_EQ(b.persisted_values[pk("/section", "key")], "value");
}

TEST(settings_interface_impl, save_skips_unchanged_cached_value) {
  // When an existing backend value is "set" to the same value, the entry is
  // marked clean and save() should not rewrite it.  We detect this by
  // pre-seeding a backend value, calling set with the same string, then
  // overwriting persisted_values directly and verifying save doesn't restore.
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/section", "key"}] = "original";
  b.set_string("/section", "key", "original");           // marks not-dirty
  b.persisted_values[{"/section", "key"}] = "external";  // simulate side-channel write
  b.save(false);
  EXPECT_EQ(b.persisted_values[pk("/section", "key")], "external") << "save should not rewrite an unchanged cache entry";
}

TEST(settings_interface_impl, save_respects_dirty_flag_difference) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/section", "key"}] = "original";
  b.set_string("/section", "key", "updated");
  b.save(false);
  EXPECT_EQ(b.persisted_values[pk("/section", "key")], "updated");
}

// ============================================================================
// remove_key / remove_path
// ============================================================================

TEST(settings_interface_impl, remove_key_drops_persisted_value_after_save) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/section", "k1"}] = "v1";
  b.persisted_values[{"/section", "k2"}] = "v2";
  b.remove_key("/section", "k1");
  b.save(false);
  EXPECT_EQ(b.persisted_values.count({"/section", "k1"}), 0u);
  EXPECT_EQ(b.persisted_values.count({"/section", "k2"}), 1u);
}

TEST(settings_interface_impl, remove_path_drops_persisted_section_after_save) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_paths.insert("/dead");
  b.persisted_values[{"/dead", "k"}] = "v";
  b.remove_path("/dead");
  b.save(false);
  EXPECT_EQ(b.persisted_paths.count("/dead"), 0u);
  EXPECT_EQ(b.persisted_values.count({"/dead", "k"}), 0u);
}

TEST(settings_interface_impl, remove_key_after_set_drops_in_flight_change) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/section", "key", "value");
  b.remove_key("/section", "key");
  b.save(false);
  EXPECT_EQ(b.persisted_values.count({"/section", "key"}), 0u);
}

TEST(settings_interface_impl, a_key_set_at_runtime_stays_gone_from_get_keys_once_removed_and_saved) {
  // set_string() remembers the key name so get_keys() lists it before it is
  // saved. remove_key() has to forget that too: once save() has dropped the
  // staged deletion, nothing else masks it, and the removed key came back as
  // a key with no value - PythonScript then went looking for a script named
  // after it on every reload.
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/section", "key", "value");
  b.set_string("/section", "kept", "value");
  b.save(false);

  b.remove_key("/section", "key");
  b.save(false);

  EXPECT_EQ(settings::settings_interface::string_list{"kept"}, b.get_keys("/section"));
  EXPECT_FALSE(b.get_string("/section", "key").has_value());
}

TEST(settings_interface_impl, a_key_set_and_removed_before_any_save_stays_gone_from_get_keys) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/section", "key", "value");
  b.remove_key("/section", "key");
  b.save(false);

  EXPECT_TRUE(b.get_keys("/section").empty());
}

TEST(settings_interface_impl, a_removed_path_takes_its_runtime_keys_with_it) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/dead", "key", "value");
  b.save(false);

  b.remove_path("/dead");
  b.save(false);

  EXPECT_TRUE(b.get_keys("/dead").empty());
}

// ============================================================================
// add_path / has_section / get_sections
// ============================================================================

TEST(settings_interface_impl, add_path_makes_section_visible) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  EXPECT_FALSE(b.has_section("/new"));
  b.add_path("/new");
  EXPECT_TRUE(b.has_section("/new"));
}

TEST(settings_interface_impl, has_section_true_for_persisted_section) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_paths.insert("/persisted");
  EXPECT_TRUE(b.has_section("/persisted"));
}

TEST(settings_interface_impl, save_flushes_added_paths_to_backend) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.add_path("/added");
  b.save(false);
  EXPECT_EQ(b.persisted_paths.count("/added"), 1u);
}

// ============================================================================
// get_keys / has_key
// ============================================================================

TEST(settings_interface_impl, get_keys_returns_backend_and_in_flight_keys) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/sec", "persisted"}] = "v1";
  b.set_string("/sec", "in_flight", "v2");
  auto keys = b.get_keys("/sec");
  EXPECT_NE(std::find(keys.begin(), keys.end(), "persisted"), keys.end());
  EXPECT_NE(std::find(keys.begin(), keys.end(), "in_flight"), keys.end());
}

TEST(settings_interface_impl, has_key_true_for_in_flight_value) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/sec", "key", "val");
  EXPECT_TRUE(b.has_key("/sec", "key"));
}

TEST(settings_interface_impl, has_key_false_for_unknown_key) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  EXPECT_FALSE(b.has_key("/sec", "key"));
}

// ============================================================================
// get_changes
// ============================================================================

TEST(settings_interface_impl, get_changes_empty_for_clean_store) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/p", "k"}] = "v";
  EXPECT_TRUE(b.get_changes().empty());
}

TEST(settings_interface_impl, get_changes_reports_added_for_new_key) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/p", "k", "v");
  auto changes = b.get_changes();
  const auto *added = find_change(changes, "/p", "k", settings::settings_interface::change_entry::change_kind::added);
  ASSERT_NE(added, nullptr);
  EXPECT_EQ(added->new_value, "v");
  EXPECT_TRUE(added->old_value.empty());
}

TEST(settings_interface_impl, get_changes_reports_modified_for_overwritten_key) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/p", "k"}] = "old";
  b.set_string("/p", "k", "new");
  auto changes = b.get_changes();
  const auto *mod = find_change(changes, "/p", "k", settings::settings_interface::change_entry::change_kind::modified);
  ASSERT_NE(mod, nullptr);
  EXPECT_EQ(mod->old_value, "old");
  EXPECT_EQ(mod->new_value, "new");
}

TEST(settings_interface_impl, get_changes_reports_removed_for_deleted_key) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/p", "k"}] = "doomed";
  b.remove_key("/p", "k");
  auto changes = b.get_changes();
  const auto *rem = find_change(changes, "/p", "k", settings::settings_interface::change_entry::change_kind::removed);
  ASSERT_NE(rem, nullptr);
  EXPECT_EQ(rem->old_value, "doomed");
}

TEST(settings_interface_impl, get_changes_reports_path_added_for_new_section) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.add_path("/brandnew");
  auto changes = b.get_changes();
  // path_added is reported when the path is in path_cache_ AND not in the
  // persisted store.  Look for a path_added entry on /brandnew.
  bool found = false;
  for (const auto &c : changes) {
    if (c.kind == settings::settings_interface::change_entry::change_kind::path_added && c.path == "/brandnew") {
      found = true;
      break;
    }
  }
  EXPECT_TRUE(found);
}

TEST(settings_interface_impl, get_changes_skips_path_added_when_already_persisted) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_paths.insert("/already");
  b.add_path("/already");
  auto changes = b.get_changes();
  for (const auto &c : changes) {
    EXPECT_FALSE(c.kind == settings::settings_interface::change_entry::change_kind::path_added && c.path == "/already")
        << "path_added should not be reported for existing sections";
  }
}

TEST(settings_interface_impl, get_changes_reports_path_removed) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_paths.insert("/section");
  b.remove_path("/section");
  auto changes = b.get_changes();
  bool found = false;
  for (const auto &c : changes) {
    if (c.kind == settings::settings_interface::change_entry::change_kind::path_removed && c.path == "/section") {
      found = true;
      break;
    }
  }
  EXPECT_TRUE(found);
}

TEST(settings_interface_impl, get_changes_empty_after_save) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/p", "k", "v");
  b.save(false);
  // save() drains path_cache_ and writes settings_cache_ to the backend, but
  // it does NOT clear settings_cache_ — entries remain marked dirty.  Verify
  // current behaviour: a subsequent get_changes will still report the change
  // as "modified" (since it's now in the backend) until clear_cache or load.
  auto changes = b.get_changes();
  for (const auto &c : changes) {
    EXPECT_NE(c.kind, settings::settings_interface::change_entry::change_kind::added)
        << "after save, the new key is in the backend so it can no longer be 'added'";
  }
}

// ============================================================================
// clear_cache / load
// ============================================================================

TEST(settings_interface_impl, clear_cache_drops_in_flight_writes) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/sec", "k", "uncommitted");
  b.clear_cache();
  // Backend was never written to, so the value is gone entirely.
  EXPECT_FALSE(b.get_string("/sec", "k").has_value());
}

TEST(settings_interface_impl, clear_cache_preserves_persisted_values) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/p", "k"}] = "stored";
  b.clear_cache();
  auto v = b.get_string("/p", "k");
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ(*v, "stored");
}

TEST(settings_interface_impl, load_clears_pending_changes) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/p", "k", "v");
  b.add_path("/added");
  b.remove_key("/q", "j");
  b.load();
  EXPECT_TRUE(b.get_changes().empty());
}

// ============================================================================
// save_to / cross-store copy
// ============================================================================

TEST(settings_interface_impl, save_to_copies_keys_into_destination) {
  mock_settings_core core;
  memory_backend src(&core, "src", "memory://src");
  src.persisted_values[{"/a", "k1"}] = "v1";
  src.persisted_values[{"/a", "k2"}] = "v2";
  src.persisted_paths.insert("/a");

  auto dst = std::make_shared<memory_backend>(&core, "dst", "memory://dst");
  src.save_to(dst);

  ASSERT_EQ(dst->persisted_values.count({"/a", "k1"}), 1u);
  EXPECT_EQ(dst->persisted_values[pk("/a", "k1")], "v1");
  ASSERT_EQ(dst->persisted_values.count({"/a", "k2"}), 1u);
  EXPECT_EQ(dst->persisted_values[pk("/a", "k2")], "v2");
}

TEST(settings_interface_impl, save_to_same_context_just_saves) {
  // When source and destination contexts are identical, save_to should
  // short-circuit to a plain save() rather than copying.  We assert that the
  // source's pending writes land in its own backend.
  mock_settings_core core;
  auto src = std::make_shared<memory_backend>(&core, "x", "memory://x");
  src->set_string("/p", "k", "v");
  src->save_to(src);
  EXPECT_EQ(src->persisted_values[pk("/p", "k")], "v");
}

// ============================================================================
// Environment overrides
// ============================================================================

TEST(settings_interface_impl, an_environment_override_wins_over_the_stored_value) {
  mock_settings_core core;
  core.set_env({{"NSCP_SETTINGS_NRPE_SERVER_PORT", "15666"}});
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/settings/NRPE/server", "port"}] = "5666";
  EXPECT_EQ(b.get_string("/settings/NRPE/server", "port").value(), "15666");
  EXPECT_EQ(b.get_string("/settings/NRPE/server", "port", "1"), "15666");
  // What the store holds is still there to be asked for.
  EXPECT_EQ(b.get_stored_string("/settings/NRPE/server", "port").value(), "5666");
}

TEST(settings_interface_impl, an_environment_override_supplies_a_key_the_store_does_not_have) {
  mock_settings_core core;
  core.set_env({{"NSCP_SETTINGS_NRPE_SERVER_ALLOWED_HOSTS", "10.0.0.0/8"}});
  memory_backend b(&core, "test", "memory://");
  EXPECT_EQ(b.get_string("/settings/NRPE/server", "allowed hosts", "127.0.0.1"), "10.0.0.0/8");
  EXPECT_FALSE(b.get_stored_string("/settings/NRPE/server", "allowed hosts").has_value());
  // Read by name only: the override adds nothing to what a listing finds.
  EXPECT_FALSE(b.has_key("/settings/NRPE/server", "allowed hosts"));
  EXPECT_TRUE(b.get_keys("/settings/NRPE/server").empty());
}

TEST(settings_interface_impl, an_environment_override_wins_over_a_value_set_but_not_saved) {
  mock_settings_core core;
  core.set_env({{"NSCP_SETTINGS_NRPE_SERVER_PORT", "15666"}});
  memory_backend b(&core, "test", "memory://");
  b.set_string("/settings/NRPE/server", "port", "7777");
  EXPECT_EQ(b.get_string("/settings/NRPE/server", "port").value(), "15666");
  EXPECT_EQ(b.get_stored_string("/settings/NRPE/server", "port").value(), "7777");
}

TEST(settings_interface_impl, an_environment_override_is_never_saved) {
  // Reading the override must not put it in the cache save() writes from: the
  // variable is how a secret is handed over, and the file is where it must
  // not end up.
  mock_settings_core core;
  core.set_env({{"NSCP_SETTINGS_DEFAULT_PASSWORD", "from-the-environment"}});
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/settings/default", "password"}] = "from-the-file";
  b.persisted_paths.insert("/settings/default");
  EXPECT_EQ(b.get_string("/settings/default", "password").value(), "from-the-environment");
  b.save(true);
  EXPECT_EQ(b.persisted_values[pk("/settings/default", "password")], "from-the-file");
  EXPECT_TRUE(b.get_changes().empty());
}

TEST(settings_interface_impl, save_to_copies_what_is_stored_not_what_the_environment_says) {
  mock_settings_core core;
  core.set_env({{"NSCP_SETTINGS_DEFAULT_PASSWORD", "from-the-environment"}, {"NSCP_SETTINGS_DEFAULT_TIMEOUT", "99"}});
  memory_backend src(&core, "src", "memory://src");
  src.persisted_values[{"/settings/default", "password"}] = "from-the-file";
  src.persisted_paths.insert("/settings/default");

  auto dst = std::make_shared<memory_backend>(&core, "dst", "memory://dst");
  src.save_to(dst);

  EXPECT_EQ(dst->persisted_values[pk("/settings/default", "password")], "from-the-file");
  // A key only the environment has is not part of the store that was copied.
  EXPECT_EQ(dst->persisted_values.count({"/settings/default", "timeout"}), 0u);
}

TEST(settings_interface_impl, only_keys_under_settings_can_be_overridden) {
  mock_settings_core core;
  core.set_env({{"NSCP_SETTINGS_MODULES_CHECKSYSTEM", "enabled"}, {"NSCP_MODULES_CHECKSYSTEM", "enabled"}});
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/modules", "CheckSystem"}] = "disabled";
  EXPECT_EQ(b.get_string("/modules", "CheckSystem").value(), "disabled");
}

// ============================================================================
// Container value semantics
// ============================================================================

TEST(settings_interface_impl, conainer_string_round_trip) {
  settings::settings_interface_impl::conainer c(std::string("abc"), true);
  EXPECT_EQ(c.get_string(), "abc");
  EXPECT_TRUE(c.is_dirty());
}

TEST(settings_interface_impl, conainer_int_to_string) {
  settings::settings_interface_impl::conainer c(42, true);
  EXPECT_EQ(c.get_string(), "42");
  EXPECT_EQ(c.get_int(), 42);
}

TEST(settings_interface_impl, conainer_bool_to_string) {
  settings::settings_interface_impl::conainer t(true, true);
  settings::settings_interface_impl::conainer f(false, true);
  EXPECT_EQ(t.get_string(), "true");
  EXPECT_EQ(f.get_string(), "false");
}

TEST(settings_interface_impl, conainer_default_is_clean) {
  settings::settings_interface_impl::conainer c;
  EXPECT_FALSE(c.is_dirty());
}

TEST(settings_interface_impl, conainer_make_dirty_flips_flag) {
  settings::settings_interface_impl::conainer c;
  EXPECT_FALSE(c.is_dirty());
  c.make_dirty();
  EXPECT_TRUE(c.is_dirty());
}

TEST(settings_interface_impl, conainer_string_to_bool_truthy) {
  settings::settings_interface_impl::conainer t(std::string("true"), true);
  settings::settings_interface_impl::conainer one(std::string("1"), true);
  EXPECT_TRUE(t.get_bool());
  EXPECT_TRUE(one.get_bool());
}

TEST(settings_interface_impl, conainer_string_to_bool_falsy) {
  settings::settings_interface_impl::conainer f(std::string("false"), true);
  settings::settings_interface_impl::conainer zero(std::string("0"), true);
  settings::settings_interface_impl::conainer empty(std::string(""), true);
  EXPECT_FALSE(f.get_bool());
  EXPECT_FALSE(zero.get_bool());
  EXPECT_FALSE(empty.get_bool());
}

// ============================================================================
// Misc: context, type, get_info
// ============================================================================

TEST(settings_interface_impl, get_context_returns_constructor_arg) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://example");
  EXPECT_EQ(b.get_context(), "memory://example");
}

TEST(settings_interface_impl, set_context_overrides_constructor_arg) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://before");
  b.set_context("memory://after");
  EXPECT_EQ(b.get_context(), "memory://after");
}

TEST(settings_interface_impl, to_string_includes_info) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  EXPECT_NE(b.to_string().find("memory backend"), std::string::npos);
}

// ============================================================================
// get_changes: the pending change-set an operator sees before saving
// ============================================================================

namespace {
using kind = settings::settings_interface::change_entry::change_kind;

// A core that hands out real backends, so the child-store recursion in
// get_changes() can be exercised (production uses this for included files).
class chaining_core : public mock_settings_core {
 public:
  // Kept alive here because add_child() stores a raw-pointer-like handle.
  std::list<std::shared_ptr<memory_backend>> children;

  settings::instance_raw_ptr create_instance(std::string alias, std::string context) override {
    auto child = std::make_shared<memory_backend>(this, alias, context);
    children.push_back(child);
    return child;
  }
};
}  // namespace

TEST(settings_interface_impl, get_changes_is_empty_for_a_clean_store) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/section", "key"}] = "value";
  b.persisted_paths.insert("/section");

  // Reading must not manufacture a pending change.
  EXPECT_TRUE(b.get_string("/section", "key").has_value());
  EXPECT_TRUE(b.get_changes().empty());
}

TEST(settings_interface_impl, get_changes_reports_an_unknown_key_as_added) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/section", "key", "value");

  const auto changes = b.get_changes();
  const auto *c = find_change(changes, "/section", "key", kind::added);
  ASSERT_NE(nullptr, c);
  EXPECT_EQ("value", c->new_value);
  EXPECT_EQ("", c->old_value) << "there is no previous value to report";
}

TEST(settings_interface_impl, get_changes_reports_an_overwritten_key_as_modified) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/section", "key"}] = "before";
  b.persisted_paths.insert("/section");
  b.set_string("/section", "key", "after");

  const auto changes = b.get_changes();
  const auto *c = find_change(changes, "/section", "key", kind::modified);
  ASSERT_NE(nullptr, c);
  EXPECT_EQ("before", c->old_value);
  EXPECT_EQ("after", c->new_value);
  EXPECT_EQ(nullptr, find_change(changes, "/section", "key", kind::added)) << "an overwrite is not also an addition";
}

TEST(settings_interface_impl, get_changes_reports_a_removed_key_with_its_old_value) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[{"/section", "key"}] = "doomed";
  b.persisted_paths.insert("/section");
  b.remove_key("/section", "key");

  const auto changes = b.get_changes();
  const auto *c = find_change(changes, "/section", "key", kind::removed);
  ASSERT_NE(nullptr, c);
  EXPECT_EQ("doomed", c->old_value) << "an operator needs to see what is about to be lost";
}

TEST(settings_interface_impl, get_changes_reports_a_removed_path) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_paths.insert("/dead");
  b.remove_path("/dead");

  const auto *c = find_change(b.get_changes(), "/dead", "", kind::path_removed);
  ASSERT_NE(nullptr, c);
}

TEST(settings_interface_impl, get_changes_reports_a_new_path_as_added) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.add_path("/brand-new");

  const auto *c = find_change(b.get_changes(), "/brand-new", "", kind::path_added);
  ASSERT_NE(nullptr, c);
}

TEST(settings_interface_impl, get_changes_ignores_a_path_that_already_exists) {
  // add_path on an existing section is a no-op as far as the operator is
  // concerned; reporting it would make every save look like a change.
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_paths.insert("/already-there");
  b.add_path("/already-there");

  EXPECT_EQ(nullptr, find_change(b.get_changes(), "/already-there", "", kind::path_added));
}

TEST(settings_interface_impl, get_changes_is_empty_once_saved) {
  // save() must drop the pending markers, not just write the values. When it
  // did not, the entry stayed dirty for the lifetime of the store and was
  // re-reported on every call - as a `modified` entry whose old_value equalled
  // its new_value, because the key now existed in the backend and no longer
  // read as an addition. Anything driving an operator-facing diff off
  // get_changes() showed already-saved edits as outstanding.
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/section", "key", "value");
  ASSERT_NE(nullptr, find_change(b.get_changes(), "/section", "key", kind::added));

  b.save(false);

  ASSERT_EQ("value", b.persisted_values[pk("/section", "key")]) << "the value really was written";
  EXPECT_TRUE(b.get_changes().empty()) << "a saved change is no longer pending";
}

TEST(settings_interface_impl, get_changes_is_empty_once_a_deletion_is_saved) {
  // Same for the delete caches: a removal that has been applied to the backend
  // is no longer a pending change.
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[pk("/section", "key")] = "doomed";
  b.persisted_paths.insert("/section");
  b.persisted_paths.insert("/dead");
  b.remove_key("/section", "key");
  b.remove_path("/dead");
  ASSERT_EQ(2u, b.get_changes().size());

  b.save(false);

  EXPECT_TRUE(b.get_changes().empty());
  EXPECT_EQ(0u, b.persisted_values.count(pk("/section", "key")));
  EXPECT_EQ(0u, b.persisted_paths.count("/dead"));
}

TEST(settings_interface_impl, a_saved_value_is_still_readable) {
  // Guards the narrow scope of the cleanup above: clearing the pending markers
  // must not clear the cached values with them, or every save would push reads
  // back to the backend (and reads of never-persisted defaults would break).
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/section", "key", "value");
  b.add_path("/section");
  b.save(false);

  auto v = b.get_string("/section", "key");
  ASSERT_TRUE(v.has_value());
  EXPECT_EQ("value", *v);
  EXPECT_TRUE(b.has_section("/section"));
}

TEST(settings_interface_impl, a_saved_deletion_stays_deleted_for_readers) {
  // The delete caches mask backend reads until a save; once cleared, the
  // backend itself must be the thing that says the key is gone.
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[pk("/section", "key")] = "doomed";
  b.persisted_paths.insert("/section");
  b.remove_key("/section", "key");
  b.save(false);

  EXPECT_FALSE(b.get_string("/section", "key").has_value());
}

TEST(settings_interface_impl, save_after_save_is_a_no_op) {
  // A second save with nothing changed in between must not rewrite anything;
  // the backends skip non-dirty values, which only works if save() cleaned up.
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.set_string("/section", "key", "value");
  b.save(false);

  b.persisted_values.erase(pk("/section", "key"));
  b.save(false);

  EXPECT_EQ(0u, b.persisted_values.count(pk("/section", "key"))) << "nothing was pending, so nothing should have been written";
}

TEST(settings_interface_impl, get_changes_includes_child_store_changes) {
  // Included config files are child stores; their pending edits belong in the
  // same change-set or an operator saves without seeing them.
  chaining_core core;
  memory_backend parent(&core, "parent", "memory://parent");
  auto child = std::static_pointer_cast<memory_backend>(parent.add_child("child", "memory://child"));
  ASSERT_TRUE(static_cast<bool>(child));

  parent.set_string("/parent-section", "key", "parent-value");
  child->set_string("/child-section", "key", "child-value");

  const auto changes = parent.get_changes();
  EXPECT_NE(nullptr, find_change(changes, "/parent-section", "key", kind::added));
  EXPECT_NE(nullptr, find_change(changes, "/child-section", "key", kind::added)) << "child changes must not be invisible";
}

TEST(settings_interface_impl, the_stored_value_of_a_key_in_an_included_file_is_not_the_environment_override) {
  // A key that lives in an include is answered by that child. Asked through
  // get_string() the child answers with the override, and update_defaults()
  // then wrote the variable's value back into the included file.
  chaining_core core;
  core.set_env({{"NSCP_SETTINGS_SECTION_KEY", "from-the-environment"}});
  memory_backend parent(&core, "parent", "memory://parent");
  auto child = std::static_pointer_cast<memory_backend>(parent.add_child("child", "memory://child"));
  ASSERT_TRUE(static_cast<bool>(child));
  child->persisted_values[pk("/settings/section", "key")] = "from-the-include";

  EXPECT_EQ(parent.get_string("/settings/section", "key").value(), "from-the-environment");
  EXPECT_EQ(parent.get_stored_string("/settings/section", "key").value(), "from-the-include");
}

TEST(settings_interface_impl, has_key_honors_a_staged_deletion) {
  // getter() and get_keys() both mask a key that has been removed but not yet
  // saved. has_key() has to agree with them, or a caller that checks before
  // reading (update_defaults does exactly that) sees a key it cannot read.
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[pk("/section", "key")] = "doomed";
  b.remove_key("/section", "key");

  EXPECT_FALSE(b.has_key("/section", "key"));
  EXPECT_FALSE(b.get_string("/section", "key").has_value()) << "and the read path agrees";
}

TEST(settings_interface_impl, has_key_honors_a_staged_path_deletion) {
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[pk("/section", "key")] = "doomed";
  b.persisted_paths.insert("/section");
  b.remove_path("/section");

  EXPECT_FALSE(b.has_key("/section", "key"));
  EXPECT_FALSE(b.get_string("/section", "key").has_value());
}

TEST(settings_interface_impl, has_key_finds_a_key_set_again_after_a_deletion) {
  // The un-delete path: setting the key again clears the pending delete, so
  // it must read as present once more.
  mock_settings_core core;
  memory_backend b(&core, "test", "memory://");
  b.persisted_values[pk("/section", "key")] = "doomed";
  b.remove_key("/section", "key");
  b.set_string("/section", "key", "reborn");

  EXPECT_TRUE(b.has_key("/section", "key"));
}

// ============================================================================
// children_ under concurrent reload
// ============================================================================

TEST(settings_interface_impl, children_can_be_walked_while_a_reload_replaces_them) {
  // clear_cache() (a settings reload) empties and refills children_ while the
  // web and scheduler threads walk it through get_children(), house_keeping(),
  // to_string() and get_changes(). Those used to iterate the live list
  // unlocked, so a node could be freed under the iterator; they now walk a
  // copy taken under the lock. Run under ThreadSanitizer this reports the
  // race on the old code; without it the old code only fails by an occasional
  // crash, so a pass here is not proof on its own.
  mock_settings_core core;
  memory_backend parent(&core, "parent", "memory://parent");
  parent.push_child(std::make_shared<memory_backend>(&core, "child", "memory://child"));

  // Both sides catch: clear_cache() and get_changes() take the timed
  // MUTEX_GUARD, and an exception escaping either side with the thread still
  // joinable would std::terminate the whole binary instead of failing here.
  std::string reloader_error, walker_error;
  std::thread reloader([&] {
    try {
      for (int i = 0; i < 500; ++i) {
        parent.clear_cache();
        parent.push_child(std::make_shared<memory_backend>(&core, "child", "memory://child"));
      }
    } catch (const std::exception &e) {
      reloader_error = e.what();
    }
  });
  try {
    for (int i = 0; i < 500; ++i) {
      for (const auto &child : parent.get_children()) EXPECT_TRUE(child);
      parent.house_keeping();
      EXPECT_FALSE(parent.to_string().empty());
      parent.get_changes();
    }
  } catch (const std::exception &e) {
    walker_error = e.what();
  }
  reloader.join();
  EXPECT_EQ("", reloader_error);
  EXPECT_EQ("", walker_error);
  EXPECT_EQ(1u, parent.get_children().size());
}
