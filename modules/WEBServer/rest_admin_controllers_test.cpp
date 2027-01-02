// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The REST controllers that change or run something - settings, queries,
// modules, scripts and the two legacy ones - driven through handleRequest()
// like the read-only ones in rest_controllers_test.cpp. The core is a fake
// that records each request, so what is asserted is both the JSON the client
// reads and what the core was asked to do: above all that a refused request
// never reaches it.

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <boost/json.hpp>
#include <client/simple_client.hpp>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "legacy_command_controller.hpp"
#include "legacy_controller.hpp"
#include "modules_controller.hpp"
#include "query_controller.hpp"
#include "rest_controllers_test_support.hpp"
#include "scripts_controller.hpp"
#include "settings_controller.hpp"

using namespace rest_test;

namespace {
// What /console/exec handed to the console.
string_list g_console_commands;
}  // namespace

// The console behind /console/exec has a suite of its own
// (modules/CommandClient/simple_client_test.cpp); here only what reaches it
// matters, so this definition stands in for simple_client.cpp at link time.
void client::cli_client::handle_command(const std::string &command) { g_console_commands.push_back(command); }

namespace {

constexpr unsigned int kPluginId = 7;

std::string text(const json::value &value) { return value.as_string().c_str(); }

// --- /settings --------------------------------------------------------------

typedef PB::Settings::SettingsRequestMessage settings_request;
typedef PB::Settings::SettingsResponseMessage settings_response;

class SettingsControllerTest : public RestControllersTest {
 protected:
  settings_controller controller{2, session, &core, kPluginId};

  static void add_node(settings_response::Response &payload, const std::string &path, const std::string &key, const std::string &value = "") {
    PB::Settings::Node *node = payload.mutable_query()->add_nodes();
    node->set_path(path);
    node->set_key(key);
    node->set_value(value);
  }
  // Answer everything that is asked with this payload, once each as the core does.
  static void answer_with(const settings_response::Response &payload) {
    g_core.on_settings = [payload](const settings_request &request, settings_response &out) {
      for (int i = 0; i < request.payload_size(); ++i) out.add_payload()->CopyFrom(payload);
      return true;
    };
  }
  // The (path, key, value) of every update in a request, one string each.
  static string_list updates_of(const settings_request &request) {
    string_list out;
    for (const settings_request::Request &p : request.payload()) {
      out.push_back(p.update().node().path() + "|" + p.update().node().key() + "|" + p.update().node().value());
    }
    return out;
  }
};

TEST_F(SettingsControllerTest, EveryRouteNeedsItsGrant) {
  for (const std::string url : {"", "/descriptions", "/status", "/diff", "/problems"}) expect_forbidden(controller, "GET", "/api/v2/settings" + url);
  expect_forbidden(controller, "PUT", "/api/v2/settings/a");
  expect_forbidden(controller, "DELETE", "/api/v2/settings/a");
  expect_forbidden(controller, "POST", "/api/v2/settings/command");

  // Reading the settings is not enough to change them.
  grant("settings.get");
  expect_forbidden(controller, "PUT", "/api/v2/settings/a");
  expect_forbidden(controller, "DELETE", "/api/v2/settings/a");
  expect_forbidden(controller, "POST", "/api/v2/settings/command");
  EXPECT_TRUE(g_core.settings.empty());
  EXPECT_TRUE(g_core.reloads.empty());
}

TEST_F(SettingsControllerTest, GetListsTheKeysUnderAPathWithSecretsMasked) {
  grant("settings.get");
  settings_response::Response payload;
  add_node(payload, "/settings/a", "port", "8443");
  answer_with(payload);

  const auto response = send(controller, "GET", "/api/v2/settings/settings/a");
  EXPECT_EQ(response->getCode(), HTTP_OK);
  EXPECT_EQ(parse(*response), json::parse(R"([{"path":"/settings/a","key":"port","value":"8443"}])"));

  ASSERT_EQ(g_core.settings.size(), 1u);
  const settings_request::Request &asked = g_core.settings[0].payload(0);
  EXPECT_EQ(asked.plugin_id(), static_cast<int>(kPluginId));
  EXPECT_EQ(asked.query().node().path(), "/settings/a");
  EXPECT_TRUE(asked.query().recursive());
  EXPECT_TRUE(asked.query().include_keys());
  EXPECT_TRUE(asked.query().redact_sensitive());
}

TEST_F(SettingsControllerTest, GetReportsACoreThatCannotAnswer) {
  grant("settings.get");
  for (const std::string url : {"/a", "/descriptions/a", "/diff", "/problems"}) {
    EXPECT_EQ(send(controller, "GET", "/api/v2/settings" + url)->getCode(), HTTP_SERVER_ERROR) << url;
  }
  EXPECT_EQ(send(controller, "GET", "/api/v2/settings/status")->getCode(), HTTP_NOT_FOUND);

  // An answer without the part that was asked for is no answer either.
  answer_with(settings_response::Response());
  for (const std::string url : {"/a", "/diff", "/problems"}) {
    EXPECT_EQ(send(controller, "GET", "/api/v2/settings" + url)->getCode(), HTTP_SERVER_ERROR) << url;
  }
  EXPECT_EQ(send(controller, "GET", "/api/v2/settings/descriptions/a")->getCode(), HTTP_NOT_FOUND);
  EXPECT_EQ(send(controller, "GET", "/api/v2/settings/status")->getCode(), HTTP_NOT_FOUND);
}

TEST_F(SettingsControllerTest, DescriptionsMergeTheConfiguredValueWithTheDeclaration) {
  grant("settings.get");
  g_core.on_settings = [](const settings_request &request, settings_response &out) {
    settings_response::Response *payload = out.add_payload();
    if (request.payload(0).has_query()) {
      add_node(*payload, "/a", "port", "9000");
      add_node(*payload, "/a", "empty", "");
      return true;
    }
    for (const std::string key : {"port", "timeout"}) {
      settings_response::Response::Inventory *item = payload->add_inventory();
      item->mutable_node()->set_path("/a");
      item->mutable_node()->set_key(key);
      PB::Settings::Information *info = item->mutable_info();
      info->set_type("int");
      info->set_title("Title of " + key);
      info->set_description("About " + key);
      info->set_default_value("30");
      info->set_advanced(key == "timeout");
      info->add_plugin("WEBServer");
    }
    return true;
  };

  const json::value keys = parse(*send(controller, "GET", "/api/v2/settings/descriptions/a", "recursive=false&samples=true"));
  ASSERT_EQ(keys.as_array().size(), 2u);
  EXPECT_EQ(keys.at(0).at("key"), "port");
  EXPECT_EQ(keys.at(0).at("value"), "9000");
  EXPECT_EQ(keys.at(0).at("default_value"), "30");
  EXPECT_EQ(keys.at(0).at("type"), "int");
  EXPECT_EQ(keys.at(0).at("title"), "Title of port");
  EXPECT_EQ(keys.at(0).at("description"), "About port");
  EXPECT_EQ(keys.at(0).at("is_advanced_key"), false);
  EXPECT_EQ(keys.at(0).at("plugins"), json::parse(R"(["WEBServer"])"));
  // Not configured: what the module will read is the default.
  EXPECT_EQ(keys.at(1).at("value"), "30");
  EXPECT_EQ(keys.at(1).at("is_advanced_key"), true);

  ASSERT_EQ(g_core.settings.size(), 2u);
  const settings_request::Request::Inventory &inventory = g_core.settings[0].payload(0).inventory();
  EXPECT_EQ(inventory.node().path(), "/a");
  EXPECT_FALSE(inventory.recursive_fetch());
  EXPECT_TRUE(inventory.fetch_samples());
  EXPECT_TRUE(inventory.redact_sensitive());
  EXPECT_TRUE(g_core.settings[1].payload(0).query().redact_sensitive());
}


TEST_F(SettingsControllerTest, DescriptionsNameTheEnvironmentVariableThatOverridesAKey) {
  grant("settings.get");
  g_core.on_settings = [](const settings_request &request, settings_response &out) {
    settings_response::Response *payload = out.add_payload();
    if (request.payload(0).has_query()) {
      // The store holds `port` only; `hosts` exists in the environment alone.
      add_node(*payload, "/settings/a", "port", "9000");
      return true;
    }
    for (const std::string key : {"port", "hosts"}) {
      settings_response::Response::Inventory *item = payload->add_inventory();
      item->mutable_node()->set_path("/settings/a");
      item->mutable_node()->set_key(key);
      item->mutable_info()->set_default_value("the-default");
      if (key == "hosts") {
        item->mutable_node()->set_value("from-the-environment");
        item->mutable_info()->set_overridden_by("NSCP_SETTINGS_A_HOSTS");
      }
    }
    return true;
  };

  const json::value keys = parse(*send(controller, "GET", "/api/v2/settings/descriptions/settings/a"));
  ASSERT_EQ(keys.as_array().size(), 2u);
  EXPECT_EQ(keys.at(0).at("value"), "9000");
  EXPECT_EQ(keys.at(0).as_object().count("overridden_by"), 0u);
  // The value the inventory read by name, not the default the listing of
  // stored keys would leave it with.
  EXPECT_EQ(keys.at(1).at("value"), "from-the-environment");
  EXPECT_EQ(keys.at(1).at("overridden_by"), "NSCP_SETTINGS_A_HOSTS");
}

TEST_F(SettingsControllerTest, PutWritesOneKeyOrABatch) {
  grant("settings.put");
  answer_with(settings_response::Response());

  // The path of the URL is the default; an entry may name its own.
  EXPECT_EQ(parse(*send(controller, "PUT", "/api/v2/settings/a", "", R"({"key":"k","value":"v"})")), json::parse(R"({"status":"success","keys":1})"));
  EXPECT_EQ(updates_of(g_core.settings.at(0)), string_list{"/a|k|v"});

  const auto batch = send(controller, "PUT", "/api/v2/settings/a", "", R"([{"key":"k1","value":"v1"},{"path":"/b","key":"k2"}])");
  EXPECT_EQ(parse(*batch).at("keys"), 2);
  EXPECT_EQ(updates_of(g_core.settings.at(1)), (string_list{"/a|k1|v1", "/b|k2|"}));
}

TEST_F(SettingsControllerTest, PutRejectsWhatItCannotRead) {
  grant("settings.put");
  answer_with(settings_response::Response());
  // An update without a key would remove the whole path, so it is an error -
  // and one bad entry stops the batch before anything is written.
  for (const std::string body : {"", "not json", "12", "[12]", "{}", R"({"value":"v"})", R"({"key":12})", R"([{"key":"ok","value":"v"},{"value":"v"}])"}) {
    EXPECT_EQ(send(controller, "PUT", "/api/v2/settings/a", "", body)->getCode(), HTTP_BAD_REQUEST) << body;
  }
  EXPECT_TRUE(g_core.settings.empty());
}

TEST_F(SettingsControllerTest, DeleteRemovesOneKeyByQueryOrBody) {
  grant("settings.delete");
  answer_with(settings_response::Response());

  EXPECT_EQ(parse(*send(controller, "DELETE", "/api/v2/settings/a", "key=k")), json::parse(R"({"status":"success","keys":1,"recursive":true})"));
  ASSERT_EQ(g_core.settings.size(), 1u);
  EXPECT_EQ(updates_of(g_core.settings[0]), string_list{"/a|k|"});

  // The value is ignored: a delete never writes one.
  send(controller, "DELETE", "/api/v2/settings/a", "", R"([{"key":"k1","value":"kept?"},{"path":"/b","key":"k2"}])");
  ASSERT_EQ(g_core.settings.size(), 2u);
  EXPECT_EQ(updates_of(g_core.settings[1]), (string_list{"/a|k1|", "/b|k2|"}));
}

// Neither HTTP backend decodes the request target, so a section with a space
// reaches the controller as %20. Every route that takes a path from the URL
// must hand the store the decoded one, or /settings/external scripts/... can
// be neither read, described, written nor deleted over REST. '+' is a literal
// in a path, not a space.
TEST_F(SettingsControllerTest, APathFromTheUrlIsPercentDecoded) {
  grant("settings.get");
  grant("settings.put");
  grant("settings.delete");
  answer_with(settings_response::Response());
  const std::string encoded = "/settings/external%20scripts/alias";
  const std::string decoded = "/settings/external scripts/alias";

  send(controller, "GET", "/api/v2/settings" + encoded);
  ASSERT_EQ(g_core.settings.size(), 1u);
  EXPECT_EQ(g_core.settings[0].payload(0).query().node().path(), decoded);

  send(controller, "GET", "/api/v2/settings/descriptions" + encoded);
  ASSERT_GE(g_core.settings.size(), 2u);
  EXPECT_EQ(g_core.settings[1].payload(0).inventory().node().path(), decoded);

  g_core.settings.clear();
  EXPECT_EQ(send(controller, "PUT", "/api/v2/settings" + encoded, "", R"({"key":"cpu","value":"check_cpu"})")->getCode(), HTTP_OK);
  ASSERT_EQ(g_core.settings.size(), 1u);
  EXPECT_EQ(updates_of(g_core.settings[0]), string_list{decoded + "|cpu|check_cpu"});

  EXPECT_EQ(send(controller, "DELETE", "/api/v2/settings" + encoded, "key=cpu")->getCode(), HTTP_OK);
  ASSERT_EQ(g_core.settings.size(), 2u);
  EXPECT_EQ(updates_of(g_core.settings[1]), string_list{decoded + "|cpu|"});

  g_core.settings.clear();
  send(controller, "GET", "/api/v2/settings/settings/a+b");
  ASSERT_EQ(g_core.settings.size(), 1u);
  EXPECT_EQ(g_core.settings[0].payload(0).query().node().path(), "/settings/a+b");
}

// Decoding is the only way bytes a JSON body cannot carry reach the store. A
// path that is not UTF-8 would be refused by the protobuf string field it
// travels in, and a control character names no section: both are answered 400
// before the core is asked anything. An escaped '%' and UTF-8 are ordinary.
TEST_F(SettingsControllerTest, APathThatDecodesToInvalidBytesIsRefused) {
  grant("settings.get");
  grant("settings.put");
  grant("settings.delete");
  answer_with(settings_response::Response());

  for (const std::string bad : {"/settings/a%FFb", "/settings/a%00b", "/settings/a%0Ab", "/settings/a%7Fb", "/settings/%C3"}) {
    EXPECT_EQ(send(controller, "GET", "/api/v2/settings" + bad)->getCode(), HTTP_BAD_REQUEST) << bad;
    EXPECT_EQ(send(controller, "GET", "/api/v2/settings/descriptions" + bad)->getCode(), HTTP_BAD_REQUEST) << bad;
    EXPECT_EQ(send(controller, "PUT", "/api/v2/settings" + bad, "", R"({"key":"k","value":"v"})")->getCode(), HTTP_BAD_REQUEST) << bad;
    EXPECT_EQ(send(controller, "DELETE", "/api/v2/settings" + bad)->getCode(), HTTP_BAD_REQUEST) << bad;
  }
  EXPECT_TRUE(g_core.settings.empty());

  send(controller, "GET", "/api/v2/settings/settings/50%2541%20r%C3%A4k");
  ASSERT_EQ(g_core.settings.size(), 1u);
  EXPECT_EQ(g_core.settings[0].payload(0).query().node().path(), "/settings/50%41 r\xC3\xA4k");
}

TEST_F(SettingsControllerTest, DeletingAPathRemovesEverythingBelowItDeepestFirst) {
  grant("settings.delete");
  g_core.on_settings = [](const settings_request &request, settings_response &out) {
    if (!request.payload(0).has_query()) {
      for (int i = 0; i < request.payload_size(); ++i) out.add_payload();
      return true;
    }
    settings_response::Response *payload = out.add_payload();
    if (request.payload(0).query().include_keys()) {
      add_node(*payload, "/a", "k1");
      add_node(*payload, "/a/b/c", "k2");
    } else {
      add_node(*payload, "/a/b", "");
      add_node(*payload, "/a/b/c", "");
    }
    return true;
  };

  EXPECT_EQ(parse(*send(controller, "DELETE", "/api/v2/settings/a")).at("keys"), 5);
  ASSERT_EQ(g_core.settings.size(), 3u);
  EXPECT_EQ(updates_of(g_core.settings.back()), (string_list{"/a|k1|", "/a/b/c|k2|", "/a/b/c||", "/a/b||", "/a||"}));

  g_core.settings.clear();
  EXPECT_EQ(parse(*send(controller, "DELETE", "/api/v2/settings/a", "recursive=false")), json::parse(R"({"status":"success","keys":1,"recursive":false})"));
  ASSERT_EQ(g_core.settings.size(), 1u);
  EXPECT_EQ(updates_of(g_core.settings[0]), string_list{"/a||"});
}

// The core says OK with a message when a write failed, so the message alone has
// to make it a failure - also when only one update of a batch did.
TEST_F(SettingsControllerTest, AFailedUpdateIsNotASuccess) {
  grant("settings.put");
  grant("settings.delete");
  const std::string batch = R"([{"key":"k1","value":"v1"},{"key":"k2","value":"v2"}])";
  const auto expect_failure = [&](const std::string &reason) {
    for (const std::string verb : {"PUT", "DELETE"}) {
      const auto response = send(controller, verb, "/api/v2/settings/a", "", batch);
      EXPECT_EQ(response->getCode(), HTTP_SERVER_ERROR) << verb;
      EXPECT_EQ(response->getBody(), reason) << verb;
    }
  };

  expect_failure("Failed to update the settings");  // no answer at all

  g_core.on_settings = [](const settings_request &, settings_response &out) {
    out.add_payload();
    return true;
  };
  expect_failure("Failed to update the settings");  // one answer to two updates

  g_core.on_settings = [](const settings_request &, settings_response &out) {
    out.add_payload();
    out.add_payload()->mutable_result()->set_message("Settings error: locked");
    return true;
  };
  expect_failure("Settings error: locked");

  g_core.on_settings = [](const settings_request &, settings_response &out) {
    out.add_payload()->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
    out.add_payload();
    return true;
  };
  expect_failure("Failed to update the settings");
}

TEST_F(SettingsControllerTest, AnEmptyBatchChangesNothing) {
  grant("settings.put");
  EXPECT_EQ(parse(*send(controller, "PUT", "/api/v2/settings/a", "", "[]")), json::parse(R"({"status":"success","keys":0})"));
  EXPECT_TRUE(g_core.settings.empty());
}

TEST_F(SettingsControllerTest, DeleteNeedsATarget) {
  grant("settings.delete");
  EXPECT_EQ(send(controller, "DELETE", "/api/v2/settings")->getCode(), HTTP_BAD_REQUEST);
  for (const std::string body : {"{}", "[{}]", "[12]", "12", "not json"}) {
    EXPECT_EQ(send(controller, "DELETE", "/api/v2/settings", "", body)->getCode(), HTTP_BAD_REQUEST) << body;
  }
  EXPECT_TRUE(g_core.settings.empty());
}

TEST_F(SettingsControllerTest, ReloadIsQueuedAndSaysWhatToWaitFor) {
  grant("settings.put");
  settings_response::Response payload;
  payload.mutable_status()->set_reload_requested(4);
  answer_with(payload);
  EXPECT_EQ(parse(*send(controller, "POST", "/api/v2/settings/command", "", R"({"command":"reload"})")),
            json::parse(R"({"reload_generation":4,"status":"success"})"));
  EXPECT_EQ(g_core.reloads, string_list{"delayed,service"});

  g_core.reload_ok = false;
  EXPECT_EQ(send(controller, "POST", "/api/v2/settings/command", "", R"({"command":"reload"})")->getCode(), HTTP_SERVER_ERROR);
}

TEST_F(SettingsControllerTest, LoadAndSaveAreControlCommands) {
  grant("settings.put");
  answer_with(settings_response::Response());
  EXPECT_EQ(parse(*send(controller, "POST", "/api/v2/settings/command", "", R"({"command":"load"})")), json::parse(R"({"status":"success"})"));
  EXPECT_EQ(parse(*send(controller, "POST", "/api/v2/settings/command", "", R"({"command":"save"})")), json::parse(R"({"status":"success"})"));
  ASSERT_EQ(g_core.settings.size(), 2u);
  EXPECT_EQ(g_core.settings[0].payload(0).control().command(), PB::Settings::Command::LOAD);
  EXPECT_EQ(g_core.settings[1].payload(0).control().command(), PB::Settings::Command::SAVE);
}

// settings.save persists what is in memory - module changes a role may make -
// without the power to write keys, re-read the store or restart the agent.
TEST_F(SettingsControllerTest, SettingsSaveMaySaveAndNothingElse) {
  grant("settings.save");
  answer_with(settings_response::Response());
  EXPECT_EQ(parse(*send(controller, "POST", "/api/v2/settings/command", "", R"({"command":"save"})")), json::parse(R"({"status":"success"})"));
  ASSERT_EQ(g_core.settings.size(), 1u);
  EXPECT_EQ(g_core.settings[0].payload(0).control().command(), PB::Settings::Command::SAVE);

  for (const std::string command : {"load", "reload", "explode"}) {
    EXPECT_EQ(send(controller, "POST", "/api/v2/settings/command", "", R"({"command":")" + command + R"("})")->getCode(), HTTP_FORBIDDEN) << command;
  }
  expect_forbidden(controller, "PUT", "/api/v2/settings/a");
  expect_forbidden(controller, "DELETE", "/api/v2/settings/a");
  EXPECT_EQ(g_core.settings.size(), 1u);
  EXPECT_TRUE(g_core.reloads.empty());
}

// The core reports a store it could not write as a message on a result that
// still says OK, so the message alone has to make it a failure.
TEST_F(SettingsControllerTest, AFailedSaveIsNotASuccess) {
  grant("settings.put");
  const auto save = [this] { return send(controller, "POST", "/api/v2/settings/command", "", R"({"command":"save"})"); };

  EXPECT_EQ(save()->getCode(), HTTP_SERVER_ERROR) << "no answer at all";

  settings_response::Response payload;
  payload.mutable_result()->set_message("disk full");
  answer_with(payload);
  const auto with_message = save();
  EXPECT_EQ(with_message->getCode(), HTTP_SERVER_ERROR);
  EXPECT_EQ(with_message->getBody(), "disk full");

  payload.mutable_result()->clear_message();
  payload.mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
  answer_with(payload);
  EXPECT_EQ(save()->getBody(), "Failed to save the settings");
}

TEST_F(SettingsControllerTest, UnknownAndUnreadableCommands) {
  grant("settings.put");
  EXPECT_EQ(send(controller, "POST", "/api/v2/settings/command", "", R"({"command":"explode"})")->getCode(), HTTP_NOT_FOUND);
  for (const std::string body : {"", "[]", "{}", R"({"command":12})"}) {
    EXPECT_EQ(send(controller, "POST", "/api/v2/settings/command", "", body)->getCode(), HTTP_BAD_REQUEST) << body;
  }
  EXPECT_TRUE(g_core.settings.empty());
}

TEST_F(SettingsControllerTest, StatusReportsTheStoreAndTheLastReload) {
  grant("settings.get");
  settings_response::Response payload;
  settings_response::Response::Status *status = payload.mutable_status();
  status->set_context("ini://nsclient.ini");
  status->set_type("ini");
  status->set_has_changed(true);
  status->set_reload_generation(2);
  status->set_reload_requested(3);
  status->set_reload_finished(1234);
  status->set_reload_scope("service");
  status->set_reload_failed(true);
  status->add_reload_failed_modules("NRPEServer");
  status->add_reload_raced_modules("Scheduler");
  answer_with(payload);
  EXPECT_EQ(parse(*send(controller, "GET", "/api/v2/settings/status")), json::parse(R"({
    "context":"ini://nsclient.ini","type":"ini","has_changed":true,"writable":true,
    "reload":{"generation":2,"requested":3,"finished":1234,"scope":"service","success":false,"failed":["NRPEServer"],"raced":["Scheduler"]}})"));
}

TEST_F(SettingsControllerTest, DiffNamesEveryKindOfChange) {
  grant("settings.get");
  typedef settings_response::Response::Diff diff_type;
  settings_response::Response payload;
  for (const auto type : {diff_type::MODIFIED, diff_type::ADDED, diff_type::REMOVED, diff_type::PATH_ADDED, diff_type::PATH_REMOVED}) {
    diff_type::Entry *e = payload.mutable_diff()->add_entries();
    e->set_path("/a");
    e->set_key("k");
    e->set_old_value("old");
    e->set_new_value("new");
    e->set_change_type(type);
    e->set_is_sensitive(type == diff_type::ADDED);
  }
  answer_with(payload);

  const json::value out = parse(*send(controller, "GET", "/api/v2/settings/diff", "path=/a&recursive=false"));
  EXPECT_EQ(out.at("count"), 5);
  EXPECT_EQ(strings_of(out.at("entries"), "change_type"), (string_list{"modified", "added", "removed", "path_added", "path_removed"}));
  EXPECT_EQ(out.at("entries").at(1), json::parse(R"({"path":"/a","key":"k","old_value":"old","new_value":"new","change_type":"added","is_sensitive":true})"));
  EXPECT_EQ(g_core.settings.at(0).payload(0).diff().node().path(), "/a");
  EXPECT_FALSE(g_core.settings.at(0).payload(0).diff().recursive());
}

TEST_F(SettingsControllerTest, ProblemsNamesEveryKindOfFinding) {
  grant("settings.get");
  typedef settings_response::Response::Validate validate_type;
  settings_response::Response payload;
  for (const auto kind : {validate_type::ORPHAN_KEY, validate_type::RELATIVE_PATH, validate_type::UNKNOWN_PATH, validate_type::UNKNOWN_KEY,
                          validate_type::UNUSED_PATH, validate_type::UNUSED_KEY}) {
    validate_type::Finding *f = payload.mutable_validate()->add_findings();
    f->set_kind(kind);
    f->set_severity(kind == validate_type::UNKNOWN_KEY ? validate_type::WARNING : validate_type::INFO);
    f->set_source("nsclient.ini");
    f->set_path("/a");
    f->set_key("prot");
    f->set_suggestion("port");
    f->set_message("Unknown key");
  }
  answer_with(payload);

  const json::value out = parse(*send(controller, "GET", "/api/v2/settings/problems"));
  EXPECT_EQ(out.at("count"), 6);
  EXPECT_EQ(out.at("warnings"), 1);
  EXPECT_EQ(out.at("restricted"), false);
  EXPECT_EQ(strings_of(out.at("problems"), "kind"), (string_list{"orphan_key", "relative_path", "unknown_path", "unknown_key", "unused_path", "unused_key"}));
  EXPECT_EQ(out.at("problems").at(3), json::parse(R"({"kind":"unknown_key","severity":"warning","source":"nsclient.ini","path":"/a","key":"prot",
    "suggestion":"port","message":"Unknown key"})"));
}

// The web UI polls this from every page and reads a 403 as an expired session.
TEST_F(SettingsControllerTest, ProblemsAnswersALoggedInCallerWhoMayNotReadSettings) {
  grant("login.get");
  const auto response = send(controller, "GET", "/api/v2/settings/problems");
  EXPECT_EQ(response->getCode(), HTTP_OK);
  EXPECT_EQ(parse(*response), json::parse(R"({"problems":[],"count":0,"warnings":0,"restricted":true})"));
  EXPECT_TRUE(g_core.settings.empty());
}

TEST_F(SettingsControllerTest, ProblemsPassesOnTheReasonItFailed) {
  grant("settings.get");
  settings_response::Response payload;
  payload.mutable_validate();
  payload.mutable_result()->set_message("cannot read the file");
  answer_with(payload);
  const auto response = send(controller, "GET", "/api/v2/settings/problems");
  EXPECT_EQ(response->getCode(), HTTP_SERVER_ERROR);
  EXPECT_EQ(response->getBody(), "cannot read the file");
}

// --- registry helpers -------------------------------------------------------

typedef PB::Registry::RegistryRequestMessage registry_request;
typedef PB::Registry::RegistryResponseMessage registry_response;
typedef registry_response::Response::Inventory inventory_type;

void set_metadata(inventory_type &item, const std::string &key, const std::string &value) {
  PB::Common::KeyValue *kvp = item.mutable_info()->add_metadata();
  kvp->set_key(key);
  kvp->set_value(value);
}

inventory_type make_item(const std::string &name, const std::string &description = "") {
  inventory_type item;
  item.set_name(name);
  item.set_id(name);
  item.mutable_info()->set_title("Title of " + name);
  item.mutable_info()->set_description(description);
  return item;
}

// A registry holding these items: a named inventory request is answered with
// the ones of that name, an unnamed one with all of them, and a control
// request with `control_result`.
void serve_registry(const std::vector<inventory_type> &items,
                    const PB::Common::Result_StatusCodeType control_result = PB::Common::Result_StatusCodeType_STATUS_OK) {
  g_core.on_registry = [items, control_result](const registry_request &request, registry_response &out) {
    registry_response::Response *payload = out.add_payload();
    if (request.payload(0).has_control()) {
      payload->mutable_result()->set_code(control_result);
      return true;
    }
    const std::string &name = request.payload(0).inventory().name();
    for (const inventory_type &item : items) {
      if (name.empty() || name == item.name()) payload->add_inventory()->CopyFrom(item);
    }
    return true;
  };
}

std::string metadata_of(const PB::Common::Header &header, const std::string &key) {
  for (const PB::Common::KeyValue &kvp : header.metadata()) {
    if (kvp.key() == key) return kvp.value();
  }
  return "<none>";
}

// --- /queries ---------------------------------------------------------------

class QueryControllerTest : public RestControllersTest {
 protected:
  query_controller controller{2, session, &core, kPluginId};

  // Answer every query with this status and one line carrying performance data.
  static void serve_result(const PB::Common::ResultCode code) {
    g_core.on_query = [code](const PB::Commands::QueryRequestMessage &request, PB::Commands::QueryResponseMessage &out) {
      PB::Commands::QueryResponseMessage::Response *payload = out.add_payload();
      payload->set_command(request.payload(0).command());
      payload->set_result(code);
      PB::Commands::QueryResponseMessage::Response::Line *line = payload->add_lines();
      line->set_message("load is 5");
      PB::Common::PerformanceData *perf = line->add_perf();
      perf->set_alias("load");
      PB::Common::PerformanceData::FloatValue *value = perf->mutable_float_value();
      value->set_value(5);
      value->set_unit("%");
      value->mutable_warning()->set_value(80);
      value->mutable_critical()->set_value(90);
      return true;
    };
  }
  static string_list arguments_of(const PB::Commands::QueryRequestMessage &request) {
    return string_list(request.payload(0).arguments().begin(), request.payload(0).arguments().end());
  }
};

TEST_F(QueryControllerTest, EveryRouteNeedsItsGrant) {
  serve_result(PB::Common::ResultCode::OK);
  for (const std::string url : {"", "/check_cpu", "/check_cpu/help", "/check_cpu/commands/execute"}) {
    expect_forbidden(controller, "GET", "/api/v2/queries" + url);
  }
  // Seeing what there is does not allow running it.
  grant("queries.list");
  grant("queries.get");
  expect_forbidden(controller, "GET", "/api/v2/queries/check_cpu/commands/execute");
  EXPECT_TRUE(g_core.queries.empty());
}

TEST_F(QueryControllerTest, ListsTheQueries) {
  grant("queries.list");
  inventory_type item = make_item("check_cpu", "Check the CPU");
  item.mutable_info()->add_plugin("CheckSystem");
  item.mutable_info()->set_experimental(true);
  set_metadata(item, "k", "v");
  serve_registry({item, make_item("check_x")});

  const json::value queries = parse(*send(controller, "GET", "/api/v2/queries", "all=true"));
  ASSERT_EQ(queries.as_array().size(), 2u);
  EXPECT_EQ(queries.at(0), json::parse(R"({"name":"check_cpu","plugin":"CheckSystem","query_url":"https://agent:8443/api/v2/queries/check_cpu/",
    "title":"Title of check_cpu","metadata":{"k":"v"},"description":"Check the CPU","experimental":true})"));
  EXPECT_EQ(queries.at(1).as_object().if_contains("plugin"), nullptr);

  // fetch_all would make the core run every command on the box to list them,
  // whatever the caller asked for.
  EXPECT_FALSE(g_core.registry.at(0).payload(0).inventory().fetch_all());
}

TEST_F(QueryControllerTest, GetDescribesOneQuery) {
  grant("queries.get");
  inventory_type item = make_item("check_cpu", "Check the CPU");
  item.mutable_info()->add_plugin("CheckSystem");
  set_metadata(item, "k", "v");
  serve_registry({make_item("other"), item});
  EXPECT_EQ(parse(*send(controller, "GET", "/api/v2/queries/check_cpu")), json::parse(R"({"name":"check_cpu","plugin":"CheckSystem",
    "title":"Title of check_cpu","execute_url":"https://agent:8443/api/v2/queries/check_cpu/commands/execute",
    "execute_nagios_url":"https://agent:8443/api/v2/queries/check_cpu/commands/execute_nagios",
    "metadata":{"k":"v"},"description":"Check the CPU","experimental":false})"));
}

TEST_F(QueryControllerTest, HelpListsParametersAndKeywords) {
  grant("queries.get");
  inventory_type item = make_item("check_cpu");
  const std::vector<std::pair<PB::Common::DataType, std::string>> types = {
      {PB::Common::INT, "int"}, {PB::Common::STRING, "string"}, {PB::Common::FLOAT, "float"}, {PB::Common::BOOL, "bool"}, {PB::Common::LIST, "list"}};
  string_list expected;
  for (const auto &type : types) {
    PB::Registry::ParameterDetail *p = item.mutable_parameters()->add_parameter();
    p->set_name("p-" + type.second);
    p->set_default_value("d");
    p->set_required(true);
    p->set_content_type(type.first);
    p->set_short_description("short");
    p->set_long_description("long");
    expected.push_back(type.second);
  }
  PB::Registry::FieldDetail *f = item.mutable_parameters()->add_fields();
  f->set_name("convert()");
  f->set_short_description("s");
  f->set_long_description("l");
  serve_registry({item});

  const json::value help = parse(*send(controller, "GET", "/api/v2/queries/check_cpu/help"));
  EXPECT_EQ(help.at("name"), "check_cpu");
  EXPECT_EQ(help.at("keyword_source"), "check_cpu");
  EXPECT_EQ(strings_of(help.at("parameters"), "content_type"), expected);
  EXPECT_EQ(help.at("parameters").at(0), json::parse(R"({"name":"p-int","default_value":"d","required":true,"repeatable":false,"content_type":"int",
    "short_description":"short","long_description":"long"})"));
  EXPECT_EQ(help.at("fields"), json::parse(R"json([{"name":"convert()","short_description":"s","long_description":"l"}])json"));
  EXPECT_TRUE(g_core.registry.at(0).payload(0).inventory().fetch_all()) << "without it the core leaves the parameters out";
}

TEST_F(QueryControllerTest, HelpForAnAliasBorrowsTheTargetsVocabulary) {
  grant("queries.get");
  inventory_type target = make_item("check_cpu");
  target.mutable_parameters()->add_parameter()->set_name("filter");
  target.mutable_parameters()->add_fields()->set_name("load");
  serve_registry({target, make_item("alias_cpu", "Alias for: check_cpu warn=load>80"), make_item("other_name", "Alternative name for: check_cpu"),
                  make_item("dangling", "Alias for: check_gone")});

  for (const std::string alias : {"alias_cpu", "other_name"}) {
    const json::value help = parse(*send(controller, "GET", "/api/v2/queries/" + alias + "/help"));
    EXPECT_EQ(text(help.at("name")), alias);
    EXPECT_EQ(help.at("keyword_source"), "check_cpu");
    EXPECT_EQ(strings_of(help.at("parameters"), "name"), string_list{"filter"});
    EXPECT_EQ(strings_of(help.at("fields"), "name"), string_list{"load"});
  }

  const json::value dangling = parse(*send(controller, "GET", "/api/v2/queries/dangling/help"));
  EXPECT_EQ(dangling.at("keyword_source"), "dangling");
  EXPECT_TRUE(dangling.at("fields").as_array().empty());

  EXPECT_EQ(send(controller, "GET", "/api/v2/queries/check_gone/help")->getCode(), HTTP_NOT_FOUND);
}

TEST_F(QueryControllerTest, ExecuteRunsTheQueryAsTheCaller) {
  grant("queries.execute");
  serve_result(PB::Common::ResultCode::WARNING);
  const auto response = send(controller, "GET", "/api/v2/queries/check_cpu/commands/execute", "warn=load%3E80&show-all");
  EXPECT_EQ(response->getCode(), HTTP_OK);
  const json::value out = parse(*response);
  EXPECT_EQ(out.at("command"), "check_cpu");
  EXPECT_EQ(out.at("result"), 1);
  EXPECT_EQ(out.at("lines").at(0).at("message"), "load is 5");
  EXPECT_EQ(out.at("lines").at(0).at("perf").at("load").at("value").to_number<double>(), 5.0);
  EXPECT_EQ(out.at("lines").at(0).at("perf").at("load").at("unit"), "%");

  ASSERT_EQ(g_core.queries.size(), 1u);
  EXPECT_EQ(g_core.queries[0].payload(0).command(), "check_cpu");
  EXPECT_EQ(arguments_of(g_core.queries[0]), (string_list{"warn=load>80", "show-all"}));
  EXPECT_EQ(metadata_of(g_core.queries[0].header(), "nscp.caller_plugin_id"), "7");
  EXPECT_EQ(metadata_of(g_core.queries[0].header(), "nscp.principal"), "admin");
}

TEST_F(QueryControllerTest, ExecuteNagiosAnswersInNagiosTerms) {
  grant("queries.execute");
  serve_result(PB::Common::ResultCode::CRITICAL);
  const json::value out = parse(*send(controller, "GET", "/api/v2/queries/check_cpu/commands/execute_nagios", "a=b&c"));
  EXPECT_EQ(out, json::parse(R"({"command":"check_cpu","result":"CRITICAL","lines":[{"message":"load is 5","perf":"'load'=5%;80;90"}]})"));
  EXPECT_EQ(arguments_of(g_core.queries.at(0)), (string_list{"a=b", "c"}));
  EXPECT_EQ(metadata_of(g_core.queries.at(0).header(), "nscp.principal"), "admin");
}

// A probe that only looks at the HTTP status still learns the result.
TEST_F(QueryControllerTest, PlainTextPutsTheResultInTheHttpStatus) {
  grant("queries.execute");
  const std::vector<std::pair<PB::Common::ResultCode, int>> codes = {{PB::Common::ResultCode::OK, 200},
                                                                     {PB::Common::ResultCode::WARNING, 202},
                                                                     {PB::Common::ResultCode::CRITICAL, 500},
                                                                     {PB::Common::ResultCode::UNKNOWN, 503}};
  for (const auto &code : codes) {
    serve_result(code.first);
    Mongoose::Request request = make_request("GET", "/api/v2/queries/check_cpu/commands/execute", "a=b&c");
    request.get_headers()["Accept"] = "text/plain";
    const auto response = send(controller, request);
    EXPECT_EQ(response->getCode(), code.second);
    EXPECT_EQ(response->getBody(), "load is 5|'load'=5%;80;90\n");
    EXPECT_EQ(response->get_headers()["Content-Type"], "text/plain");
    EXPECT_EQ(arguments_of(g_core.queries.back()), (string_list{"a=b", "c"}));
  }
}

TEST_F(QueryControllerTest, TheNoArgumentsGrantRunsAQueryButCannotShapeIt) {
  grant("queries.execute.noargs");
  serve_result(PB::Common::ResultCode::OK);
  EXPECT_EQ(send(controller, "GET", "/api/v2/queries/check_cpu/commands/execute")->getCode(), HTTP_OK);
  EXPECT_EQ(g_core.queries.size(), 1u);

  for (const std::string query : {"warn=1", "show-all", "TOKEN=x"}) {
    EXPECT_EQ(send(controller, "GET", "/api/v2/queries/check_cpu/commands/execute", query)->getCode(), HTTP_FORBIDDEN) << query;
    EXPECT_EQ(send(controller, "GET", "/api/v2/queries/check_cpu/commands/execute_nagios", query)->getCode(), HTTP_FORBIDDEN) << query;
  }
  EXPECT_EQ(g_core.queries.size(), 1u) << "a refused query must not have run";
}

TEST_F(QueryControllerTest, AnUnknownVerbIsNotFound) {
  grant("queries.execute");
  EXPECT_EQ(send(controller, "GET", "/api/v2/queries/check_cpu/commands/explode")->getCode(), HTTP_NOT_FOUND);
  EXPECT_TRUE(g_core.queries.empty());
}

// --- /modules ---------------------------------------------------------------

class ModulesControllerTest : public RestControllersTest {
 protected:
  modules_controller controller{2, session, &core, kPluginId};
  modules_controller v1{1, session, &core, kPluginId};

  static inventory_type module_item(const std::string &name, const bool loaded, const bool enabled) {
    inventory_type item = make_item(name, "About " + name);
    set_metadata(item, "loaded", loaded ? "true" : "false");
    set_metadata(item, "enabled", enabled ? "true" : "false");
    set_metadata(item, "alias", "a");
    return item;
  }
  // The control command of the last request and the module it named.
  static std::pair<int, std::string> last_control() {
    const registry_request::Request &payload = g_core.registry.back().payload(0);
    return {static_cast<int>(payload.control().command()), payload.control().name()};
  }
  static std::size_t controls() {
    std::size_t count = 0;
    for (const registry_request &r : g_core.registry) count += r.payload(0).has_control() ? 1 : 0;
    return count;
  }
};

TEST_F(ModulesControllerTest, EveryRouteNeedsItsGrant) {
  serve_registry({module_item("CheckDisk", true, true)});
  expect_forbidden(controller, "GET", "/api/v2/modules");
  expect_forbidden(controller, "GET", "/api/v2/modules/CheckDisk");
  expect_forbidden(controller, "GET", "/api/v2/modules/CheckDisk/commands/load");
  expect_forbidden(controller, "PUT", "/api/v2/modules/CheckDisk");
  expect_forbidden(controller, "POST", "/api/v2/modules/CheckDisk");
  EXPECT_TRUE(g_core.registry.empty());
}

TEST_F(ModulesControllerTest, ListsTheModules) {
  grant("modules.list");
  serve_registry({module_item("CheckDisk", true, false)});
  EXPECT_EQ(parse(*send(controller, "GET", "/api/v2/modules")), json::parse(R"([{"name":"CheckDisk","id":"CheckDisk","title":"Title of CheckDisk",
    "loaded":true,"enabled":false,"module_url":"https://agent:8443/api/v1/modules/CheckDisk/","metadata":{"alias":"a"},
    "description":"About CheckDisk","experimental":false,"load_url":"https://agent:8443/api/v2/modules/CheckDisk/commands/load",
    "unload_url":"https://agent:8443/api/v2/modules/CheckDisk/commands/unload"}])"));
  EXPECT_FALSE(g_core.registry.at(0).payload(0).inventory().fetch_all());
  // Only on request: it makes the core scan the module directory.
  send(controller, "GET", "/api/v2/modules", "all=true");
  EXPECT_TRUE(g_core.registry.at(1).payload(0).inventory().fetch_all());
}

TEST_F(ModulesControllerTest, GetDescribesOneModule) {
  grant("modules.get");
  serve_registry({module_item("CheckDisk", false, true)});
  const json::value module = parse(*send(controller, "GET", "/api/v2/modules/CheckDisk"));
  EXPECT_EQ(module.at("name"), "CheckDisk");
  EXPECT_EQ(module.at("loaded"), false);
  EXPECT_EQ(module.at("enabled"), true);
  EXPECT_EQ(module.at("metadata"), json::parse(R"({"alias":"a"})"));
  EXPECT_EQ(module.at("disable_url"), "https://agent:8443/api/v2/modules/CheckDisk/commands/disable");
  EXPECT_EQ(send(controller, "GET", "/api/v2/modules/Nope")->getCode(), HTTP_NOT_FOUND);
}

TEST_F(ModulesControllerTest, AnUnsafeNameNeverReachesTheCore) {
  for (const std::string name : {"modules.get", "modules.put", "modules.post", "modules.load"}) grant(name);
  serve_registry({});
  for (const std::string name : {"..", "-rf", "a b", "a%2Fb", "C:evil"}) {
    const std::string url = "/api/v2/modules/" + name;
    EXPECT_EQ(send(controller, "GET", url)->getCode(), HTTP_BAD_REQUEST) << name;
    EXPECT_EQ(send(controller, "PUT", url, "", R"({"loaded":true})")->getCode(), HTTP_BAD_REQUEST) << name;
    EXPECT_EQ(send(controller, "POST", url, "", "zip")->getCode(), HTTP_BAD_REQUEST) << name;
  }
  EXPECT_TRUE(g_core.registry.empty());
}

TEST_F(ModulesControllerTest, EachCommandNeedsItsOwnGrant) {
  const std::vector<std::pair<std::string, int>> commands = {{"load", PB::Registry::Command::LOAD},
                                                             {"unload", PB::Registry::Command::UNLOAD},
                                                             {"enable", PB::Registry::Command::ENABLE},
                                                             {"disable", PB::Registry::Command::DISABLE}};
  serve_registry({});
  // `modules` lets the caller in; it does not allow any of the commands.
  grant("modules");
  for (const auto &command : commands) {
    EXPECT_EQ(send(controller, "GET", "/api/v2/modules/CheckDisk/commands/" + command.first)->getCode(), HTTP_FORBIDDEN) << command.first;
  }
  EXPECT_TRUE(g_core.registry.empty());

  for (const auto &command : commands) {
    grant("modules." + command.first);
    const auto response = send(controller, "GET", "/api/v2/modules/CheckDisk/commands/" + command.first);
    EXPECT_EQ(response->getCode(), HTTP_OK) << command.first;
    EXPECT_EQ(text(parse(*response).at("message")), "Success " + command.first + " CheckDisk");
    EXPECT_EQ(last_control(), std::make_pair(command.second, std::string("CheckDisk")));
    EXPECT_EQ(send(v1, "GET", "/api/v1/modules/CheckDisk/commands/" + command.first)->getBody(), "Success " + command.first + " CheckDisk");
  }
  EXPECT_EQ(send(controller, "GET", "/api/v2/modules/CheckDisk/commands/explode")->getCode(), HTTP_NOT_FOUND);
  EXPECT_EQ(send(controller, "GET", "/api/v2/modules/-rf/commands/load")->getCode(), HTTP_BAD_REQUEST);
}

TEST_F(ModulesControllerTest, ACommandThatFailsSaysSo) {
  grant("modules");
  grant("modules.load");
  const std::string v1_url = "/api/v1/modules/CheckDisk/commands/load", v2_url = "/api/v2/modules/CheckDisk/commands/load";

  serve_registry({}, PB::Common::Result_StatusCodeType_STATUS_WARNING);
  EXPECT_EQ(send(controller, "GET", v2_url)->getCode(), HTTP_OK);
  EXPECT_EQ(parse(*send(controller, "GET", v2_url)).at("message"), "Warning in load CheckDisk");
  EXPECT_EQ(send(v1, "GET", v1_url)->getBody(), "Warning in load CheckDisk");

  serve_registry({}, PB::Common::Result_StatusCodeType_STATUS_ERROR);
  EXPECT_EQ(send(controller, "GET", v2_url)->getCode(), HTTP_SERVER_ERROR);
  EXPECT_EQ(parse(*send(controller, "GET", v2_url)).at("message"), "Failed to load CheckDisk");
  EXPECT_EQ(send(v1, "GET", v1_url)->getCode(), HTTP_SERVER_ERROR);
}

TEST_F(ModulesControllerTest, PutMovesAModuleToTheStateAskedFor) {
  grant("modules.put");
  serve_registry({module_item("On", true, true), module_item("Off", false, true)});

  EXPECT_EQ(send(controller, "PUT", "/api/v2/modules/On", "", R"({"loaded":true})")->getBody(), "No change");
  EXPECT_EQ(send(controller, "PUT", "/api/v2/modules/Off", "", R"({"loaded":false})")->getBody(), "No change");
  // modules.put alone is not a way around the load and unload grants.
  EXPECT_EQ(send(controller, "PUT", "/api/v2/modules/On", "", R"({"loaded":false})")->getCode(), HTTP_FORBIDDEN);
  EXPECT_EQ(send(controller, "PUT", "/api/v2/modules/Off", "", R"({"loaded":true})")->getCode(), HTTP_FORBIDDEN);
  EXPECT_EQ(controls(), 0u);

  grant("modules.load");
  grant("modules.unload");
  EXPECT_EQ(send(controller, "PUT", "/api/v2/modules/Off", "", R"({"loaded":true})")->getCode(), HTTP_OK);
  EXPECT_EQ(last_control(), std::make_pair(static_cast<int>(PB::Registry::Command::LOAD), std::string("Off")));
  EXPECT_EQ(send(controller, "PUT", "/api/v2/modules/On", "", R"({"loaded":false})")->getCode(), HTTP_OK);
  EXPECT_EQ(last_control(), std::make_pair(static_cast<int>(PB::Registry::Command::UNLOAD), std::string("On")));
}

TEST_F(ModulesControllerTest, PutOfAModuleThatDoesNotExistIsNotFound) {
  grant("modules.put");
  grant("modules.load");
  grant("modules.unload");
  serve_registry({});
  for (const std::string body : {R"({"loaded":true})", R"({"loaded":false})"}) {
    const auto response = send(controller, "PUT", "/api/v2/modules/Nope", "", body);
    EXPECT_EQ(response->getCode(), HTTP_NOT_FOUND) << body;
    EXPECT_EQ(response->getBody(), "Module not found: Nope") << body;
  }
  EXPECT_EQ(controls(), 0u);

  g_core.on_registry = nullptr;
  EXPECT_EQ(send(controller, "PUT", "/api/v2/modules/Nope", "", R"({"loaded":true})")->getCode(), HTTP_SERVER_ERROR) << "no answer is not a no";
}

TEST_F(ModulesControllerTest, PutRejectsABodyItCannotRead) {
  grant("modules.put");
  serve_registry({});
  for (const std::string body : {"", "[]", "{}", R"({"loaded":"yes"})"}) {
    EXPECT_EQ(send(controller, "PUT", "/api/v2/modules/CheckDisk", "", body)->getCode(), HTTP_BAD_REQUEST) << body;
  }
  EXPECT_TRUE(g_core.registry.empty());
}

// A directory that is removed again when the test is done.
struct temp_dir {
  boost::filesystem::path path = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-rest-%%%%%%%%");
  temp_dir() { boost::filesystem::create_directories(path); }
  ~temp_dir() {
    boost::system::error_code ec;
    boost::filesystem::remove_all(path, ec);
  }
  bool empty() const { return boost::filesystem::is_empty(path); }
};

std::string read_file(const boost::filesystem::path &file) {
  std::ifstream in(file.string().c_str(), std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

TEST_F(ModulesControllerTest, PostStoresTheArchiveAndLoadsIt) {
  const temp_dir dir;
  grant("modules.post");
  serve_registry({});
  g_core.paths["${module-path}"] = dir.path.string();
  const std::string archive("PK\r\n\0binary", 11);
  EXPECT_EQ(send(controller, "POST", "/api/v2/modules/mymodule", "", archive)->getCode(), HTTP_OK);
  EXPECT_EQ(read_file(dir.path / "mymodule.zip"), archive);
  EXPECT_EQ(last_control(), std::make_pair(static_cast<int>(PB::Registry::Command::LOAD), std::string("mymodule")));
}

TEST_F(ModulesControllerTest, PostDoesNotLoadWhatItCouldNotStore) {
  const temp_dir dir;
  grant("modules.post");
  serve_registry({});
  g_core.paths["${module-path}"] = (dir.path / "missing").string();
  EXPECT_EQ(send(controller, "POST", "/api/v2/modules/mymodule", "", "zip")->getCode(), HTTP_BAD_REQUEST);
  EXPECT_TRUE(g_core.registry.empty());
}

// --- /scripts ---------------------------------------------------------------

class ScriptsControllerTest : public RestControllersTest {
 protected:
  scripts_controller controller{2, session, &core, kPluginId};

  static void serve_exec(const PB::Common::ResultCode code, const std::string &message, const int payloads = 1) {
    g_core.on_exec = [code, message, payloads](const exec_call &, PB::Commands::ExecuteResponseMessage &out) {
      for (int i = 0; i < payloads; ++i) {
        PB::Commands::ExecuteResponseMessage::Response *payload = out.add_payload();
        payload->set_result(code);
        payload->set_message(message);
      }
      return true;
    };
  }
  static string_list arguments_of(const exec_call &call) {
    return string_list(call.request.payload(0).arguments().begin(), call.request.payload(0).arguments().end());
  }
};

TEST_F(ScriptsControllerTest, EveryRouteNeedsItsGrant) {
  serve_exec(PB::Common::ResultCode::OK, "done");
  expect_forbidden(controller, "GET", "/api/v2/scripts");
  // `scripts` lets the caller in; each verb is granted per runtime.
  grant("scripts");
  grant("scripts.lists.PythonScript");
  grant("scripts.get.PythonScript");
  grant("scripts.add.PythonScript");
  grant("scripts.delete.PythonScript");
  EXPECT_EQ(send(controller, "GET", "/api/v2/scripts/ext")->getCode(), HTTP_FORBIDDEN);
  EXPECT_EQ(send(controller, "GET", "/api/v2/scripts/ext/a.sh")->getCode(), HTTP_FORBIDDEN);
  EXPECT_EQ(send(controller, "PUT", "/api/v2/scripts/ext/a.sh", "", "x")->getCode(), HTTP_FORBIDDEN);
  EXPECT_EQ(send(controller, "DELETE", "/api/v2/scripts/ext/a.sh")->getCode(), HTTP_FORBIDDEN);
  EXPECT_TRUE(g_core.execs.empty());
}

TEST_F(ScriptsControllerTest, ListsTheRuntimesThatAreLoaded) {
  grant("scripts.list.runtimes");
  serve_registry({make_item("CheckDisk"), make_item("PythonScript"), make_item("CheckExternalScripts"), make_item("LUAScript")});
  const json::value runtimes = parse(*send(controller, "GET", "/api/v2/scripts"));
  EXPECT_EQ(strings_of(runtimes, "name"), (string_list{"py", "ext", "lua"}));
  EXPECT_EQ(runtimes.at(0),
            json::parse(R"({"name":"py","module":"PythonScript","title":"Title of PythonScript","runtime_url":"https://agent:8443/api/v2/scripts/py"})"));
}

TEST_F(ScriptsControllerTest, EachRuntimeIsServedByItsModule) {
  grant("scripts");
  serve_exec(PB::Common::ResultCode::OK, "[]");
  const std::vector<std::pair<std::string, std::string>> runtimes = {{"ext", "CheckExternalScripts"}, {"py", "PythonScript"}, {"lua", "LUAScript"}};
  for (const auto &runtime : runtimes) {
    grant("scripts.lists." + runtime.second);
    for (const std::string &name : {runtime.first, runtime.second}) {
      EXPECT_EQ(send(controller, "GET", "/api/v2/scripts/" + name)->getBody(), "[]");
      EXPECT_EQ(g_core.execs.back().target, runtime.second);
      EXPECT_EQ(g_core.execs.back().request.payload(0).command(), "list");
      EXPECT_EQ(arguments_of(g_core.execs.back()), (string_list{"--json", "--query"}));
    }
  }
  send(controller, "GET", "/api/v2/scripts/ext", "all=true");
  EXPECT_EQ(arguments_of(g_core.execs.back()), string_list{"--json"});
}

// Whatever the role: an unknown runtime used to be passed on as the name of
// the module to run the command in.
TEST_F(ScriptsControllerTest, AnUnknownRuntimeOrUnsafeNameNeverReachesAModule) {
  grant("*");
  serve_exec(PB::Common::ResultCode::OK, "done");
  EXPECT_EQ(send(controller, "GET", "/api/v2/scripts/WEBServer")->getCode(), HTTP_BAD_REQUEST);
  for (const std::string url : {"/api/v2/scripts/WEBServer/a.sh", "/api/v2/scripts/ext/../../etc/passwd", "/api/v2/scripts/ext/-rf"}) {
    EXPECT_EQ(send(controller, "GET", url)->getCode(), HTTP_BAD_REQUEST) << url;
    EXPECT_EQ(send(controller, "PUT", url, "", "x")->getCode(), HTTP_BAD_REQUEST) << url;
    EXPECT_EQ(send(controller, "DELETE", url)->getCode(), HTTP_BAD_REQUEST) << url;
  }
  EXPECT_EQ(send(controller, "DELETE", "/api/v2/scripts//a.sh")->getCode(), HTTP_BAD_REQUEST);
  EXPECT_TRUE(g_core.execs.empty());
}

TEST_F(ScriptsControllerTest, ShowsAndDeletesAScript) {
  grant("scripts");
  grant("scripts.get.CheckExternalScripts");
  grant("scripts.delete.CheckExternalScripts");
  serve_exec(PB::Common::ResultCode::OK, "echo hello");

  EXPECT_EQ(send(controller, "GET", "/api/v2/scripts/ext/check.sh")->getBody(), "echo hello");
  EXPECT_EQ(g_core.execs.back().request.payload(0).command(), "show");
  EXPECT_EQ(arguments_of(g_core.execs.back()), (string_list{"--script", "check.sh"}));

  EXPECT_EQ(send(controller, "DELETE", "/api/v2/scripts/ext/check.sh")->getCode(), HTTP_OK);
  EXPECT_EQ(g_core.execs.back().request.payload(0).command(), "delete");
  EXPECT_EQ(arguments_of(g_core.execs.back()), (string_list{"--script", "check.sh"}));
}

TEST_F(ScriptsControllerTest, AddHandsTheModuleAStagedCopyAndCleansUp) {
  const temp_dir dir;
  grant("scripts");
  grant("scripts.add.CheckExternalScripts");
  g_core.paths["${temp}"] = dir.path.string();
  std::string staged;
  g_core.on_exec = [&staged](const exec_call &call, PB::Commands::ExecuteResponseMessage &out) {
    // Where the module would import it: it has to be there now.
    staged = read_file(arguments_of(call).at(3));
    out.add_payload()->set_message("Added check.sh");
    return true;
  };

  EXPECT_EQ(send(controller, "PUT", "/api/v2/scripts/ext/check.sh", "", "echo hello\n")->getBody(), "Added check.sh");
  EXPECT_EQ(staged, "echo hello\n");
  const string_list arguments = arguments_of(g_core.execs.at(0));
  ASSERT_EQ(arguments.size(), 5u);
  EXPECT_EQ(arguments[0], "--script");
  EXPECT_EQ(arguments[1], "check.sh");
  EXPECT_EQ(arguments[2], "--import");
  EXPECT_EQ(arguments[4], "--replace");
  EXPECT_TRUE(dir.empty()) << "the staged upload was left behind";

  serve_exec(PB::Common::ResultCode::CRITICAL, "no");
  EXPECT_EQ(send(controller, "PUT", "/api/v2/scripts/ext/check.sh", "", "x")->getCode(), HTTP_SERVER_ERROR);
  EXPECT_TRUE(dir.empty()) << "the staged upload was left behind by a failure";
}

TEST_F(ScriptsControllerTest, AnUploadThatCannotBeStagedIsNotAdded) {
  const temp_dir dir;
  grant("scripts");
  grant("scripts.add.CheckExternalScripts");
  g_core.paths["${temp}"] = (dir.path / "missing").string();
  EXPECT_EQ(send(controller, "PUT", "/api/v2/scripts/ext/check.sh", "", "x")->getCode(), HTTP_SERVER_ERROR);
  EXPECT_TRUE(g_core.execs.empty());
}

TEST_F(ScriptsControllerTest, AModuleThatDoesNotAnswerProperlyIsAnError) {
  grant("scripts");
  for (const std::string verb : {"lists", "get", "delete"}) grant("scripts." + verb + ".CheckExternalScripts");
  const auto expect_error = [this](const std::string &body) {
    for (const auto &response : {send(controller, "GET", "/api/v2/scripts/ext").release(), send(controller, "GET", "/api/v2/scripts/ext/a.sh").release(),
                                 send(controller, "DELETE", "/api/v2/scripts/ext/a.sh").release()}) {
      const std::unique_ptr<Mongoose::Response> owner(response);
      EXPECT_EQ(owner->getCode(), HTTP_SERVER_ERROR);
      EXPECT_EQ(owner->getBody(), body);
    }
  };
  expect_error("No response from module, is the module loaded?");
  serve_exec(PB::Common::ResultCode::OK, "x", 2);
  expect_error("Invalid response from module");
  serve_exec(PB::Common::ResultCode::CRITICAL, "not found");
  expect_error("Command returned errors: not found");
}

// --- legacy /query ----------------------------------------------------------

class LegacyCommandControllerTest : public RestControllersTest {
 protected:
  legacy_command_controller controller{session, &core, kPluginId, nullptr};
};

TEST_F(LegacyCommandControllerTest, NeedsTheLegacyGrant) {
  grant("queries.execute");
  expect_forbidden(controller, "GET", "/query/check_cpu");
  EXPECT_TRUE(g_core.queries.empty());
}

TEST_F(LegacyCommandControllerTest, NamesEveryResult) {
  grant("legacy");
  const std::vector<std::pair<PB::Common::ResultCode, std::string>> results = {{PB::Common::ResultCode::OK, "OK"},
                                                                               {PB::Common::ResultCode::WARNING, "WARNING"},
                                                                               {PB::Common::ResultCode::CRITICAL, "CRITICAL"},
                                                                               {PB::Common::ResultCode::UNKNOWN, "UNKNOWN"}};
  for (const auto &result : results) {
    g_core.on_query = [&result](const PB::Commands::QueryRequestMessage &, PB::Commands::QueryResponseMessage &out) {
      out.add_payload()->set_result(result.first);
      return true;
    };
    EXPECT_EQ(text(parse(*send(controller, "GET", "/query/check_cpu")).at("payload").at(0).at("result")), result.second);
  }
}

TEST_F(LegacyCommandControllerTest, RunsTheQueryAsTheCallerAndKeepsRangeThresholds) {
  grant("legacy");
  g_core.on_query = [](const PB::Commands::QueryRequestMessage &request, PB::Commands::QueryResponseMessage &out) {
    PB::Commands::QueryResponseMessage::Response *payload = out.add_payload();
    payload->set_command(request.payload(0).command());
    PB::Commands::QueryResponseMessage::Response::Line *line = payload->add_lines();
    line->set_message("ok");
    PB::Common::PerformanceData *range = line->add_perf();
    range->set_alias("range");
    range->mutable_float_value()->set_value(1.5);
    range->mutable_float_value()->set_unit("s");
    range->mutable_float_value()->set_warning_range("4:5");
    range->mutable_float_value()->set_critical_range("6:7");
    PB::Common::PerformanceData *plain = line->add_perf();
    plain->set_alias("plain");
    plain->mutable_float_value()->set_value(2.5);
    plain->mutable_float_value()->mutable_minimum()->set_value(0.5);
    plain->mutable_float_value()->mutable_maximum()->set_value(9.5);
    plain->mutable_float_value()->mutable_warning()->set_value(3.5);
    plain->mutable_float_value()->mutable_critical()->set_value(4.5);
    PB::Common::PerformanceData *text = line->add_perf();
    text->set_alias("text");
    text->mutable_string_value()->set_value("up");
    return true;
  };
  EXPECT_EQ(parse(*send(controller, "GET", "/query/check_cpu", "a=b&c")), json::parse(R"({"payload":[{"command":"check_cpu","result":"OK","lines":[
    {"message":"ok","perf":[
      {"alias":"range","float_value":{"value":1.5,"warning":"4:5","critical":"6:7","unit":"s"}},
      {"alias":"plain","float_value":{"value":2.5,"minimum":0.5,"maximum":9.5,"warning":3.5,"critical":4.5,"unit":""}},
      {"alias":"text","string_value":{"value":"up"}}]}]}]})"));

  const PB::Commands::QueryRequestMessage &request = g_core.queries.at(0);
  EXPECT_EQ(string_list(request.payload(0).arguments().begin(), request.payload(0).arguments().end()), (string_list{"a=b", "c"}));
  EXPECT_EQ(metadata_of(request.header(), "nscp.caller_plugin_id"), "7");
  EXPECT_EQ(metadata_of(request.header(), "nscp.principal"), "admin");
}

// --- the other legacy routes ------------------------------------------------

class LegacyControllerTest : public RestControllersTest {
 protected:
  std::shared_ptr<client::cli_client> console = std::make_shared<client::cli_client>(client::cli_handler_ptr());
  legacy_controller controller{session, &core, kPluginId, console};

  void SetUp() override {
    RestControllersTest::SetUp();
    g_console_commands.clear();
    session->set_legacy_query_auth_user_agents("old-poller");
  }

  // A request with no password header, from the given client.
  std::unique_ptr<Mongoose::Response> send_as(const std::string &user_agent, const std::string &url, const std::string &query,
                                              const std::string &ip = "127.0.0.1") {
    Mongoose::Request::headers_type headers;
    headers["User-Agent"] = user_agent;
    return send(controller, Mongoose::Request(ip, true, "GET", url, query, headers, ""));
  }
};

TEST_F(LegacyControllerTest, EveryRouteNeedsItsGrant) {
  expect_forbidden(controller, "GET", "/log/status");
  expect_forbidden(controller, "GET", "/log/messages");
  expect_forbidden(controller, "POST", "/log/reset");
  expect_forbidden(controller, "POST", "/core/reload");
  // Running console commands takes more than the legacy grant.
  grant("legacy");
  expect_forbidden(controller, "POST", "/console/exec");
  EXPECT_TRUE(g_core.reloads.empty());
  EXPECT_TRUE(g_console_commands.empty());
}

// A page an administrator happens to open can make their browser send a GET.
TEST_F(LegacyControllerTest, WhatChangesStateIsPostOnly) {
  grant("*");
  for (const std::string url : {"/log/reset", "/core/reload", "/console/exec"}) {
    EXPECT_FALSE(controller.handles("GET", url)) << url;
    EXPECT_TRUE(controller.handles("POST", url)) << url;
  }
}

TEST_F(LegacyControllerTest, ConsoleExecForwardsTheCommand) {
  grant("console.exec");
  EXPECT_EQ(parse(*send(controller, "POST", "/console/exec", "command=load%20CheckDisk")), json::parse(R"({"status":"ok"})"));
  send(controller, "POST", "/console/exec");
  EXPECT_EQ(g_console_commands, (string_list{"load CheckDisk", "help"}));
}

TEST_F(LegacyControllerTest, TheLogRoutesReadAndResetTheLog) {
  grant("legacy");
  error_handler_interface::log_entry e;
  e.type = "error";
  e.message = "a \"quoted\" message";
  e.file = "file.cpp";
  e.line = 7;
  e.date = "2026-01-02";
  session->add_log_message(true, e);

  // Not inside EXPECT_EQ: MSVC's preprocessor loses track of a raw string that
  // holds an escaped quote when it is a macro argument.
  const std::string status = R"({"status":{"count":1,"error":"a \"quoted\" message"}})";
  const std::string messages = R"({"log":{"data":[
    {"file":"file.cpp","line":7,"type":"error","date":"2026-01-02","message":"a \"quoted\" message"}],"pos":0}})";
  EXPECT_EQ(parse(*send(controller, "GET", "/log/status")), json::parse(status));
  EXPECT_EQ(parse(*send(controller, "GET", "/log/messages")), json::parse(messages));

  EXPECT_EQ(send(controller, "POST", "/log/reset")->getCode(), HTTP_OK);
  EXPECT_EQ(parse(*send(controller, "GET", "/log/status")), json::parse(R"({"status":{"count":0,"error":""}})"));
}

TEST_F(LegacyControllerTest, IsAliveSaysWhenAReloadWasAskedFor) {
  grant("legacy");
  // Anonymous on purpose: this is what a load balancer polls.
  EXPECT_EQ(parse(*send_as("", "/core/isalive", "")).at("status"), "ok");

  g_core.reload_ok = false;
  EXPECT_EQ(send(controller, "POST", "/core/reload")->getCode(), HTTP_SERVER_ERROR);
  EXPECT_EQ(parse(*send_as("", "/core/isalive", "")).at("status"), "ok");

  g_core.reload_ok = true;
  EXPECT_EQ(parse(*send(controller, "POST", "/core/reload")).at("status"), "reload");
  EXPECT_EQ(g_core.reloads, (string_list{"delayed,service", "delayed,service"}));
  EXPECT_EQ(parse(*send_as("", "/core/isalive", "")).at("status"), "reload");
}

TEST_F(LegacyControllerTest, PasswordInTheUrlIsGoneForEveryoneNotOnTheList) {
  grant("login.get");
  for (const std::string url : {"/auth/token", "/auth/logout"}) {
    const auto response = send_as("Mozilla/5.0", url, std::string("password=") + kPassword);
    EXPECT_EQ(response->getCode(), 410) << url;
    EXPECT_EQ(parse(*response).at("status"), "error") << url;
    EXPECT_EQ(response->get_headers().count("__TOKEN"), 0u) << url;
    EXPECT_EQ(send_as("old-poller/1.0", url, std::string("password=") + kPassword, "10.0.0.1")->getCode(), HTTP_FORBIDDEN) << url << " from another host";
  }
}

TEST_F(LegacyControllerTest, AListedClientGetsATokenItCanRevoke) {
  grant("login.get");
  grant("legacy");
  EXPECT_EQ(send_as("old-poller/1.0", "/auth/token", "password=wrong")->getCode(), HTTP_FORBIDDEN);

  const auto response = send_as("old-poller/1.0", "/auth/token", std::string("password=") + kPassword);
  EXPECT_EQ(response->getCode(), HTTP_OK);
  const std::string token = text(parse(*response).at("auth token"));
  EXPECT_FALSE(token.empty());
  EXPECT_EQ(response->get_headers()["__TOKEN"], token);

  const auto status_with_token = [this, &token] {
    Mongoose::Request::headers_type headers;
    headers["TOKEN"] = token;
    return send(controller, Mongoose::Request("127.0.0.1", true, "GET", "/log/status", "", headers, ""))->getCode();
  };
  EXPECT_EQ(status_with_token(), HTTP_OK);
  EXPECT_EQ(send_as("old-poller/1.0", "/auth/logout", "token=" + token)->getCode(), HTTP_OK);
  EXPECT_EQ(status_with_token(), HTTP_FORBIDDEN);
}

}  // namespace
