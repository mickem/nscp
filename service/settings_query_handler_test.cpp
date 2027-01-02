// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Tests for service/settings_query_handler.cpp - the settings API every remote
// caller reaches: the REST settings endpoints, `nscp settings`, and any module
// that registers or reads configuration through the plugin API all arrive
// here as a SettingsRequestMessage.
//
// The handler works on the process-wide settings manager rather than an
// injected store, so each test boots one over a throwaway INI file in a temp
// dir and tears it down again. That is heavier than a pure unit test but it is
// the real thing: registration, reads, writes, save/load and the diff all go
// through the same store the daemon uses.

#include "settings_query_handler.hpp"

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <memory>
#include <settings/test_helpers.hpp>
#include <string>

#include "../libs/settings_manager/settings_manager_impl.h"

using nsclient::core::settings_query_handler;

namespace {

// Minimal provider: paths are used verbatim (the tests hand out absolute temp
// paths) and nothing is logged.
class test_provider : public settings_manager::provider_interface {
 public:
  test_provider() : logger_(settings_test::make_null_logger()) {}
  std::string expand_path(std::string file) override {
    // The one token these paths meet: where a store that cannot be saved is
    // staged (settings::pending::default_location()).
    const std::string token = "${storage-path}";
    const std::string::size_type pos = file.find(token);
    if (pos != std::string::npos) file.replace(pos, token.size(), storage_path);
    return file;
  }
  std::string storage_path = "storage-path-not-set";
  nsclient::logging::logger_instance get_logger() const override { return logger_; }
  void apply_path_overrides(std::map<std::string, std::string>) override {}

 private:
  nsclient::logging::logger_instance logger_;
};

// The handler only reaches into the core for the logger and the plugin cache
// (to turn plugin ids into names); the rest of core_interface is never touched
// on these paths.
class test_core : public nsclient::core::core_interface {
 public:
  test_core() : logger_(settings_test::make_null_logger()), plugin_cache_(new nsclient::core::plugin_cache(logger_)) {}

  nsclient::logging::logger_instance get_logger() override { return logger_; }
  nsclient::core::plugin_mgr_instance get_plugin_manager() override { return {}; }
  nsclient::core::path_instance get_path() override { return {}; }
  nsclient::core::plugin_cache *get_plugin_cache() override { return plugin_cache_.get(); }
  nsclient::core::storage_manager_instance get_storage_manager() override { return {}; }

 private:
  nsclient::logging::logger_instance logger_;
  std::unique_ptr<nsclient::core::plugin_cache> plugin_cache_;
};

class SettingsQueryTest : public ::testing::Test {
 protected:
  settings_test::temp_dir dir_;
  boost::filesystem::path ini_;
  std::unique_ptr<test_provider> provider_;
  std::shared_ptr<test_core> core_;

  void SetUp() override {
    ini_ = dir_.file("settings.ini");
    settings_test::write_file(ini_, "");
    provider_ = std::make_unique<test_provider>();
    provider_->storage_path = dir_.string();
    core_ = std::make_shared<test_core>();
    ASSERT_TRUE(settings_manager::init_settings(provider_.get(), context()));
  }

  void TearDown() override { settings_manager::destroy_settings(); }

  std::string context() const {
    std::string p = ini_.generic_string();
    if (!p.empty() && p.front() == '/') p.erase(0, 1);
    return "ini:///" + p;
  }

  // Run one request through the handler and hand back the response.
  PB::Settings::SettingsResponseMessage run(const PB::Settings::SettingsRequestMessage &request) {
    PB::Settings::SettingsResponseMessage response;
    settings_query_handler(core_, request).parse(response);
    return response;
  }

  // A request with a single payload; the caller fills in the action.
  static PB::Settings::SettingsRequestMessage::Request *new_request(PB::Settings::SettingsRequestMessage &request, int plugin_id = 1234) {
    PB::Settings::SettingsRequestMessage::Request *payload = request.add_payload();
    payload->set_plugin_id(plugin_id);
    return payload;
  }

  // Set a value the way a caller would: through an update request.
  void set_value(const std::string &path, const std::string &key, const std::string &value) {
    PB::Settings::SettingsRequestMessage request;
    PB::Settings::SettingsRequestMessage::Request *payload = new_request(request);
    PB::Settings::Node *node = payload->mutable_update()->mutable_node();
    node->set_path(path);
    node->set_key(key);
    node->set_value(value);
    run(request);
  }

  void register_key(const std::string &path, const std::string &key, bool sensitive = false) {
    PB::Settings::SettingsRequestMessage request;
    PB::Settings::SettingsRequestMessage::Request *payload = new_request(request);
    PB::Settings::SettingsRequestMessage::Request::Registration *reg = payload->mutable_registration();
    reg->mutable_node()->set_path(path);
    reg->mutable_node()->set_key(key);
    reg->mutable_info()->set_type("string");
    reg->mutable_info()->set_title("A key");
    reg->mutable_info()->set_description("Describes a key");
    reg->mutable_info()->set_default_value("the-default");
    reg->mutable_info()->set_is_sensitive(sensitive);
    run(request);
  }
};

}  // namespace

// ---------------------------------------------------------------------------
// Dispatch
// ---------------------------------------------------------------------------

TEST_F(SettingsQueryTest, a_request_without_an_action_is_rejected) {
  PB::Settings::SettingsRequestMessage request;
  new_request(request);

  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).result().message(), "Settings error: Invalid action");
}

TEST_F(SettingsQueryTest, every_payload_gets_its_own_response) {
  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_status();
  new_request(request)->mutable_status();

  EXPECT_EQ(run(request).payload_size(), 2);
}

TEST_F(SettingsQueryTest, status_reports_the_store_behind_the_settings) {
  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_status();

  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).status().type(), "ini");
  EXPECT_FALSE(response.payload(0).status().has_changed()) << "nothing written yet";
}

TEST_F(SettingsQueryTest, status_reports_pending_changes) {
  set_value("/section", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_status();

  EXPECT_TRUE(run(request).payload(0).status().has_changed());
}

// ---------------------------------------------------------------------------
// Update and query - the read/write pair behind `nscp settings --set/--show`.
// ---------------------------------------------------------------------------

TEST_F(SettingsQueryTest, a_value_written_can_be_read_back) {
  set_value("/section", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(request)->mutable_query();
  q->mutable_node()->set_path("/section");
  q->mutable_node()->set_key("key");

  const PB::Settings::SettingsResponseMessage response = run(request);

  EXPECT_EQ(response.payload(0).query().node().value(), "value");
}

TEST_F(SettingsQueryTest, a_missing_value_comes_back_as_the_requested_default) {
  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(request)->mutable_query();
  q->mutable_node()->set_path("/section");
  q->mutable_node()->set_key("nothing-here");
  q->set_default_value("fallback");

  EXPECT_EQ(run(request).payload(0).query().node().value(), "fallback");
}

TEST_F(SettingsQueryTest, a_key_update_with_no_value_removes_the_key) {
  set_value("/section", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::Node *node = new_request(request)->mutable_update()->mutable_node();
  node->set_path("/section");
  node->set_key("key");
  run(request);

  PB::Settings::SettingsRequestMessage read;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(read)->mutable_query();
  q->mutable_node()->set_path("/section");
  q->mutable_node()->set_key("key");
  EXPECT_EQ(run(read).payload(0).query().node().value(), "");
}

// The same request with store_empty set clears the key instead: it stays,
// with an empty value, rather than falling back to the default.
TEST_F(SettingsQueryTest, an_empty_value_with_store_empty_is_stored) {
  set_value("/section", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Update *update = new_request(request)->mutable_update();
  update->mutable_node()->set_path("/section");
  update->mutable_node()->set_key("key");
  update->set_store_empty(true);
  run(request);

  PB::Settings::SettingsRequestMessage read;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(read)->mutable_query();
  q->mutable_node()->set_path("/section");
  q->mutable_node()->set_key("key");
  q->set_default_value("fallback");
  EXPECT_EQ(run(read).payload(0).query().node().value(), "");

  PB::Settings::SettingsRequestMessage keys;
  PB::Settings::SettingsRequestMessage::Request::Query *k = new_request(keys)->mutable_query();
  k->mutable_node()->set_path("/section");
  k->set_include_keys(true);
  EXPECT_EQ(run(keys).payload(0).query().nodes_size(), 1);
}

// Without store_empty the removal still falls back to the default - what
// REST DELETE and every older sender rely on.
TEST_F(SettingsQueryTest, an_empty_value_without_store_empty_falls_back_to_the_default) {
  set_value("/section", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::Node *node = new_request(request)->mutable_update()->mutable_node();
  node->set_path("/section");
  node->set_key("key");
  run(request);

  PB::Settings::SettingsRequestMessage read;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(read)->mutable_query();
  q->mutable_node()->set_path("/section");
  q->mutable_node()->set_key("key");
  q->set_default_value("fallback");
  EXPECT_EQ(run(read).payload(0).query().node().value(), "fallback");
}

TEST_F(SettingsQueryTest, an_update_with_neither_key_nor_value_removes_the_path) {
  set_value("/section", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_update()->mutable_node()->set_path("/section");
  run(request);

  PB::Settings::SettingsRequestMessage read;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(read)->mutable_query();
  q->mutable_node()->set_path("/section");
  q->set_include_keys(true);
  EXPECT_EQ(run(read).payload(0).query().nodes_size(), 0);
}

TEST_F(SettingsQueryTest, a_path_query_lists_the_keys_underneath_it) {
  set_value("/section", "first", "1");
  set_value("/section", "second", "2");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(request)->mutable_query();
  q->mutable_node()->set_path("/section");
  q->set_include_keys(true);

  const PB::Settings::SettingsResponseMessage response = run(request);

  EXPECT_EQ(response.payload(0).query().nodes_size(), 2);
}

TEST_F(SettingsQueryTest, a_recursive_query_walks_into_sub_sections) {
  set_value("/section/child", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(request)->mutable_query();
  q->mutable_node()->set_path("/section");
  q->set_recursive(true);

  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_GT(response.payload(0).query().nodes_size(), 0);
  EXPECT_EQ(response.payload(0).query().nodes(0).path(), "/section/child");
}

TEST_F(SettingsQueryTest, a_trailing_slash_on_the_queried_path_is_ignored) {
  // recurse_find strips it; without that the child lookup would go looking
  // under "/section//child".
  set_value("/section", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(request)->mutable_query();
  q->mutable_node()->set_path("/section/");
  q->set_include_keys(true);

  EXPECT_EQ(run(request).payload(0).query().nodes_size(), 1);
}

TEST_F(SettingsQueryTest, a_sensitive_value_is_redacted_when_asked) {
  register_key("/section", "password", /*sensitive=*/true);
  set_value("/section", "password", "hunter2");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(request)->mutable_query();
  q->mutable_node()->set_path("/section");
  q->mutable_node()->set_key("password");
  q->set_redact_sensitive(true);

  EXPECT_EQ(run(request).payload(0).query().node().value(), "***");
}

TEST_F(SettingsQueryTest, a_sensitive_value_is_returned_when_redaction_is_off) {
  // The daemon itself has to be able to read the value it stored.
  register_key("/section", "password", /*sensitive=*/true);
  set_value("/section", "password", "hunter2");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(request)->mutable_query();
  q->mutable_node()->set_path("/section");
  q->mutable_node()->set_key("password");

  EXPECT_EQ(run(request).payload(0).query().node().value(), "hunter2");
}

TEST_F(SettingsQueryTest, an_ordinary_value_is_untouched_by_redaction) {
  register_key("/section", "key");
  set_value("/section", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Query *q = new_request(request)->mutable_query();
  q->mutable_node()->set_path("/section");
  q->mutable_node()->set_key("key");
  q->set_redact_sensitive(true);

  EXPECT_EQ(run(request).payload(0).query().node().value(), "value");
}

// ---------------------------------------------------------------------------
// Registration - what a module does at load time so its configuration shows up
// in the docs, the web UI and --add-defaults.
// ---------------------------------------------------------------------------

TEST_F(SettingsQueryTest, a_registered_key_is_reported_by_the_inventory) {
  register_key("/section", "key");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Inventory *inv = new_request(request)->mutable_inventory();
  inv->mutable_node()->set_path("/section");
  inv->mutable_node()->set_key("key");

  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload(0).inventory_size(), 1);
  EXPECT_EQ(response.payload(0).inventory(0).info().title(), "A key");
  EXPECT_EQ(response.payload(0).inventory(0).info().type(), "string");
}

TEST_F(SettingsQueryTest, an_inventory_of_a_path_lists_its_registered_keys) {
  register_key("/section", "key");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Inventory *inv = new_request(request)->mutable_inventory();
  inv->mutable_node()->set_path("/section");
  inv->set_fetch_keys(true);

  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_GE(response.payload(0).inventory_size(), 1);
  EXPECT_EQ(response.payload(0).inventory(0).node().key(), "key");
  EXPECT_EQ(response.payload(0).inventory(0).info().default_value(), "the-default");
}

// A default is shown to whoever may read the key descriptions, so the default
// of a key whose value is masked is masked too.
namespace {
std::string inventory_default(const PB::Settings::SettingsResponseMessage &response, const std::string &key) {
  for (const auto &i : response.payload(0).inventory()) {
    if (i.node().key() == key) return i.info().default_value();
  }
  return "<no such key>";
}
}  // namespace

TEST_F(SettingsQueryTest, the_default_of_a_sensitive_key_is_withheld_when_redacting) {
  register_key("/section", "password", /*sensitive=*/true);
  register_key("/section", "key");

  for (const bool recursive : {false, true}) {
    PB::Settings::SettingsRequestMessage request;
    PB::Settings::SettingsRequestMessage::Request::Inventory *inv = new_request(request)->mutable_inventory();
    inv->mutable_node()->set_path("/section");
    inv->set_fetch_keys(true);
    inv->set_recursive_fetch(recursive);
    inv->set_redact_sensitive(true);

    const PB::Settings::SettingsResponseMessage response = run(request);
    EXPECT_EQ(inventory_default(response, "password"), "") << "recursive=" << recursive;
    EXPECT_EQ(inventory_default(response, "key"), "the-default") << "recursive=" << recursive;
  }
}

TEST_F(SettingsQueryTest, the_default_of_a_key_masked_by_its_name_is_withheld_too) {
  // Not registered sensitive: masked because of what it is called.
  register_key("/section", "api token");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Inventory *inv = new_request(request)->mutable_inventory();
  inv->mutable_node()->set_path("/section");
  inv->set_fetch_keys(true);
  inv->set_redact_sensitive(true);

  EXPECT_EQ(inventory_default(run(request), "api token"), "");
}

TEST_F(SettingsQueryTest, the_default_of_a_sensitive_key_is_reported_when_redaction_is_off) {
  // --add-defaults and the reference docs read the registry as it is.
  register_key("/section", "password", /*sensitive=*/true);

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Inventory *inv = new_request(request)->mutable_inventory();
  inv->mutable_node()->set_path("/section");
  inv->set_fetch_keys(true);

  EXPECT_EQ(inventory_default(run(request), "password"), "the-default");
}

TEST_F(SettingsQueryTest, an_inventory_reports_keys_nobody_registered_too) {
  // Configuration in the file that no module claims still has to be visible,
  // otherwise the web UI silently drops whatever it does not understand.
  set_value("/section", "stray", "value");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Inventory *inv = new_request(request)->mutable_inventory();
  inv->mutable_node()->set_path("/section");
  inv->set_fetch_keys(true);

  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload(0).inventory_size(), 1);
  EXPECT_EQ(response.payload(0).inventory(0).node().key(), "stray");
  EXPECT_TRUE(response.payload(0).inventory(0).info().advanced()) << "unregistered keys are reported as advanced";
}

TEST_F(SettingsQueryTest, a_registered_path_is_reported_as_a_folder) {
  PB::Settings::SettingsRequestMessage reg_request;
  PB::Settings::SettingsRequestMessage::Request::Registration *reg = new_request(reg_request)->mutable_registration();
  reg->mutable_node()->set_path("/section");
  reg->mutable_info()->set_title("A section");
  reg->mutable_info()->set_description("Describes a section");
  run(reg_request);

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Inventory *inv = new_request(request)->mutable_inventory();
  inv->mutable_node()->set_path("/section");
  inv->set_fetch_paths(true);

  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload(0).inventory_size(), 1);
  EXPECT_EQ(response.payload(0).inventory(0).info().type(), "folder");
  EXPECT_EQ(response.payload(0).inventory(0).info().title(), "A section");
}

TEST_F(SettingsQueryTest, a_registered_template_is_reported_by_the_inventory) {
  PB::Settings::SettingsRequestMessage reg_request;
  PB::Settings::SettingsRequestMessage::Request::Registration *reg = new_request(reg_request)->mutable_registration();
  reg->mutable_node()->set_path("/section");
  reg->mutable_info()->set_title("A template");
  reg->set_fields(R"({"fields": []})");
  run(reg_request);

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Inventory *inv = new_request(request)->mutable_inventory();
  inv->set_fetch_templates(true);

  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload(0).inventory_size(), 1);
  EXPECT_EQ(response.payload(0).inventory(0).info().type(), "template");
  EXPECT_TRUE(response.payload(0).inventory(0).info().is_template());
}

TEST_F(SettingsQueryTest, malformed_template_fields_do_not_take_the_registration_down) {
  // The payload is whatever the module handed us; bad json is logged and the
  // rest of the template still registers.
  PB::Settings::SettingsRequestMessage reg_request;
  PB::Settings::SettingsRequestMessage::Request::Registration *reg = new_request(reg_request)->mutable_registration();
  reg->mutable_node()->set_path("/section");
  reg->mutable_info()->set_title("A template");
  reg->set_fields("{not json");

  const PB::Settings::SettingsResponseMessage response = run(reg_request);

  EXPECT_EQ(response.payload(0).result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
}

// ---------------------------------------------------------------------------
// Control - load and save.
// ---------------------------------------------------------------------------

TEST_F(SettingsQueryTest, save_writes_the_pending_changes_to_disk) {
  set_value("/section", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_control()->set_command(PB::Settings::Command::SAVE);
  run(request);

  EXPECT_NE(settings_test::read_file(ini_).find("value"), std::string::npos);
}

TEST_F(SettingsQueryTest, status_says_a_writable_store_can_be_saved) {
  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_status();
  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_FALSE(response.payload(0).status().read_only());
  EXPECT_TRUE(response.payload(0).status().pending_file().empty());
}

#ifndef WIN32
// The packaged Unix layout: the agent reads nsclient.ini through its group and
// may not write it. A save then has nowhere to go, so it is staged where the
// agent can write and the answer says how to install it.
// Nothing to write, so the read-only file is in nobody's way: a staged copy
// of it would change no key and still ask for an administrator.
TEST_F(SettingsQueryTest, save_on_a_read_only_store_with_nothing_to_save_stages_nothing) {
  if (::geteuid() == 0) GTEST_SKIP() << "needs an unprivileged account";
  ASSERT_EQ(0, ::chmod(ini_.string().c_str(), 0440));

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_control()->set_command(PB::Settings::Command::SAVE);
  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
  EXPECT_FALSE(response.payload(0).control().read_only());
  EXPECT_FALSE(boost::filesystem::exists(dir_.path() / "nsclient.ini.pending"));
}

TEST_F(SettingsQueryTest, save_on_a_read_only_store_stages_the_configuration_instead) {
  // Root writes through any mode, so there is nothing to observe as root.
  if (::geteuid() == 0) GTEST_SKIP() << "needs an unprivileged account";
  ASSERT_EQ(0, ::chmod(ini_.string().c_str(), 0440));
  const std::string staged = (dir_.path() / "nsclient.ini.pending").string();
  set_value("/section", "key", "value");

  {
    PB::Settings::SettingsRequestMessage request;
    new_request(request)->mutable_status();
    const PB::Settings::SettingsResponseMessage response = run(request);
    ASSERT_EQ(response.payload_size(), 1);
    EXPECT_TRUE(response.payload(0).status().read_only()) << "known before anything is saved";
    EXPECT_EQ(ini_.string(), response.payload(0).status().read_only_file());
    EXPECT_TRUE(response.payload(0).status().pending_file().empty());
  }

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_control()->set_command(PB::Settings::Command::SAVE);
  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).result().code(), PB::Common::Result_StatusCodeType_STATUS_ERROR);
  EXPECT_TRUE(response.payload(0).control().read_only());
  EXPECT_EQ(staged, response.payload(0).control().pending_file());
  EXPECT_NE(response.payload(0).result().message().find("--apply-pending"), std::string::npos) << response.payload(0).result().message();
  EXPECT_NE(settings_test::read_file(staged).find("value"), std::string::npos);
  EXPECT_EQ(settings_test::read_file(ini_).find("value"), std::string::npos) << "the store itself was not written";

  // Still unsaved, and the staged file is now reported for whoever looks next.
  PB::Settings::SettingsRequestMessage again;
  new_request(again)->mutable_status();
  const PB::Settings::SettingsResponseMessage status = run(again);
  EXPECT_TRUE(status.payload(0).status().has_changed());
  EXPECT_EQ(staged, status.payload(0).status().pending_file());

  // The administrator lets the agent write the file after all, and the next
  // save works: what was staged is older than the file now, and gone.
  ASSERT_EQ(0, ::chmod(ini_.string().c_str(), 0640));
  PB::Settings::SettingsRequestMessage save_again;
  new_request(save_again)->mutable_control()->set_command(PB::Settings::Command::SAVE);
  const PB::Settings::SettingsResponseMessage saved = run(save_again);
  EXPECT_EQ(saved.payload(0).result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
  EXPECT_NE(settings_test::read_file(ini_).find("value"), std::string::npos);
  EXPECT_FALSE(boost::filesystem::exists(staged));
  PB::Settings::SettingsRequestMessage last;
  new_request(last)->mutable_status();
  EXPECT_TRUE(run(last).payload(0).status().pending_file().empty());
}
#endif

// A SAVE names where the store is written, and nsclient.ini holds the NRPE and
// NSCA keys, the WEB password and every module's credentials. A remote target
// would publish, unredacted, what GET /api/v2/settings masks - to a host the
// caller picked. The request is behind settings.put, which can already rewrite
// the configuration, but not read the secrets back out of it.
TEST_F(SettingsQueryTest, save_refuses_a_remote_context) {
  for (const char *context : {"http://evil.example.com/nsclient.ini", "https://evil.example.com/nsclient.ini"}) {
    PB::Settings::SettingsRequestMessage request;
    auto *control = new_request(request)->mutable_control();
    control->set_command(PB::Settings::Command::SAVE);
    control->set_context(context);

    const PB::Settings::SettingsResponseMessage response = run(request);

    EXPECT_EQ(response.payload(0).result().code(), PB::Common::Result_StatusCodeType_STATUS_ERROR) << context;
    EXPECT_NE(response.payload(0).result().message().find("Refusing to save settings to a remote store"), std::string::npos)
        << response.payload(0).result().message();
  }
}

// ...and a LOAD is not refused for the same context. Importing a configuration
// is what the MSI's ImportConfig action and `nscp settings --migrate-from <url>`
// do, and refusing it here would take that away without removing a capability:
// settings.put can already write [/modules] and [/settings/external scripts] and
// reload. There is no server on the other end in this test, so the request fails
// - it just must not fail as a refusal.
TEST_F(SettingsQueryTest, load_does_not_refuse_a_remote_context) {
  PB::Settings::SettingsRequestMessage request;
  auto *control = new_request(request)->mutable_control();
  control->set_command(PB::Settings::Command::LOAD);
  control->set_context("https://config.example.com/nsclient.ini");

  const PB::Settings::SettingsResponseMessage response = run(request);

  EXPECT_EQ(response.payload(0).result().message().find("Refusing"), std::string::npos) << response.payload(0).result().message();
}

TEST_F(SettingsQueryTest, a_control_command_that_is_neither_load_nor_save_says_so) {
  // RELOAD is in the protocol but the handler only implements LOAD and SAVE.
  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_control()->set_command(PB::Settings::Command::RELOAD);

  EXPECT_EQ(run(request).payload(0).result().message(), "Unknown command");
}

// ---------------------------------------------------------------------------
// Diff - what an operator-facing "what am I about to save?" view is built on.
// ---------------------------------------------------------------------------

TEST_F(SettingsQueryTest, a_pending_write_shows_up_in_the_diff) {
  set_value("/section", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_diff();

  const PB::Settings::SettingsResponseMessage response = run(request);

  bool found = false;
  for (const auto &e : response.payload(0).diff().entries()) {
    if (e.path() == "/section" && e.key() == "key") {
      EXPECT_EQ(e.change_type(), PB::Settings::SettingsResponseMessage::Response::Diff::ADDED);
      EXPECT_EQ(e.new_value(), "value");
      found = true;
    }
  }
  EXPECT_TRUE(found);
}

TEST_F(SettingsQueryTest, the_diff_is_empty_once_the_changes_are_saved) {
  set_value("/section", "key", "value");

  PB::Settings::SettingsRequestMessage save;
  new_request(save)->mutable_control()->set_command(PB::Settings::Command::SAVE);
  run(save);

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_diff();

  EXPECT_EQ(run(request).payload(0).diff().entries_size(), 0);
}

TEST_F(SettingsQueryTest, a_diff_filter_keeps_only_the_requested_path) {
  set_value("/wanted", "key", "value");
  set_value("/unwanted", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_diff()->mutable_node()->set_path("/wanted");

  const PB::Settings::SettingsResponseMessage response = run(request);

  for (const auto &e : response.payload(0).diff().entries()) {
    EXPECT_EQ(e.path(), "/wanted") << "an unrelated path leaked past the filter";
  }
  EXPECT_GT(response.payload(0).diff().entries_size(), 0);
}

TEST_F(SettingsQueryTest, a_non_recursive_diff_filter_excludes_sub_paths) {
  set_value("/section/child", "key", "value");

  PB::Settings::SettingsRequestMessage unfiltered;
  new_request(unfiltered)->mutable_diff();
  ASSERT_GT(run(unfiltered).payload(0).diff().entries_size(), 0) << "the change is pending to begin with";

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_diff()->mutable_node()->set_path("/section");

  EXPECT_EQ(run(request).payload(0).diff().entries_size(), 0);
}

TEST_F(SettingsQueryTest, a_recursive_diff_filter_includes_sub_paths) {
  set_value("/section/child", "key", "value");

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Diff *diff = new_request(request)->mutable_diff();
  diff->mutable_node()->set_path("/section");
  diff->set_recursive(true);

  EXPECT_GT(run(request).payload(0).diff().entries_size(), 0);
}

TEST_F(SettingsQueryTest, a_recursive_diff_filter_does_not_match_a_mere_prefix) {
  // "/section" must not swallow "/section-other": the match is on path
  // segments, not characters.
  set_value("/section-other", "key", "value");

  PB::Settings::SettingsRequestMessage unfiltered;
  new_request(unfiltered)->mutable_diff();
  ASSERT_GT(run(unfiltered).payload(0).diff().entries_size(), 0) << "the change is pending to begin with";

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Diff *diff = new_request(request)->mutable_diff();
  diff->mutable_node()->set_path("/section");
  diff->set_recursive(true);

  EXPECT_EQ(run(request).payload(0).diff().entries_size(), 0);
}

TEST_F(SettingsQueryTest, a_sensitive_value_is_masked_in_the_diff) {
  register_key("/section", "password", /*sensitive=*/true);
  set_value("/section", "password", "hunter2");

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_diff();

  const PB::Settings::SettingsResponseMessage response = run(request);

  bool found = false;
  for (const auto &e : response.payload(0).diff().entries()) {
    if (e.key() != "password") continue;
    found = true;
    EXPECT_TRUE(e.is_sensitive());
    EXPECT_EQ(e.new_value(), "***");
  }
  EXPECT_TRUE(found);
}

TEST_F(SettingsQueryTest, a_removal_is_reported_as_removed) {
  set_value("/section", "key", "value");
  PB::Settings::SettingsRequestMessage save;
  new_request(save)->mutable_control()->set_command(PB::Settings::Command::SAVE);
  run(save);

  PB::Settings::SettingsRequestMessage remove;
  PB::Settings::Node *node = new_request(remove)->mutable_update()->mutable_node();
  node->set_path("/section");
  node->set_key("key");
  run(remove);

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_diff();

  const PB::Settings::SettingsResponseMessage response = run(request);

  bool found = false;
  for (const auto &e : response.payload(0).diff().entries()) {
    if (e.path() == "/section" && e.key() == "key") {
      EXPECT_EQ(e.change_type(), PB::Settings::SettingsResponseMessage::Response::Diff::REMOVED);
      EXPECT_EQ(e.old_value(), "value");
      found = true;
    }
  }
  EXPECT_TRUE(found);
}

// ---------------------------------------------------------------------------
// Validate - what the startup warning, `nscp settings --validate` and the
// REST /settings/problems endpoint report.
// ---------------------------------------------------------------------------

TEST_F(SettingsQueryTest, validate_reports_what_nothing_reads) {
  settings_test::write_file(ini_, "[/section]\ntimeout = 1\ntimout = 2\n[settings/section]\nkey = 3\n");
  settings_manager::get_settings()->clear_cache();
  register_key("/section", "timeout");

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_validate();
  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload_size(), 1);
  const auto &validate = response.payload(0).validate();
  ASSERT_EQ(validate.findings_size(), 2);
  typedef PB::Settings::SettingsResponseMessage::Response::Validate pb;
  EXPECT_EQ(validate.findings(0).kind(), pb::UNKNOWN_KEY);
  EXPECT_EQ(validate.findings(0).severity(), pb::WARNING);
  EXPECT_EQ(validate.findings(0).path(), "/section");
  EXPECT_EQ(validate.findings(0).key(), "timout");
  EXPECT_EQ(validate.findings(0).suggestion(), "timeout");
  EXPECT_EQ(validate.findings(1).kind(), pb::RELATIVE_PATH);
  EXPECT_EQ(validate.findings(1).suggestion(), "/settings/section");
  EXPECT_NE(validate.findings(1).source().find("settings.ini"), std::string::npos);
  EXPECT_FALSE(validate.findings(1).message().empty());
}

// ---------------------------------------------------------------------------
// Environment overrides (settings/settings_env.hpp)
// ---------------------------------------------------------------------------

namespace {
void override_with(settings::env_overlay::variables_type variables) {
  settings_manager::set_env_overlay(std::make_shared<const settings::env_overlay>(std::move(variables)));
}
}  // namespace

TEST_F(SettingsQueryTest, a_query_by_name_answers_with_the_environment_override) {
  set_value("/settings/section", "key", "from-the-file");
  override_with({{"NSCP_SETTINGS_SECTION_KEY", "from-the-environment"}});

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Query *query = new_request(request)->mutable_query();
  query->mutable_node()->set_path("/settings/section");
  query->mutable_node()->set_key("key");

  EXPECT_EQ(run(request).payload(0).query().node().value(), "from-the-environment");
}

TEST_F(SettingsQueryTest, an_overridden_key_the_store_does_not_have_is_still_answered_by_name) {
  override_with({{"NSCP_SETTINGS_SECTION_KEY", "from-the-environment"}});

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Query *query = new_request(request)->mutable_query();
  query->mutable_node()->set_path("/settings/section");
  query->mutable_node()->set_key("key");
  query->set_default_value("the-default");

  EXPECT_EQ(run(request).payload(0).query().node().value(), "from-the-environment");
}

TEST_F(SettingsQueryTest, the_inventory_names_the_variable_that_overrides_a_key) {
  register_key("/settings/section", "key");
  register_key("/settings/section", "other");
  override_with({{"NSCP_SETTINGS_SECTION_KEY", "from-the-environment"}});

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Inventory *inv = new_request(request)->mutable_inventory();
  inv->mutable_node()->set_path("/settings/section");
  inv->set_fetch_keys(true);

  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload(0).inventory_size(), 2);
  for (const auto &i : response.payload(0).inventory()) {
    if (i.node().key() == "key") {
      EXPECT_EQ(i.info().overridden_by(), "NSCP_SETTINGS_SECTION_KEY");
      EXPECT_EQ(i.node().value(), "from-the-environment");
    } else {
      EXPECT_EQ(i.info().overridden_by(), "");
    }
  }
}

TEST_F(SettingsQueryTest, the_recursive_inventory_names_the_variable_too) {
  register_key("/settings/section", "key");
  override_with({{"NSCP_SETTINGS_SECTION_KEY", "from-the-environment"}});

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Inventory *inv = new_request(request)->mutable_inventory();
  inv->mutable_node()->set_path("/settings");
  inv->set_recursive_fetch(true);
  inv->set_fetch_keys(true);

  const PB::Settings::SettingsResponseMessage response = run(request);

  bool found = false;
  for (const auto &i : response.payload(0).inventory()) {
    if (i.node().path() != "/settings/section" || i.node().key() != "key") continue;
    found = true;
    EXPECT_EQ(i.info().overridden_by(), "NSCP_SETTINGS_SECTION_KEY");
    EXPECT_EQ(i.node().value(), "from-the-environment");
  }
  EXPECT_TRUE(found);
}

TEST_F(SettingsQueryTest, an_overridden_secret_is_redacted_like_a_stored_one) {
  // The variable is named, its value is not: it goes through the same
  // masking as a value read from the file.
  register_key("/settings/section", "password", /*sensitive=*/true);
  override_with({{"NSCP_SETTINGS_SECTION_PASSWORD", "hunter2"}});

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::SettingsRequestMessage::Request::Inventory *inv = new_request(request)->mutable_inventory();
  inv->mutable_node()->set_path("/settings/section");
  inv->set_fetch_keys(true);
  inv->set_redact_sensitive(true);

  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload(0).inventory_size(), 1);
  EXPECT_EQ(response.payload(0).inventory(0).node().value(), "***");
  EXPECT_EQ(response.payload(0).inventory(0).info().overridden_by(), "NSCP_SETTINGS_SECTION_PASSWORD");
  EXPECT_EQ(response.SerializeAsString().find("hunter2"), std::string::npos);
}

TEST_F(SettingsQueryTest, an_update_of_an_overridden_key_is_refused_by_name) {
  // It would be stored, saved and change nothing that is read.
  set_value("/settings/section", "key", "from-the-file");
  override_with({{"NSCP_SETTINGS_SECTION_KEY", "from-the-environment"}});

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::Node *node = new_request(request)->mutable_update()->mutable_node();
  node->set_path("/settings/section");
  node->set_key("key");
  node->set_value("a-new-value");
  const PB::Settings::SettingsResponseMessage response = run(request);

  EXPECT_EQ(response.payload(0).result().code(), PB::Common::Result_StatusCodeType_STATUS_ERROR);
  EXPECT_NE(response.payload(0).result().message().find("NSCP_SETTINGS_SECTION_KEY"), std::string::npos) << response.payload(0).result().message();
  // Neither the refusal nor the store gives the variable's value away.
  EXPECT_EQ(response.payload(0).result().message().find("from-the-environment"), std::string::npos);
  EXPECT_EQ(settings_manager::get_settings()->get_stored_string("/settings/section", "key").value(), "from-the-file");
}

TEST_F(SettingsQueryTest, a_request_with_a_refused_update_changes_nothing) {
  // `nscp web install` sends its keys and a save as one request. With one of
  // them overridden it reported failure having stored and saved the others.
  override_with({{"NSCP_SETTINGS_SECTION_KEY", "from-the-environment"}});

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::Node *first = new_request(request)->mutable_update()->mutable_node();
  first->set_path("/settings/section");
  first->set_key("other");
  first->set_value("a-new-value");
  PB::Settings::Node *second = new_request(request)->mutable_update()->mutable_node();
  second->set_path("/settings/section");
  second->set_key("key");
  second->set_value("a-new-value");
  new_request(request)->mutable_control()->set_command(PB::Settings::Command::SAVE);
  const PB::Settings::SettingsResponseMessage response = run(request);

  ASSERT_EQ(response.payload_size(), 3);
  for (const auto &payload : response.payload()) {
    EXPECT_EQ(payload.result().code(), PB::Common::Result_StatusCodeType_STATUS_ERROR);
    EXPECT_NE(payload.result().message().find("NSCP_SETTINGS_SECTION_KEY"), std::string::npos) << payload.result().message();
  }
  EXPECT_FALSE(settings_manager::get_settings()->get_stored_string("/settings/section", "other"));
  EXPECT_FALSE(settings_manager::get_settings()->get_stored_string("/settings/section", "key"));
}

TEST_F(SettingsQueryTest, the_stored_value_of_an_overridden_key_can_still_be_removed) {
  // How a value left in the file from before the variable was set is cleaned
  // out; nothing that is read changes.
  set_value("/settings/section", "key", "from-the-file");
  override_with({{"NSCP_SETTINGS_SECTION_KEY", "from-the-environment"}});

  PB::Settings::SettingsRequestMessage request;
  PB::Settings::Node *node = new_request(request)->mutable_update()->mutable_node();
  node->set_path("/settings/section");
  node->set_key("key");
  const PB::Settings::SettingsResponseMessage response = run(request);

  EXPECT_EQ(response.payload(0).result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
  EXPECT_FALSE(settings_manager::get_settings()->get_stored_string("/settings/section", "key").has_value());
  EXPECT_EQ(settings_manager::get_settings()->get_string("/settings/section", "key", ""), "from-the-environment");
}

TEST_F(SettingsQueryTest, saving_does_not_write_an_environment_override_to_the_file) {
  set_value("/settings/section", "other", "saved");
  override_with({{"NSCP_SETTINGS_SECTION_KEY", "from-the-environment"}});
  ASSERT_EQ(settings_manager::get_settings()->get_string("/settings/section", "key", ""), "from-the-environment");

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_control()->set_command(PB::Settings::Command::SAVE);
  run(request);

  const std::string written = settings_test::read_file(ini_);
  EXPECT_NE(written.find("saved"), std::string::npos) << written;
  EXPECT_EQ(written.find("from-the-environment"), std::string::npos) << written;
}

TEST_F(SettingsQueryTest, validate_of_a_registered_configuration_is_empty) {
  settings_test::write_file(ini_, "[/section]\nkey = 1\n");
  settings_manager::get_settings()->clear_cache();
  register_key("/section", "key");

  PB::Settings::SettingsRequestMessage request;
  new_request(request)->mutable_validate();
  const PB::Settings::SettingsResponseMessage response = run(request);

  EXPECT_EQ(response.payload(0).validate().findings_size(), 0);
  EXPECT_EQ(response.payload(0).result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
}
