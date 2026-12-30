// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// client::cli_client, the verbs behind the `nscp test` prompt and the web
// console: what each one asks the core for and what it puts on screen. The
// core is a fake that answers from memory and records what it was asked; the
// module class around the prompt has its own suite.

#include <gtest/gtest.h>

#include <client/simple_client.hpp>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/diagnostics.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <nscapi/protobuf/facts.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <nscapi/protobuf/registry.hpp>
#include <nscapi/protobuf/settings.hpp>
#include <string>
#include <vector>

namespace {

typedef std::vector<std::string> strings;
typedef PB::Registry::RegistryResponseMessage::Response::Inventory inventory_type;

constexpr int kPluginId = 42;

// --- a core that answers from memory ----------------------------------------

struct fake_core_state {
  // The registry: an inventory request is answered with the items of its type,
  // and of its name when it has one.
  std::vector<inventory_type> items;
  // Set to make the registry refuse every request with this message.
  std::string registry_error;
  std::vector<PB::Registry::RegistryRequestMessage> registry;

  std::vector<PB::Settings::SettingsRequestMessage> settings;
  std::function<void(const PB::Settings::SettingsRequestMessage::Request &, PB::Settings::SettingsResponseMessage::Response &)> on_settings;

  std::vector<PB::Commands::QueryRequestMessage> queries;
  std::function<bool(const PB::Commands::QueryRequestMessage::Request &, PB::Commands::QueryResponseMessage &)> on_query;

  strings exec_targets;
  std::vector<PB::Commands::ExecuteRequestMessage> execs;
  std::function<bool(PB::Commands::ExecuteResponseMessage &)> on_exec;

  std::vector<PB::Facts::FactsRequestMessage::Request> facts;
  bool refresh_ok = true;
  std::vector<PB::Discovery::DiscoveryRequestMessage::Request> discovery;
  strings reloads;
};
fake_core_state g_core;

NSCAPI::errorReturn hand_back(const std::string &data, char **buffer, unsigned int *size) {
  *buffer = new char[data.size() + 1];
  std::memcpy(*buffer, data.c_str(), data.size() + 1);
  *size = static_cast<unsigned int>(data.size());
  return NSCAPI::api_return_codes::isSuccess;
}
void fake_destroy_buffer(char **buffer) {
  delete[] *buffer;
  *buffer = nullptr;
}

NSCAPI::errorReturn fake_registry_query(const char *data, const unsigned int len, char **buffer, unsigned int *size) {
  PB::Registry::RegistryRequestMessage request;
  if (!request.ParseFromArray(data, static_cast<int>(len))) return NSCAPI::api_return_codes::hasFailed;
  g_core.registry.push_back(request);
  PB::Registry::RegistryResponseMessage response;
  PB::Registry::RegistryResponseMessage::Response *payload = response.add_payload();
  if (!g_core.registry_error.empty()) {
    payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
    payload->mutable_result()->set_message(g_core.registry_error);
  } else if (request.payload(0).has_inventory()) {
    const PB::Registry::RegistryRequestMessage::Request::Inventory &wanted = request.payload(0).inventory();
    for (const inventory_type &item : g_core.items) {
      // As in the real registry, a name finds an alias too.
      const bool is_query = item.type() == PB::Registry::QUERY || item.type() == PB::Registry::QUERY_ALIAS;
      if (wanted.name().empty() ? item.type() == wanted.type(0) : (item.name() == wanted.name() && is_query)) payload->add_inventory()->CopyFrom(item);
    }
  }
  return hand_back(response.SerializeAsString(), buffer, size);
}
NSCAPI::errorReturn fake_settings_query(const char *data, const unsigned int len, char **buffer, unsigned int *size) {
  PB::Settings::SettingsRequestMessage request;
  if (!request.ParseFromArray(data, static_cast<int>(len))) return NSCAPI::api_return_codes::hasFailed;
  g_core.settings.push_back(request);
  PB::Settings::SettingsResponseMessage response;
  PB::Settings::SettingsResponseMessage::Response *payload = response.add_payload();
  if (g_core.on_settings) g_core.on_settings(request.payload(0), *payload);
  return hand_back(response.SerializeAsString(), buffer, size);
}
NSCAPI::nagiosReturn fake_inject(const char *data, const unsigned int len, char **buffer, unsigned int *size) {
  PB::Commands::QueryRequestMessage request;
  if (!request.ParseFromArray(data, static_cast<int>(len))) return NSCAPI::api_return_codes::hasFailed;
  g_core.queries.push_back(request);
  PB::Commands::QueryResponseMessage response;
  if (!g_core.on_query || !g_core.on_query(request.payload(0), response)) return NSCAPI::api_return_codes::hasFailed;
  return hand_back(response.SerializeAsString(), buffer, size);
}
NSCAPI::nagiosReturn fake_exec_command(const char *target, const char *data, const unsigned int len, char **buffer, unsigned int *size) {
  PB::Commands::ExecuteRequestMessage request;
  if (!request.ParseFromArray(data, static_cast<int>(len))) return NSCAPI::api_return_codes::hasFailed;
  g_core.exec_targets.emplace_back(target);
  g_core.execs.push_back(request);
  PB::Commands::ExecuteResponseMessage response;
  if (!g_core.on_exec || !g_core.on_exec(response)) return NSCAPI::api_return_codes::hasFailed;
  return hand_back(response.SerializeAsString(), buffer, size);
}
// Answers with an empty document; what matters is which path was asked for.
NSCAPI::errorReturn fake_facts_query(const char *data, const unsigned int len, char **buffer, unsigned int *size) {
  PB::Facts::FactsRequestMessage request;
  if (!request.ParseFromArray(data, static_cast<int>(len))) return NSCAPI::api_return_codes::hasFailed;
  g_core.facts.push_back(request.payload(0));
  if (request.payload(0).command() == PB::Facts::FactsRequestMessage::Request::REFRESH && !g_core.refresh_ok) return NSCAPI::api_return_codes::hasFailed;
  return hand_back(PB::Facts::FactsResponseMessage().SerializeAsString(), buffer, size);
}
NSCAPI::errorReturn fake_discovery_query(const char *data, const unsigned int len, char **buffer, unsigned int *size) {
  PB::Discovery::DiscoveryRequestMessage request;
  if (!request.ParseFromArray(data, static_cast<int>(len))) return NSCAPI::api_return_codes::hasFailed;
  g_core.discovery.push_back(request.payload(0));
  PB::Discovery::DiscoveryResponseMessage response;
  PB::Discovery::DiscoveryResponseMessage::Response *payload = response.add_payload();
  payload->set_found(true);
  payload->set_probe("services");
  payload->set_module("CheckSystem");
  PB::Discovery::Probe *probe = payload->add_probes();
  probe->set_name("services");
  probe->set_kind("list");
  probe->set_module("CheckSystem");
  return hand_back(response.SerializeAsString(), buffer, size);
}
NSCAPI::errorReturn fake_diagnostics_query(const char *, const unsigned int, char **buffer, unsigned int *size) {
  PB::Diagnostics::DiagnosticsResponseMessage response;
  response.add_payload()->set_enabled(false);
  return hand_back(response.SerializeAsString(), buffer, size);
}
NSCAPI::errorReturn fake_reload(const char *module) {
  g_core.reloads.emplace_back(module);
  return NSCAPI::api_return_codes::isSuccess;
}

nscapi::core_api::FUNPTR fake_loader(const char *name) {
  const std::string n = name;
  if (n == "NSAPIDestroyBuffer") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_destroy_buffer);
  if (n == "NSAPIRegistryQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_registry_query);
  if (n == "NSAPISettingsQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_settings_query);
  if (n == "NSAPIInject") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_inject);
  if (n == "NSAPIExecCommand") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_exec_command);
  if (n == "NSAPIFactsQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_facts_query);
  if (n == "NSAPIDiscoveryQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_discovery_query);
  if (n == "NSAPIDiagnosticsQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_diagnostics_query);
  if (n == "NSAPIReload") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_reload);
  return nullptr;
}

// Keeps what the prompt would print.
struct recording_handler : client::cli_handler {
  nscapi::core_wrapper core;
  strings output;

  recording_handler() { core.load_endpoints(&fake_loader); }
  void output_message(const std::string &msg) override { output.push_back(msg); }
  int get_plugin_id() const override { return kPluginId; }
  const nscapi::core_wrapper *get_core() const override { return &core; }
  void log_debug(std::string, std::string, int, std::string) const override {}
  void log_error(std::string, std::string, int, std::string) const override {}
};

class SimpleClientTest : public ::testing::Test {
 protected:
  std::shared_ptr<recording_handler> handler = std::make_shared<recording_handler>();
  client::cli_client client{handler};

  void SetUp() override { g_core = fake_core_state(); }

  // Everything one command prints.
  strings run_all(const std::string &command) {
    handler->output.clear();
    client.handle_command(command);
    return handler->output;
  }
  // The one message a command prints.
  std::string run(const std::string &command) {
    const strings out = run_all(command);
    EXPECT_EQ(out.size(), 1u) << command;
    return out.empty() ? "" : out.front();
  }

  static inventory_type &add_item(const PB::Registry::ItemType type, const std::string &name, const std::string &description) {
    g_core.items.emplace_back();
    inventory_type &item = g_core.items.back();
    item.set_type(type);
    item.set_name(name);
    item.mutable_info()->set_description(description);
    return item;
  }
  static void add_module(const std::string &name, const bool loaded, const bool enabled) {
    inventory_type &item = add_item(PB::Registry::MODULE, name, "About " + name);
    for (const auto &flag : {std::make_pair("loaded", loaded), std::make_pair("enabled", enabled)}) {
      PB::Common::KeyValue *kvp = item.mutable_info()->add_metadata();
      kvp->set_key(flag.first);
      kvp->set_value(flag.second ? "true" : "false");
    }
  }
  static void add_parameter(inventory_type &item, const std::string &name, const std::string &def, const std::string &description) {
    PB::Registry::ParameterDetail *p = item.mutable_parameters()->add_parameter();
    p->set_name(name);
    p->set_default_value(def);
    p->set_long_description(description);
  }
  static void add_field(inventory_type &item, const std::string &name, const std::string &description) {
    PB::Registry::FieldDetail *f = item.mutable_parameters()->add_fields();
    f->set_name(name);
    f->set_long_description(description);
  }
  // check_cpu with a parameter and two keywords, and an alias of it.
  static void add_check_and_alias() {
    inventory_type &check = add_item(PB::Registry::QUERY, "check_cpu", "Check the load.\nMore about it.");
    add_parameter(check, "warn", "load>80", "The warning filter\nin detail");
    add_parameter(check, "time", "", "The time to check");
    add_field(check, "load", "Average load");
    add_field(check, "convert()", "Convert a value");
    add_item(PB::Registry::QUERY_ALIAS, "alias_cpu", "Alias for: check_cpu warn=load>90");
  }
};

// --- help -------------------------------------------------------------------

TEST_F(SimpleClientTest, HelpListsEveryBuiltinCommand) {
  const std::string help = run("help");
  for (const client::command_info &c : client::builtin_commands()) {
    EXPECT_NE(help.find("\n\t" + c.name + (c.args.empty() ? "" : " " + c.args) + " "), std::string::npos) << c.name;
    EXPECT_NE(help.find("- " + c.description), std::string::npos) << c.name;
  }
}

// --- listings ---------------------------------------------------------------

TEST_F(SimpleClientTest, QueriesAndAliasesAreAlignedOneLineEach) {
  add_item(PB::Registry::QUERY, "check_a", "First line\nSecond line");
  add_item(PB::Registry::QUERY, "check_longer", "Other").mutable_info()->set_experimental(true);
  add_item(PB::Registry::QUERY_ALIAS, "an_alias", "Alias for: check_a");

  const std::string queries = "check_a                      First line\ncheck_longer (experimental)  Other";
  EXPECT_EQ(run("queries"), queries);
  EXPECT_EQ(run("commands"), queries);
  EXPECT_EQ(run("aliases"), "an_alias  Alias for: check_a");
  EXPECT_EQ(run("alias"), "an_alias  Alias for: check_a");
  EXPECT_EQ(run("list"), queries + "\nan_alias                     Alias for: check_a");
}

TEST_F(SimpleClientTest, AnEmptyOrFailedListingSaysSo) {
  for (const std::string command : {"queries", "aliases", "list"}) EXPECT_EQ(run(command), "Nothing found") << command;
  g_core.registry_error = "no registry";
  for (const std::string command : {"queries", "aliases", "list", "plugins", "desc x", "keywords x"}) {
    EXPECT_EQ(run(command), "Error: no registry") << command;
  }
}

TEST_F(SimpleClientTest, PluginsFiltersOnTheLoadedState) {
  add_module("Zeta", true, true);
  add_module("Alpha", false, true);
  add_module("Beta", true, false);

  EXPECT_EQ(run("plugins"), "[X]  Beta  About Beta\n[X]  Zeta  About Zeta");
  // The directory scan behind fetch_all is expensive, so only on request.
  EXPECT_FALSE(g_core.registry.back().payload(0).inventory().fetch_all());
  EXPECT_EQ(run("modules --loaded"), "[X]  Beta  About Beta\n[X]  Zeta  About Zeta");
  EXPECT_FALSE(g_core.registry.back().payload(0).inventory().fetch_all());

  EXPECT_EQ(run("plugins --unloaded"), "[ ]  Alpha  About Alpha");
  EXPECT_TRUE(g_core.registry.back().payload(0).inventory().fetch_all());
  EXPECT_EQ(run("plugins all"), "[ ]  Alpha  About Alpha\n[X]  Beta   About Beta\n[X]  Zeta   About Zeta");
  EXPECT_TRUE(g_core.registry.back().payload(0).inventory().fetch_all());

  EXPECT_EQ(run("plugins --bogus").find("Unknown option: --bogus"), 0u);
}

TEST_F(SimpleClientTest, NoPluginsSaysWhichQuestionCameBackEmpty) {
  EXPECT_EQ(run("plugins"), "No modules are loaded");
  EXPECT_EQ(run("plugins --unloaded"), "Every module in the module directory is loaded");
  EXPECT_EQ(run("plugins --all"), "No modules found");
}

// --- what a front-end completes from ----------------------------------------

TEST_F(SimpleClientTest, TheCompletionLookups) {
  add_check_and_alias();
  add_module("CheckSystem", true, false);

  strings names;
  for (const client::command_info &q : client.list_queries()) names.push_back(q.name);
  EXPECT_EQ(names, (strings{"check_cpu", "alias_cpu"}));

  const std::vector<client::module_info> modules = client.list_modules();
  ASSERT_EQ(modules.size(), 1u);
  EXPECT_EQ(modules[0].name, "CheckSystem");
  EXPECT_EQ(modules[0].description, "About CheckSystem");
  EXPECT_TRUE(modules[0].loaded);
  EXPECT_FALSE(modules[0].enabled);
  EXPECT_FALSE(g_core.registry.back().payload(0).inventory().fetch_all());
  EXPECT_EQ(client.list_all_modules().size(), 1u);
  EXPECT_TRUE(g_core.registry.back().payload(0).inventory().fetch_all());

  EXPECT_EQ(client.list_parameters("check_cpu"), (strings{"warn", "time"}));
  EXPECT_EQ(client.list_keywords("check_cpu"), (strings{"load", "convert()"}));
  // An alias has no keywords of its own; its filters use the target's.
  EXPECT_EQ(client.list_keywords("alias_cpu"), (strings{"load", "convert()"}));
}

TEST_F(SimpleClientTest, TheCompletionLookupsOfNothing) {
  EXPECT_TRUE(client.list_parameters("").empty());
  EXPECT_TRUE(client.list_keywords("").empty());
  EXPECT_TRUE(g_core.registry.empty()) << "an empty name would list every query";
  EXPECT_TRUE(client.list_parameters("check_gone").empty());
  EXPECT_TRUE(client.list_keywords("check_gone").empty());
}

// --- desc and keywords ------------------------------------------------------

TEST_F(SimpleClientTest, DescShowsTheParametersAndTheDefaults) {
  add_check_and_alias();
  g_core.on_query = [](const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage &response) {
    EXPECT_EQ(request.arguments(0), "show-default");
    response.add_payload()->add_lines()->set_message(" \"warn=load>80\" ");
    return true;
  };
  EXPECT_EQ(run("desc check_cpu"),
            "Command:      check_cpu\n"
            "Description:  Check the load.\n"
            "Default:      check_cpu \"warn=load>80\"\n\n"
            "More about it.\n\n"
            "Parameters:\n"
            "  NAME  DEFAULT  DESCRIPTION\n"
            "  warn  load>80  The warning filter\n"
            "  time           The time to check");
}

TEST_F(SimpleClientTest, DescOfAnAliasDescribesWhatItRuns) {
  add_check_and_alias();
  g_core.items[0].mutable_info()->set_experimental(true);
  const std::string out = run("desc alias_cpu");
  EXPECT_EQ(out.find("Command:      alias_cpu\nRuns:         check_cpu warn=load>90\nDescription:  Check the load.\nStatus:       Experimental"), 0u) << out;
  EXPECT_NE(out.find("Parameters (of check_cpu):"), std::string::npos) << out;
  EXPECT_EQ(out.find("Default:"), std::string::npos) << out;
}

TEST_F(SimpleClientTest, DescWithoutParametersOrCommand) {
  add_item(PB::Registry::QUERY, "check_ok", "Always ok");
  EXPECT_EQ(run("desc check_ok"), "Command:      check_ok\nDescription:  Always ok\n\nParameters:\n  (none)");
  EXPECT_EQ(run("desc check_gone"), "Command not found: check_gone");
}

TEST_F(SimpleClientTest, KeywordsOfACheckAndOfItsAlias) {
  add_check_and_alias();
  const std::string table = ":\n  KEYWORD    DESCRIPTION\n  load       Average load\n  convert()  Convert a value";
  EXPECT_EQ(run("keywords check_cpu"), "Filter keywords of check_cpu" + table);
  EXPECT_EQ(run("keywords alias_cpu"), "Filter keywords of check_cpu (via alias_cpu)" + table);

  add_item(PB::Registry::QUERY, "check_ok", "Always ok");
  EXPECT_EQ(run("keywords check_ok"), "check_ok has no filter keywords (it is not a filter based check)");
  EXPECT_EQ(run("keywords check_gone"), "Command not found: check_gone");
  EXPECT_EQ(run("keywords"), "Usage: keywords <query>");
}

// --- modules ----------------------------------------------------------------

TEST_F(SimpleClientTest, LoadAndUnloadAreControlRequests) {
  EXPECT_EQ(run("load CheckDisk"), "CheckDisk loaded successfully...");
  EXPECT_EQ(g_core.registry.back().payload(0).control().command(), PB::Registry::Command::LOAD);
  EXPECT_EQ(g_core.registry.back().payload(0).control().type(), PB::Registry::ItemType::MODULE);
  EXPECT_EQ(g_core.registry.back().payload(0).control().name(), "CheckDisk");

  EXPECT_EQ(run("unload CheckDisk"), "CheckDisk unloaded successfully...");
  EXPECT_EQ(g_core.registry.back().payload(0).control().command(), PB::Registry::Command::UNLOAD);
  EXPECT_EQ(g_core.registry.back().payload(0).control().name(), "CheckDisk");

  g_core.registry_error = "no such file";
  EXPECT_EQ(run("load CheckDisk"), "Failed to load module: no such file");
  EXPECT_EQ(run("unload CheckDisk"), "Failed to unload module: no such file");
}

TEST_F(SimpleClientTest, EnableAndDisableWriteTheConfigurationAndSaveIt) {
  for (const std::string verb : {"enable", "disable"}) {
    g_core.settings.clear();
    EXPECT_EQ(run(verb + " CheckDisk"), "CheckDisk " + verb + "d successfully...");
    ASSERT_EQ(g_core.settings.size(), 2u) << verb;
    const PB::Settings::Node &node = g_core.settings[0].payload(0).update().node();
    EXPECT_EQ(node.path(), "/modules");
    EXPECT_EQ(node.key(), "CheckDisk");
    EXPECT_EQ(node.value(), verb + "d");
    EXPECT_EQ(g_core.settings[1].payload(0).control().command(), PB::Settings::Command::SAVE);
  }
}

TEST_F(SimpleClientTest, AnEnableThatCouldNotBeSavedIsNotASuccess) {
  g_core.on_settings = [](const PB::Settings::SettingsRequestMessage::Request &request, PB::Settings::SettingsResponseMessage::Response &response) {
    if (!request.has_control()) return;
    response.mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
    response.mutable_result()->set_message("read only");
  };
  for (const std::string verb : {"enable", "disable"}) {
    const std::string out = run(verb + " CheckDisk");
    EXPECT_NE(out.find("read only"), std::string::npos) << out;
    EXPECT_EQ(out.find("successfully"), std::string::npos) << out;
  }
}

// What the core does when the store throws: the result still says OK, and only
// the message tells.
TEST_F(SimpleClientTest, AnEnableThatFailedWithOnlyAMessageIsNotASuccess) {
  bool fail_the_save = false;
  g_core.on_settings = [&](const PB::Settings::SettingsRequestMessage::Request &request, PB::Settings::SettingsResponseMessage::Response &response) {
    if (request.has_control() != fail_the_save) return;
    response.mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
    response.mutable_result()->set_message("Settings error: locked");
  };
  EXPECT_EQ(run("enable CheckDisk"), "Failed to enable CheckDisk: Settings error: locked");
  EXPECT_EQ(g_core.settings.size(), 1u) << "nothing to save when nothing was written";
  fail_the_save = true;
  EXPECT_EQ(run("disable CheckDisk"), "Failed to disable CheckDisk, the settings could not be saved: Settings error: locked");
}

TEST_F(SimpleClientTest, ReloadIsQueuedOnTheService) {
  EXPECT_TRUE(run_all("reload").empty());
  EXPECT_EQ(g_core.reloads, strings{"delayed,service"});
}

// --- settings ---------------------------------------------------------------

TEST_F(SimpleClientTest, SettingsPrintsTheConfiguredKeysWithSecretsMasked) {
  g_core.on_settings = [](const PB::Settings::SettingsRequestMessage::Request &request, PB::Settings::SettingsResponseMessage::Response &response) {
    EXPECT_TRUE(request.query().redact_sensitive());
    const std::vector<strings> nodes = {{"/a", "", ""}, {"/a", "port", "1"}, {"/b", "user", "me"}};
    for (const strings &n : nodes) {
      PB::Settings::Node *node = response.mutable_query()->add_nodes();
      node->set_path(n[0]);
      node->set_key(n[1]);
      node->set_value(n[2]);
    }
  };
  EXPECT_EQ(run("settings"), "/a/port=1\n/b/user=me");

  g_core.on_settings = [](const PB::Settings::SettingsRequestMessage::Request &, PB::Settings::SettingsResponseMessage::Response &response) {
    response.mutable_query();
  };
  EXPECT_EQ(run("settings"), "Nothing configured");

  g_core.on_settings = [](const PB::Settings::SettingsRequestMessage::Request &, PB::Settings::SettingsResponseMessage::Response &response) {
    response.mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
    response.mutable_result()->set_message("broken");
  };
  EXPECT_EQ(run("settings").find("ERROR: "), 0u);
}

// --- facts, discovery, diagnostics and metrics ------------------------------

TEST_F(SimpleClientTest, FactsReadsAPathAndGetReadsOneNamedLikeAVerb) {
  const auto asked = [this](const std::string &command) {
    g_core.facts.clear();
    run_all(command);
    strings out;
    for (const PB::Facts::FactsRequestMessage::Request &f : g_core.facts) {
      out.push_back((f.command() == PB::Facts::FactsRequestMessage::Request::REFRESH ? "refresh:" : "get:") + f.path());
    }
    return out;
  };
  EXPECT_EQ(asked("facts"), strings{"get:"});
  EXPECT_EQ(asked("facts storage.volumes"), strings{"get:storage.volumes"});
  EXPECT_EQ(asked("facts get list"), strings{"get:list"});
  EXPECT_EQ(asked("facts get"), strings{"get:get"});
  EXPECT_EQ(asked("facts refresh"), (strings{"refresh:", "get:"}));
}

TEST_F(SimpleClientTest, AFailedFactsRefreshStillShowsWhatThereIs) {
  g_core.refresh_ok = false;
  const strings out = run_all("facts refresh");
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(out[0].find("Could not refresh the inventory"), 0u);
}

// The switches are the bool keys of any section called facts.
TEST_F(SimpleClientTest, FactsListFindsTheSwitchesInTheSettings) {
  g_core.on_settings = [](const PB::Settings::SettingsRequestMessage::Request &request, PB::Settings::SettingsResponseMessage::Response &response) {
    EXPECT_TRUE(request.inventory().redact_sensitive());
    const std::vector<strings> keys = {{"/settings/system/facts", "os", "bool", "", "true"},
                                       {"/settings/disk/facts", "storage", "bool", "false", "true"},
                                       {"/settings/core/facts", "interval", "string", "", ""},
                                       {"/settings/other", "not_a_set", "bool", "true", "true"},
                                       {"facts", "too_short", "bool", "true", "true"}};
    for (const strings &k : keys) {
      PB::Settings::SettingsResponseMessage::Response::Inventory *entry = response.add_inventory();
      entry->mutable_node()->set_path(k[0]);
      entry->mutable_node()->set_key(k[1]);
      entry->mutable_info()->set_type(k[2]);
      entry->mutable_node()->set_value(k[3]);
      entry->mutable_info()->set_default_value(k[4]);
      entry->mutable_info()->add_plugin("ModuleA");
      entry->mutable_info()->add_plugin("ModuleB");
    }
  };
  const std::string out = run("facts list");
  const auto line_of = [&out](const std::string &section) {
    const std::string::size_type at = out.find(section);
    if (at == std::string::npos) return std::string();
    return out.substr(out.rfind('\n', at) + 1, at - out.rfind('\n', at) - 1);
  };
  EXPECT_NE(line_of("/settings/system/facts").find("enabled"), std::string::npos) << "unset reads as its default\n" << out;
  EXPECT_NE(line_of("/settings/disk/facts").find("disabled"), std::string::npos) << out;
  EXPECT_NE(line_of("/settings/disk/facts").find("ModuleA, ModuleB"), std::string::npos) << out;
  for (const std::string other : {"interval", "not_a_set", "too_short"}) EXPECT_EQ(out.find(other), std::string::npos) << other << "\n" << out;
}

TEST_F(SimpleClientTest, DiscoverListsOrRunsAProbe) {
  EXPECT_EQ(run("discover"), "Probes:\n  services (list, CheckSystem)");
  EXPECT_EQ(run("discover services"), "Probe: services (CheckSystem)\nRecords: 0");
  EXPECT_EQ(g_core.discovery.back().probe(), "services");
  EXPECT_EQ(g_core.discovery.back().module(), "");
  run("discover services CheckSystem");
  EXPECT_EQ(g_core.discovery.back().module(), "CheckSystem");

  const std::size_t before = g_core.discovery.size();
  EXPECT_EQ(run("discover a b c"), "Usage: discover [probe [module]]");
  EXPECT_EQ(g_core.discovery.size(), before);
}

TEST_F(SimpleClientTest, DiagnosticsRendersTheCoresAnswer) { EXPECT_EQ(run("diagnostics").find("Diagnostics are disabled"), 0u); }

TEST_F(SimpleClientTest, MetricsShowsWhatWasPushed) {
  EXPECT_TRUE(run_all("metrics").empty());
  PB::Metrics::MetricsMessage message;
  PB::Metrics::MetricsBundle *bundle = message.add_payload()->add_bundles();
  bundle->set_key("system");
  PB::Metrics::Metric *metric = bundle->add_value();
  metric->set_key("name");
  metric->mutable_string_value()->set_value("host");
  client.push_metrics(message);
  EXPECT_EQ(run_all("metrics"), strings{"system.name=host"});
  EXPECT_EQ(run_all("metrics system"), strings{"system.name=host"});
  EXPECT_TRUE(run_all("metrics disk").empty());
}

// --- exec -------------------------------------------------------------------

TEST_F(SimpleClientTest, ExecTellsAModulesCommandFromItsOptions) {
  g_core.on_exec = [](PB::Commands::ExecuteResponseMessage &response) {
    response.add_payload()->set_message("done");
    return true;
  };
  const auto sent = [] {
    const PB::Commands::ExecuteRequestMessage::Request &payload = g_core.execs.back().payload(0);
    strings out{g_core.exec_targets.back(), payload.command()};
    out.insert(out.end(), payload.arguments().begin(), payload.arguments().end());
    return out;
  };
  EXPECT_EQ(run("exec CheckExternalScripts list --json"), "done");
  EXPECT_EQ(sent(), (strings{"CheckExternalScripts", "list", "--json"}));
  // A dash first means there is no command: the module's default one.
  EXPECT_EQ(run("exec CheckSystem --list \"a b\""), "done");
  EXPECT_EQ(sent(), (strings{"CheckSystem", "", "--list", "a b"}));
}

TEST_F(SimpleClientTest, ExecWithoutAnAnswerOrAModule) {
  EXPECT_EQ(run("exec").find("Usage: exec <module>"), 0u);
  EXPECT_TRUE(g_core.execs.empty());
  EXPECT_EQ(run("exec Nope").find("Nope did not answer. Try `exec Nope help`"), 0u);
  EXPECT_EQ(run("exec Nope list").find("Nope did not answer the command 'list'."), 0u);
}

// --- anything else is a query -----------------------------------------------

TEST_F(SimpleClientTest, AnyOtherLineRunsAQuery) {
  g_core.on_query = [](const PB::Commands::QueryRequestMessage::Request &, PB::Commands::QueryResponseMessage &response) {
    PB::Commands::QueryResponseMessage::Response *payload = response.add_payload();
    payload->set_result(PB::Common::ResultCode::WARNING);
    PB::Commands::QueryResponseMessage::Response::Line *line = payload->add_lines();
    line->set_message("load is 5");
    PB::Common::PerformanceData *perf = line->add_perf();
    perf->set_alias("load");
    perf->mutable_float_value()->set_value(5);
    perf->mutable_float_value()->set_unit("%");
    payload->add_lines()->set_message("no perf");
    return true;
  };
  EXPECT_EQ(run_all("check_cpu \"filter=load > 1\" show-all"), (strings{"WARNING: load is 5", " Performance data: 'load'=5%", "WARNING: no perf"}));
  ASSERT_EQ(g_core.queries.size(), 1u);
  const PB::Commands::QueryRequestMessage::Request &request = g_core.queries[0].payload(0);
  EXPECT_EQ(request.command(), "check_cpu");
  EXPECT_EQ(strings(request.arguments().begin(), request.arguments().end()), (strings{"filter=load > 1", "show-all"}));
  EXPECT_EQ(g_core.queries[0].header().metadata(0).value(), std::to_string(kPluginId));
}

// These used to run the builtin, on what was left of the name.
TEST_F(SimpleClientTest, AQueryMayStartWithTheNameOfABuiltin) {
  const strings names = {"load_average", "unload_all", "enable_backup", "disabled_users", "describe", "metrics_age", "settings_age"};
  for (const std::string &name : names) run_all(name + " a=b");
  EXPECT_TRUE(g_core.settings.empty());
  EXPECT_TRUE(g_core.registry.empty());
  strings asked;
  for (const auto &query : g_core.queries) asked.push_back(query.payload(0).command());
  EXPECT_EQ(asked, names);
}

TEST_F(SimpleClientTest, AnEmptyLineDoesNothing) {
  EXPECT_TRUE(run_all("").empty());
  EXPECT_TRUE(g_core.queries.empty());
}

}  // namespace
