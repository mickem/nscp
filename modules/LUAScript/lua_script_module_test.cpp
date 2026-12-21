// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Unit tests for the LUAScript module class: the settings it registers, how
// configured scripts are found and loaded, what they register with the core,
// and how queries, command-line calls and submissions reach the functions a
// script registered.
//
// Loading a script runs its top-level code in an in-process Lua state - that
// is how a script registers its functions, whatever the load mode - so the
// tests that load one write a small script of their own to a temporary
// script root. Nothing starts a thread or touches the network, and no test
// depends on the scripts shipped in the repository. on_start only runs from
// startModule, which only the lifecycle test calls.

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <fstream>
#include <notification/metadata.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/test_helpers.hpp>
#include <string>
#include <utility>
#include <vector>

#include "LUAScript.h"

// Test binaries have no generated module glue, so the plugin singleton
// (normally provided by NSC_WRAP_DLL()) must be defined here.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

namespace {

const char *const kRoot = "/settings/lua";

// Registers one function of each kind the module dispatches to.
const char *const kScript = R"(
function test_query(command, args)
  return 'warning', command .. '::' .. table.concat(args, ','), "'value'=5"
end
function test_exec(command, args)
  return 'ok', 'exec ' .. table.concat(args, ',')
end
function test_submit(channel, command, result, msgs)
  return result == 'ok', 'got ' .. command .. ' ' .. result
end
local reg = Registry()
reg:simple_function('lua_test_query', test_query, 'A query from the test script')
reg:simple_cmdline('lua_test_exec', test_exec, 'A command from the test script')
reg:simple_subscription('lua_test_channel', test_submit, 'A channel from the test script')
)";

// A channel whose handler reports the fifth argument: the metadata table.
const char *const kMetaScript = R"(
function meta_submit(channel, command, result, msgs, meta)
  return true, meta.alias .. '|' .. meta.command .. '|' .. tostring(meta.source)
end
Registry():simple_subscription('lua_meta_channel', meta_submit, 'A channel that reports its metadata')
)";

typedef PB::Commands::QueryResponseMessage::Response query_response;

std::string message_of(const query_response &r) { return r.lines_size() > 0 ? r.lines(0).message() : std::string(); }

class LuaScriptModule : public ::testing::Test {
 protected:
  nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }

  void SetUp() override {
    core().reset();
    module_.set_id(42);
    root_ = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("lua-test-%%%%-%%%%");
    boost::filesystem::create_directories(root_ / "lua");
    core().set_setting(kRoot, "script root", root_.string());
  }
  void TearDown() override {
    module_.unloadModule();
    core().reset();
    boost::system::error_code ec;
    boost::filesystem::remove_all(root_, ec);
  }

  bool load(const NSCAPI::moduleLoadMode mode = NSCAPI::dontStart) { return module_.loadModuleEx("lua", mode); }

  void write_script(const std::string &name, const std::string &body) { std::ofstream((root_ / "lua" / name).string().c_str()) << body; }
  void scripts(const std::vector<std::pair<std::string, std::string> > &entries) { core().set_keys("lua/scripts", entries); }

  query_response query(const std::string &command, const std::vector<std::string> &args = {}) {
    PB::Commands::QueryRequestMessage request_message;
    PB::Commands::QueryRequestMessage::Request request;
    request.set_command(command);
    for (const std::string &a : args) request.add_arguments(a);
    query_response response;
    module_.query_fallback(request, &response, request_message);
    return response;
  }

  PB::Commands::ExecuteResponseMessage::Response exec(const std::string &command, const std::vector<std::string> &args, bool *handled = nullptr,
                                                      const int target = NSCAPI::target_module) {
    PB::Commands::ExecuteRequestMessage request_message;
    PB::Commands::ExecuteRequestMessage::Request request;
    request.set_command(command);
    for (const std::string &a : args) request.add_arguments(a);
    PB::Commands::ExecuteResponseMessage::Response response;
    const bool ret = module_.commandLineExec(target, request, &response, request_message);
    if (handled != nullptr) *handled = ret;
    return response;
  }

  boost::filesystem::path root_;
  nscapi::test_helpers::stdout_capture out_;
  LUAScript module_;
};

}  // namespace

// ============================================================================
// The settings contract
// ============================================================================

TEST_F(LuaScriptModule, LoadRegistersTheScriptsSectionAndTheSharedScriptRoot) {
  ASSERT_TRUE(load());

  const std::vector<std::string> &paths = core().registered_paths();
  EXPECT_NE(std::find(paths.begin(), paths.end(), std::string(kRoot) + "/scripts"), paths.end());
  EXPECT_TRUE(core().has_key("/settings/default", "script root"));
  EXPECT_EQ(core().default_for(kRoot, "script root"), "");
}

TEST_F(LuaScriptModule, WithoutScriptsNothingIsRegistered) {
  ASSERT_TRUE(load());

  EXPECT_TRUE(core().registered_commands().empty());
  EXPECT_TRUE(core().registered_channels().empty());
}

// ============================================================================
// Loading scripts
// ============================================================================

TEST_F(LuaScriptModule, AScriptRegistersItsFunctions) {
  write_script("test_mod.lua", kScript);
  scripts({{"test_mod", "test_mod"}});

  ASSERT_TRUE(load());
  EXPECT_TRUE(core().has_command("lua_test_query"));
  EXPECT_TRUE(core().has_channel("lua_test_channel"));
}

// The .lua extension may be left off, and a bare key names the script.
TEST_F(LuaScriptModule, AScriptIsFoundByNameUnderTheLuaFolder) {
  write_script("test_mod.lua", kScript);
  scripts({{"test_mod", ""}});

  ASSERT_TRUE(load());
  EXPECT_TRUE(core().has_command("lua_test_query"));
}

TEST_F(LuaScriptModule, AMissingScriptIsReportedAndTheOthersLoad) {
  write_script("test_mod.lua", kScript);
  scripts({{"gone", "no_such_script"}, {"test_mod", "test_mod"}});

  ASSERT_TRUE(load());
  EXPECT_TRUE(out_.contains("Failed to find script: no_such_script"));
  EXPECT_TRUE(core().has_command("lua_test_query"));
}

// One script that does not parse must not take the others down with it.
TEST_F(LuaScriptModule, AScriptThatDoesNotParseIsReportedAndTheOthersLoad) {
  write_script("broken.lua", "this is not lua (\n");
  write_script("test_mod.lua", kScript);
  scripts({{"broken", "broken"}, {"test_mod", "test_mod"}});

  ASSERT_TRUE(load());
  EXPECT_TRUE(core().has_command("lua_test_query"));
  EXPECT_TRUE(core().has_logged("broken")) << "the parse error names the script";
}

// A reload unloads the previous generation and retracts what the new one no
// longer registers.
TEST_F(LuaScriptModule, ReloadRetractsTheCommandsOfARemovedScript) {
  write_script("test_mod.lua", kScript);
  scripts({{"test_mod", "test_mod"}});
  ASSERT_TRUE(load());
  ASSERT_TRUE(core().has_command("lua_test_query"));

  scripts({});
  ASSERT_TRUE(load(NSCAPI::reloadStart));
  EXPECT_FALSE(core().has_command("lua_test_query"));
  EXPECT_EQ(message_of(query("lua_test_query")), "Failed to find command: lua_test_query");
}

TEST_F(LuaScriptModule, StartAndUnloadAreSafe) {
  write_script("test_mod.lua", kScript);
  scripts({{"test_mod", "test_mod"}});
  ASSERT_TRUE(load());

  EXPECT_TRUE(module_.startModule());
  EXPECT_TRUE(module_.unloadModule());
  EXPECT_EQ(message_of(query("lua_test_query")), "Module is not loaded");
  EXPECT_TRUE(module_.unloadModule());
}

// ============================================================================
// Dispatch into a script
// ============================================================================

TEST_F(LuaScriptModule, AQueryRunsTheScriptFunction) {
  write_script("test_mod.lua", kScript);
  scripts({{"test_mod", "test_mod"}});
  ASSERT_TRUE(load());

  const query_response r = query("lua_test_query", {"a", "b"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::WARNING);
  EXPECT_EQ(message_of(r), "lua_test_query::a,b");
  ASSERT_EQ(r.lines_size(), 1);
  ASSERT_EQ(r.lines(0).perf_size(), 1);
  EXPECT_EQ(r.lines(0).perf(0).alias(), "value");
}

// The binding against the stub core's in-memory store: what a script is handed
// for a key that is not there, what is refused before the core is asked, and
// that a write is there for the next read. The real store, a flush and a
// restart are tests/luascript-api.test.ts.
TEST_F(LuaScriptModule, AScriptReachesTheStorageBinding) {
  write_script("store.lua", R"(
function store_query(command, args)
  local st = Storage()
  local n = 0
  for _ in pairs(st:get_all('ctx')) do n = n + 1 end
  local bin_ok, bin_err = pcall(function() return st:set_string('ctx', 'key', '\xff') end)
  local short_ok, short_err = pcall(function() return st:get_string('ctx') end)
  return 'ok', st:get_string('ctx', 'key', 'fallback') .. '|[' .. st:get_string('ctx', 'key') .. ']|' .. n
    .. '|' .. tostring(st:set_string('ctx', 'key', 'value', true)) .. '|' .. st:get_string('ctx', 'key', 'fallback')
    .. '|' .. tostring(bin_ok) .. '|' .. tostring(bin_err)
    .. '|' .. tostring(short_ok) .. '|' .. tostring(short_err)
end
Registry():simple_function('lua_store_query', store_query, 'Storage from the test script')
)");
  scripts({{"store", "store"}});
  ASSERT_TRUE(load());

  const std::string message = message_of(query("lua_store_query"));
  EXPECT_EQ(message.rfind("fallback|[]|0|true|value|false|", 0), 0u) << message;
  EXPECT_NE(message.find("Storage holds UTF-8 text"), std::string::npos) << message;
  EXPECT_NE(message.find("|false|"), std::string::npos) << message;
  EXPECT_NE(message.find("Invalid syntax: get_string(context, key[, default])"), std::string::npos) << message;
}

// A store that cannot be read is an error in the script, not the default: the
// usual read-add-write would otherwise store its starting value over the
// real one. A write that was not stored is a false the script can act on.
TEST_F(LuaScriptModule, AFailingStoreIsNotTakenForAnEmptyOne) {
  write_script("store.lua", R"(
function store_query(command, args)
  local st = Storage()
  local get_ok, get_err = pcall(function() return st:get_string('ctx', 'runs', '0') end)
  local all_ok, all_err = pcall(function() return st:get_all('ctx') end)
  return 'ok', tostring(get_ok) .. '|' .. tostring(get_err) .. '|' .. tostring(all_ok) .. '|' .. (all_ok and type(all_err) or tostring(all_err))
    .. '|' .. tostring(st:set_string('ctx', 'runs', '1'))
end
Registry():simple_function('lua_store_query', store_query, 'Storage from the test script')
)");
  scripts({{"store", "store"}});
  ASSERT_TRUE(load());

  // Readable, and empty: the default, and no error.
  EXPECT_EQ(message_of(query("lua_store_query")), "true|0|true|table|true");

  core().fail_storage();
  const std::string message = message_of(query("lua_store_query"));
  EXPECT_EQ(message.rfind("false|", 0), 0u) << message;
  EXPECT_NE(message.find("Storage could not be read"), std::string::npos) << message;
  EXPECT_NE(message.find("|false|"), std::string::npos) << message;
  EXPECT_EQ(message.substr(message.size() - 6), "|false") << message;
}

// Every script the module loads shares the module's store, so the script is
// part of what an entry is stored under: two scripts that picked the same
// context and key each keep their own value.
TEST_F(LuaScriptModule, TwoScriptsUsingTheSameContextDoNotShareIt) {
  const std::string body = R"(
local function q(command, args)
  local st = Storage()
  if args[1] then st:set_string('state', 'who', args[1]) end
  return 'ok', st:get_string('state', 'who', 'unset')
end
Registry():simple_function('lua_store_NAME', q, 'Storage from the test script')
)";
  for (const std::string name : {"one", "two"}) {
    std::string script = body;
    script.replace(script.find("NAME"), 4, name);
    write_script(name + ".lua", script);
  }
  scripts({{"one", "one"}, {"two", "two"}});
  ASSERT_TRUE(load());

  EXPECT_EQ(message_of(query("lua_store_one", {"first"})), "first");
  EXPECT_EQ(message_of(query("lua_store_two")), "unset");
  EXPECT_EQ(message_of(query("lua_store_two", {"second"})), "second");
  EXPECT_EQ(message_of(query("lua_store_one")), "first");
}

// The core asks for a command's parameters with a lone help-pb; a simple
// function cannot tell that from a real call, so it is answered without
// running the script.
TEST_F(LuaScriptModule, HelpPbIsAnsweredWithoutRunningTheFunction) {
  write_script("test_mod.lua", kScript);
  scripts({{"test_mod", "test_mod"}});
  ASSERT_TRUE(load());

  const query_response r = query("lua_test_query", {"help-pb"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK);
  EXPECT_EQ(r.lines_size(), 0) << message_of(r);
  EXPECT_EQ(r.data(), "");
}

TEST_F(LuaScriptModule, AnUnknownQueryIsReported) {
  ASSERT_TRUE(load());

  const query_response r = query("no_such_function");
  EXPECT_EQ(r.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(message_of(r), "Failed to find command: no_such_function");
}

TEST_F(LuaScriptModule, ASubmissionReachesTheSubscribedFunction) {
  write_script("test_mod.lua", kScript);
  scripts({{"test_mod", "test_mod"}});
  ASSERT_TRUE(load());

  PB::Commands::QueryResponseMessage::Response payload;
  payload.set_command("check_cpu");
  payload.set_result(PB::Common::ResultCode::OK);
  payload.add_lines()->set_message("fine");
  PB::Commands::SubmitRequestMessage request_message;
  PB::Commands::SubmitResponseMessage::Response response;
  module_.handleNotification("lua_test_channel", payload, &response, request_message);

  EXPECT_EQ(response.result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
  EXPECT_EQ(response.result().message(), "got check_cpu ok");
}

// What the function returns first is whether the submission was accepted.
TEST_F(LuaScriptModule, ASubscribedFunctionCanRejectASubmission) {
  write_script("test_mod.lua", kScript);
  scripts({{"test_mod", "test_mod"}});
  ASSERT_TRUE(load());

  PB::Commands::QueryResponseMessage::Response payload;
  payload.set_command("check_cpu");
  payload.set_result(PB::Common::ResultCode::CRITICAL);
  PB::Commands::SubmitRequestMessage request_message;
  PB::Commands::SubmitResponseMessage::Response response;
  module_.handleNotification("lua_test_channel", payload, &response, request_message);

  EXPECT_NE(response.result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
  EXPECT_EQ(response.result().message(), "got check_cpu critical");
}

// Several schedules can run the same command; the Scheduler names each in the
// payload's alias, and the handler sees it in the fifth (metadata) argument.
TEST_F(LuaScriptModule, ASubscribedFunctionSeesTheAliasInItsMetadata) {
  write_script("meta_mod.lua", kMetaScript);
  scripts({{"meta_mod", "meta_mod"}});
  ASSERT_TRUE(load());

  PB::Commands::QueryResponseMessage::Response payload;
  payload.set_command("check_cpu");
  payload.set_alias("cpu_every_minute");
  payload.set_source("agent-1");
  payload.set_result(PB::Common::ResultCode::OK);
  PB::Commands::SubmitRequestMessage request_message;
  PB::Commands::SubmitResponseMessage::Response response;
  module_.handleNotification("lua_meta_channel", payload, &response, request_message);

  EXPECT_EQ(response.result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
  EXPECT_EQ(response.result().message(), "cpu_every_minute|check_cpu|agent-1");
}

TEST_F(LuaScriptModule, WithoutAnAliasTheMetadataAliasIsTheCommand) {
  write_script("meta_mod.lua", kMetaScript);
  scripts({{"meta_mod", "meta_mod"}});
  ASSERT_TRUE(load());

  PB::Commands::QueryResponseMessage::Response payload;
  payload.set_command("check_cpu");
  payload.set_result(PB::Common::ResultCode::OK);
  PB::Commands::SubmitRequestMessage request_message;
  PB::Commands::SubmitResponseMessage::Response response;
  module_.handleNotification("lua_meta_channel", payload, &response, request_message);

  EXPECT_EQ(response.result().message(), "check_cpu|check_cpu|nil") << "no source on the payload leaves the field out";
}

// A channel whose handler reports the change fields of its metadata.
const char *const kChangeScript = R"(
function change_submit(channel, command, result, msgs, meta)
  return true, tostring(meta.kind) .. '|' .. tostring(meta.previous) .. '|' .. tostring(meta.since) .. '|' .. tostring(meta.incident)
end
Registry():simple_subscription('lua_change_channel', change_submit, 'A channel that reports what changed')
)";

TEST_F(LuaScriptModule, TheMetadataCarriesWhatChangedWhenTheResultSaysSo) {
  write_script("change_mod.lua", kChangeScript);
  scripts({{"change_mod", "change_mod"}});
  ASSERT_TRUE(load());

  PB::Commands::QueryResponseMessage::Response payload;
  payload.set_command("check_cpu");
  payload.set_result(PB::Common::ResultCode::CRITICAL);
  PB::Commands::SubmitRequestMessage request_message;
  notification::metadata::write(*request_message.mutable_header(), "kind", "change");
  notification::metadata::write(*request_message.mutable_header(), "previous", "WARNING");
  notification::metadata::write(*request_message.mutable_header(), "since", "1797325200");
  notification::metadata::write(*request_message.mutable_header(), "incident", "0f3a");
  PB::Commands::SubmitResponseMessage::Response response;
  module_.handleNotification("lua_change_channel", payload, &response, request_message);
  EXPECT_EQ(response.result().message(), "change|WARNING|1797325200|0f3a");

  // A plain result has none of them.
  PB::Commands::SubmitResponseMessage::Response plain;
  module_.handleNotification("lua_change_channel", payload, &plain, PB::Commands::SubmitRequestMessage());
  EXPECT_EQ(plain.result().message(), "nil|nil|nil|nil");
}

// Anything that can submit to a channel can set these to anything, and a
// handler may put them in a subject: what cannot be the field is not handed
// over under its short name, whoever wrote it.
TEST_F(LuaScriptModule, AChangeFieldThatCannotBeIsNotHandedToTheHandler) {
  write_script("change_mod.lua", kChangeScript);
  scripts({{"change_mod", "change_mod"}});
  ASSERT_TRUE(load());

  PB::Commands::QueryResponseMessage::Response payload;
  payload.set_command("check_cpu");
  PB::Commands::SubmitRequestMessage request_message;
  notification::metadata::write(*request_message.mutable_header(), "kind", "catastrophe");
  notification::metadata::write(*request_message.mutable_header(), "previous", "OK");
  notification::metadata::write(*request_message.mutable_header(), "since", "yesterday");
  notification::metadata::write(*request_message.mutable_header(), "incident", "a\r\nBcc: someone@example.com");
  PB::Commands::SubmitResponseMessage::Response response;
  module_.handleNotification("lua_change_channel", payload, &response, request_message);
  EXPECT_EQ(response.result().message(), "nil|OK|nil|nil");
}

// A channel whose handler reports the header fields of its metadata.
const char *const kHeaderScript = R"(
function header_submit(channel, command, result, msgs, meta)
  local keys = {}
  for key, value in pairs(meta.metadata) do table.insert(keys, key .. '=' .. value) end
  table.sort(keys)
  return true, tostring(meta.target) .. '|' .. tostring(meta.sender) .. '|' .. table.concat(meta.tags, ',') .. '|' .. table.concat(keys, ',')
end
Registry():simple_subscription('lua_header_channel', header_submit, 'A channel that reports the header')
)";

TEST_F(LuaScriptModule, TheMetadataCarriesTheHeader) {
  write_script("header_mod.lua", kHeaderScript);
  scripts({{"header_mod", "header_mod"}});
  ASSERT_TRUE(load());

  PB::Commands::QueryResponseMessage::Response payload;
  payload.set_command("check_cpu");
  PB::Commands::SubmitRequestMessage request_message;
  PB::Common::Header *header = request_message.mutable_header();
  header->set_recipient_id("backup-nagios");
  header->set_sender_id("db01");
  header->add_tags("backup");
  header->add_tags("nightly");
  PB::Common::KeyValue *kv = header->add_metadata();
  kv->set_key("mycompany.ticket");
  kv->set_value("OPS-123");
  // Every key is there as it was set, also one that cannot be its field.
  notification::metadata::write(*header, "kind", "catastrophe");
  PB::Commands::SubmitResponseMessage::Response response;
  module_.handleNotification("lua_header_channel", payload, &response, request_message);
  EXPECT_EQ(response.result().message(), "backup-nagios|db01|backup,nightly|mycompany.ticket=OPS-123,nscp.notification.kind=catastrophe");

  // A plain result names no target and no sender; the two tables are there,
  // and empty, so a handler can walk them without asking first.
  PB::Commands::SubmitResponseMessage::Response plain;
  module_.handleNotification("lua_header_channel", payload, &plain, PB::Commands::SubmitRequestMessage());
  EXPECT_EQ(plain.result().message(), "nil|nil||");
}

// A script that submits a result, saying what it knows about it: the first
// argument picks the fields.
const char *const kSubmitScript = R"(
local fields = {
  all = {alias = 'nightly backup', source = 'db01', kind = 'problem', previous = 'OK', since = 1797325200, incident = 'backup-db01'},
  header = {target = 'backup-nagios', sender = 'db01', tags = {'backup', 'nightly'},
            metadata = {['mycompany.ticket'] = 'OPS-123', ['mycompany.attempt'] = 3}},
  short = {kind = 'problem', metadata = {['nscp.notification.kind'] = 'recovery', ['nscp.notification.previous'] = 'OK'}},
  hosts = {target = 'backup-nagios', sender = 'db01', hosts = {
    ['backup-nagios'] = {address = 'nsca://10.0.0.5:5667', protocol = 'nsca', comment = 'the backup site', tags = {'dr'},
                         metadata = {encryption = 'aes256', timeout = 30}},
    db01 = {host = 'db01.example.com'},
  }},
  none = {},
  unknown = {colour = 'red'},
  kind = {kind = 'catastrophe'},
  previous = {previous = 'fine'},
  since = {since = 'yesterday'},
  incident = {incident = 'a b'},
  linebreak = {alias = 'backup\r\nBcc: someone@example.com'},
  nul = {alias = 'backup\0'},
  numbered = {'problem'},
  boolean = {kind = true},
  fraction = {since = 1797325200.5},
  huge = {since = 1e300},
  tags = {tags = 'backup'},
  tagnames = {tags = {first = 'backup'}},
  tagvalue = {tags = {'backup', {}}},
  metadata = {metadata = 'ticket'},
  metakey = {metadata = {'OPS-123'}},
  metavalue = {metadata = {['mycompany.ticket'] = true}},
  metabreak = {metadata = {['mycompany.ticket'] = 'OPS\n123'}},
  emptytarget = {target = ''},
  hostlist = {hosts = {{address = 'nsca://10.0.0.5'}}},
  hoststring = {hosts = 'backup-nagios'},
  hostentry = {hosts = {['backup-nagios'] = 'nsca://10.0.0.5'}},
  hostfield = {hosts = {['backup-nagios'] = {port = 5667}}},
  hostbreak = {hosts = {['backup-nagios'] = {address = 'nsca://10.0.0.5\r\n'}}},
  hostmeta = {hosts = {['backup-nagios'] = {metadata = {password = true}}}},
}
function submit_query(command, args)
  local core = Core()
  local ok, why
  if args[1] == 'plain' then
    ok, why = core:simple_submit('NSCA', 'check_backup', 'critical', 'Backup failed', '')
  elseif args[1] == 'string' then
    ok, why = core:simple_submit('NSCA', 'check_backup', 'critical', 'Backup failed', '', 'problem')
  else
    ok, why = core:simple_submit('NSCA', 'check_backup', 'critical', 'Backup failed', '', fields[args[1]])
  end
  return 'ok', tostring(ok) .. ' ' .. tostring(why)
end
Registry():simple_function('lua_submit_query', submit_query, 'Submits a result')
)";

std::string metadata_of(const PB::Commands::SubmitRequestMessage &m) {
  std::string out;
  for (const auto &field : notification::metadata::read(m.header())) out += field.first + "=" + field.second + ";";
  return out;
}

TEST_F(LuaScriptModule, AScriptSaysWhatItKnowsAboutTheResultItSubmits) {
  write_script("submit_mod.lua", kSubmitScript);
  scripts({{"submit_mod", "submit_mod"}});
  ASSERT_TRUE(load());

  query("lua_submit_query", {"all"});
  ASSERT_EQ(core().submissions().size(), 1u);
  const PB::Commands::SubmitRequestMessage &m = core().submissions()[0];
  ASSERT_EQ(m.payload_size(), 1);
  EXPECT_EQ(m.payload(0).command(), "check_backup");
  EXPECT_EQ(m.payload(0).alias(), "nightly backup");
  EXPECT_EQ(m.payload(0).source(), "db01");
  EXPECT_EQ(m.payload(0).result(), PB::Common::ResultCode::CRITICAL);
  EXPECT_EQ(metadata_of(m), "kind=problem;previous=OK;since=1797325200;incident=backup-db01;");
}

// A channel whose handler reports the hosts of its metadata.
const char *const kHostsScript = R"(
function hosts_submit(channel, command, result, msgs, meta)
  local ids = {}
  for id in pairs(meta.hosts) do table.insert(ids, id) end
  table.sort(ids)
  local out = {}
  for _, id in ipairs(ids) do
    local host = meta.hosts[id]
    local keys = {}
    for key, value in pairs(host.metadata) do table.insert(keys, key .. '=' .. value) end
    table.sort(keys)
    table.insert(out, id .. ':' .. tostring(host.host) .. ':' .. tostring(host.address) .. ':' .. tostring(host.protocol) .. ':' ..
      tostring(host.comment) .. ':' .. table.concat(host.tags, ',') .. ':' .. table.concat(keys, ','))
  end
  return true, table.concat(out, '|')
end
Registry():simple_subscription('lua_hosts_channel', hosts_submit, 'A channel that reports the hosts')
)";

TEST_F(LuaScriptModule, TheMetadataCarriesTheHosts) {
  write_script("hosts_mod.lua", kHostsScript);
  scripts({{"hosts_mod", "hosts_mod"}});
  ASSERT_TRUE(load());

  PB::Commands::QueryResponseMessage::Response payload;
  payload.set_command("check_cpu");
  PB::Commands::SubmitRequestMessage request_message;
  PB::Common::Host *target = request_message.mutable_header()->add_hosts();
  target->set_id("backup-nagios");
  target->set_address("nsca://10.0.0.5:5667");
  target->set_protocol("nsca");
  target->add_tags("dr");
  PB::Common::KeyValue *kv = target->add_metadata();
  kv->set_key("encryption");
  kv->set_value("aes256");
  PB::Common::Host *sender = request_message.mutable_header()->add_hosts();
  sender->set_id("db01");
  sender->set_host("db01.example.com");
  sender->set_comment("the database");
  PB::Commands::SubmitResponseMessage::Response response;
  module_.handleNotification("lua_hosts_channel", payload, &response, request_message);
  EXPECT_EQ(response.result().message(), "backup-nagios:nil:nsca://10.0.0.5:5667:nsca:nil:dr:encryption=aes256|db01:db01.example.com:nil:nil:the database::");

  // A plain result has none, and the table is there all the same.
  PB::Commands::SubmitResponseMessage::Response plain;
  module_.handleNotification("lua_hosts_channel", payload, &plain, PB::Commands::SubmitRequestMessage());
  EXPECT_EQ(plain.result().message(), "");
}

// Nothing in the table is about one kind of handler: the target a client
// module sends to, the sender, tags, and metadata under any key.
TEST_F(LuaScriptModule, AScriptSetsTheHeaderOfTheResultItSubmits) {
  write_script("submit_mod.lua", kSubmitScript);
  scripts({{"submit_mod", "submit_mod"}});
  ASSERT_TRUE(load());

  query("lua_submit_query", {"header"});
  ASSERT_EQ(core().submissions().size(), 1u);
  const PB::Common::Header &header = core().submissions()[0].header();
  EXPECT_EQ(header.recipient_id(), "backup-nagios");
  EXPECT_EQ(header.sender_id(), "db01");
  ASSERT_EQ(header.tags_size(), 2);
  EXPECT_EQ(header.tags(0), "backup");
  EXPECT_EQ(header.tags(1), "nightly");
  std::string metadata;
  for (const PB::Common::KeyValue &kv : header.metadata()) metadata += kv.key() + "=" + kv.value() + ";";
  EXPECT_EQ(metadata, "mycompany.attempt=3;mycompany.ticket=OPS-123;") << "in the order of the keys, whatever the table's";
  // What the result itself says is untouched.
  EXPECT_EQ(core().submissions()[0].channel(), "NSCA");
  EXPECT_EQ(core().submissions()[0].payload(0).command(), "check_backup");
  EXPECT_EQ(core().submissions()[0].payload(0).alias(), "");
}

// A host entry is what a client module lays over the target, or the sender,
// whose id it carries: with one a script changes a configured target for one
// submission, or describes one that is in no settings file.
TEST_F(LuaScriptModule, AScriptSetsTheHostsOfTheResultItSubmits) {
  write_script("submit_mod.lua", kSubmitScript);
  scripts({{"submit_mod", "submit_mod"}});
  ASSERT_TRUE(load());

  query("lua_submit_query", {"hosts"});
  ASSERT_EQ(core().submissions().size(), 1u);
  const PB::Common::Header &header = core().submissions()[0].header();
  EXPECT_EQ(header.recipient_id(), "backup-nagios");
  ASSERT_EQ(header.hosts_size(), 2) << "in the order of the ids, whatever the table's";
  const PB::Common::Host &target = header.hosts(0);
  EXPECT_EQ(target.id(), "backup-nagios");
  EXPECT_EQ(target.address(), "nsca://10.0.0.5:5667");
  EXPECT_EQ(target.protocol(), "nsca");
  EXPECT_EQ(target.comment(), "the backup site");
  EXPECT_EQ(target.host(), "");
  ASSERT_EQ(target.tags_size(), 1);
  EXPECT_EQ(target.tags(0), "dr");
  std::string metadata;
  for (const PB::Common::KeyValue &kv : target.metadata()) metadata += kv.key() + "=" + kv.value() + ";";
  EXPECT_EQ(metadata, "encryption=aes256;timeout=30;");
  const PB::Common::Host &sender = header.hosts(1);
  EXPECT_EQ(sender.id(), "db01");
  EXPECT_EQ(sender.host(), "db01.example.com");
  EXPECT_EQ(sender.address(), "");
  EXPECT_EQ(sender.metadata_size(), 0);
}

// kind is short for nscp.notification.kind: given both ways, the short name
// is the one that is checked, so it is the one that stands - once.
TEST_F(LuaScriptModule, AShortNameWinsOverTheSameKeyInTheMetadata) {
  write_script("submit_mod.lua", kSubmitScript);
  scripts({{"submit_mod", "submit_mod"}});
  ASSERT_TRUE(load());

  query("lua_submit_query", {"short"});
  ASSERT_EQ(core().submissions().size(), 1u);
  EXPECT_EQ(metadata_of(core().submissions()[0]), "kind=problem;previous=OK;");
  EXPECT_EQ(core().submissions()[0].header().metadata_size(), 2);
}

TEST_F(LuaScriptModule, ASubmissionWithoutFieldsIsWhatItWas) {
  write_script("submit_mod.lua", kSubmitScript);
  scripts({{"submit_mod", "submit_mod"}});
  ASSERT_TRUE(load());

  query("lua_submit_query", {"plain"});
  query("lua_submit_query", {"none"});
  ASSERT_EQ(core().submissions().size(), 2u);
  EXPECT_EQ(core().submissions()[0].SerializeAsString(), core().submissions()[1].SerializeAsString());
  EXPECT_EQ(core().submissions()[0].payload(0).alias(), "");
  EXPECT_EQ(metadata_of(core().submissions()[0]), "");
}

TEST_F(LuaScriptModule, AFieldThatCannotBeIsAnErrorAndNothingIsSubmitted) {
  write_script("submit_mod.lua", kSubmitScript);
  scripts({{"submit_mod", "submit_mod"}});
  ASSERT_TRUE(load());

  const std::vector<std::pair<std::string, std::string> > cases{
      {"unknown", "colour is not a field: the fields are alias, source, target, sender, tags, metadata, hosts, kind, previous, since and incident"},
      {"kind", "kind is one of problem, reminder, recovery, change and removed, not catastrophe"},
      {"previous", "previous is one of OK, WARNING, CRITICAL and UNKNOWN, not fine"},
      {"since", "since is a whole number of seconds since the epoch, not yesterday"},
      {"incident", "incident is at most 64 letters, digits, dots, dashes and underscores"},
      {"linebreak", "alias holds a control character"},
      {"nul", "alias holds a control character"},
      {"numbered", "the fields are named, not numbered"},
      {"boolean", "kind is a string or a whole number"},
      {"fraction", "since is a string or a whole number"},
      {"huge", "since is a string or a whole number"},
      {"tags", "tags is a list of strings"},
      {"tagnames", "tags is a list of strings"},
      {"tagvalue", "a tag is a string or a whole number"},
      {"metadata", "metadata is a table of names and values"},
      {"metakey", "metadata is a table of names and values"},
      {"metavalue", "metadata mycompany.ticket is a string or a whole number"},
      {"metabreak", "metadata mycompany.ticket holds a control character"},
      {"emptytarget", "target is empty"},
      {"hostlist", "hosts is a table of entries by id"},
      {"hoststring", "hosts is a table of entries by id"},
      {"hostentry", "host backup-nagios: is a table"},
      {"hostfield", "host backup-nagios: port is not a field: the fields are host, address, protocol, comment, tags and metadata"},
      {"hostbreak", "host backup-nagios: address holds a control character"},
      {"hostmeta", "host backup-nagios: metadata password is a string or a whole number"},
      {"string", "fields is a table"},
  };
  for (const auto &c : cases) {
    const std::string message = message_of(query("lua_submit_query", {c.first}));
    EXPECT_NE(message.find(c.second), std::string::npos) << c.first << ": " << message;
  }
  EXPECT_TRUE(core().submissions().empty());
}

TEST_F(LuaScriptModule, ASubmissionOnAnUnknownChannelIsIgnored) {
  ASSERT_TRUE(load());

  PB::Commands::QueryResponseMessage::Response payload;
  PB::Commands::SubmitRequestMessage request_message;
  PB::Commands::SubmitResponseMessage::Response response;
  module_.handleNotification("nobody", payload, &response, request_message);
  EXPECT_FALSE(response.has_result());
}

// ============================================================================
// `nscp lua ...` and script command lines
// ============================================================================

TEST_F(LuaScriptModule, WithoutASubcommandUsageIsPrinted) {
  ASSERT_TRUE(load());

  bool handled = false;
  const PB::Commands::ExecuteResponseMessage::Response r = exec("", {}, &handled);
  EXPECT_TRUE(handled);
  EXPECT_EQ(r.message(), "Usage: nscp lua [add|execute|list|show|install|delete] --help");
}

TEST_F(LuaScriptModule, AScriptCommandLineIsRun) {
  write_script("test_mod.lua", kScript);
  scripts({{"test_mod", "test_mod"}});
  ASSERT_TRUE(load());

  bool handled = false;
  const PB::Commands::ExecuteResponseMessage::Response r = exec("lua_test_exec", {"x", "y"}, &handled);
  EXPECT_TRUE(handled);
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK);
  EXPECT_EQ(r.message(), "exec x,y");
}

// Not a verb of the module and not a script's command: left to others.
TEST_F(LuaScriptModule, AnUnknownCommandLineIsNotClaimed) {
  ASSERT_TRUE(load());

  bool handled = true;
  exec("no_such_command", {}, &handled, NSCAPI::target_any);
  EXPECT_FALSE(handled);
}

TEST_F(LuaScriptModule, ExecuteReportsAMissingScript) {
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = exec("execute", {"--script", "no_such_script"});
  EXPECT_NE(r.result(), PB::Common::ResultCode::OK);
  EXPECT_EQ(r.message(), "Script not found: no_such_script");
}

TEST_F(LuaScriptModule, ExecuteRunsAScriptsMain) {
  write_script("run_me.lua", "function main(args)\n  return 'ok', 'ran with ' .. table.concat(args, ',')\nend\n");
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = exec("execute", {"--script", "run_me", "p1"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_EQ(r.message(), "ran with p1");
}

TEST_F(LuaScriptModule, ListShowsTheScriptsInTheScriptRoot) {
  write_script("test_mod.lua", kScript);
  ASSERT_TRUE(load());

  const PB::Commands::ExecuteResponseMessage::Response r = exec("list", {});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_NE(r.message().find("test_mod"), std::string::npos) << r.message();
}
