// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Tests for handler_impl::process(), the bridge between a check_mk TCP
// connection and the Lua script that renders the agent output. The contract
// is small but load-bearing: find the script's registered s_callback, run it
// under the Lua GIL with a packet to fill in, and hand that packet back - or
// an empty packet when there is no callback or the script blows up (an empty
// agent dump is how a broken script surfaces to the poller, rather than a
// crashed connection thread).
//
// The tests drive a real Lua runtime with the real check_mk glue, loading
// tiny inline scripts; only the surrounding NSClient++ runtime is mocked out.

#include "handler_impl.hpp"

#include <gtest/gtest.h>

#include <cstdio>
#include <fstream>
#include <lua/lua_core.hpp>
#include <memory>
#include <nscapi/protobuf/metrics.hpp>
#include <scripts/script_interface.hpp>
#include <string>

// Normally provided by NSC_WRAP_DLL(); the module's logging macros need it.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

namespace {

// The scripts here never touch Core() or Settings(), so the providers can be
// left empty; register_command is what the mk.server_callback registration
// funnels through and is a no-op for the manager-side bookkeeping we rely on.
struct fake_nscp_runtime : public scripts::nscp_runtime_interface {
  void register_command(const std::string, const std::string &, const std::string &) override {}
  std::shared_ptr<scripts::settings_provider> get_settings_provider() override { return {}; }
  std::shared_ptr<scripts::core_provider> get_core_provider() override { return {}; }
};

// A script manager with one inline Lua script loaded through the real
// lua_runtime + check_mk plugin (the same wiring CheckMKServer::loadModuleEx
// sets up). unload_all() on destruction frees the lua_State.
class loaded_script {
 public:
  explicit loaded_script(const std::string &name, const std::string &source) : path_(name) {
    std::ofstream out(path_.c_str());
    out << source;
    out.close();

    runtime_.reset(new lua::lua_runtime("."));
    runtime_->register_plugin(std::make_shared<check_mk::check_mk_plugin>());
    scripts_.reset(new scripts::script_manager<lua::lua_traits>(runtime_, std::make_shared<fake_nscp_runtime>(), 42, "test"));
    scripts_->add_and_load("test", path_);
  }

  ~loaded_script() {
    scripts_->unload_all();
    std::remove(path_.c_str());
  }

  std::shared_ptr<scripts::script_manager<lua::lua_traits> > manager() { return scripts_; }

 private:
  std::string path_;
  std::shared_ptr<lua::lua_runtime> runtime_;
  std::shared_ptr<scripts::script_manager<lua::lua_traits> > scripts_;
};

}  // namespace

TEST(CheckMKHandlerImpl, TheServerCallbackFillsThePacket) {
  loaded_script script("handler_impl_test_ok.lua",
                       "function server_process(packet)\n"
                       "  local s = section.new()\n"
                       "  s:set_title('check_mk')\n"
                       "  s:add_line('Version: NSClient++')\n"
                       "  s:add_line('AgentOS: test')\n"
                       "  packet:add_section(s)\n"
                       "end\n"
                       "local reg = mk.new()\n"
                       "reg:server_callback(server_process)\n");

  handler_impl handler(script.manager());
  const check_mk::packet packet = handler.process();

  const std::string wire = packet.write();
  EXPECT_NE(wire.find("<<<check_mk>>>"), std::string::npos) << wire;
  EXPECT_NE(wire.find("Version: NSClient++"), std::string::npos) << wire;
  EXPECT_NE(wire.find("AgentOS: test"), std::string::npos) << wire;
}

TEST(CheckMKHandlerImpl, RunningTwiceYieldsAFreshPacketEachTime) {
  // The callback must fill the packet handed to it on every call; state must
  // not leak from one connection to the next.
  loaded_script script("handler_impl_test_twice.lua",
                       "local calls = 0\n"
                       "function server_process(packet)\n"
                       "  calls = calls + 1\n"
                       "  local s = section.new()\n"
                       "  s:set_title('counter')\n"
                       "  s:add_line('call ' .. calls)\n"
                       "  packet:add_section(s)\n"
                       "end\n"
                       "local reg = mk.new()\n"
                       "reg:server_callback(server_process)\n");

  handler_impl handler(script.manager());
  const std::string first = handler.process().write();
  const std::string second = handler.process().write();

  EXPECT_NE(first.find("call 1"), std::string::npos) << first;
  EXPECT_NE(second.find("call 2"), std::string::npos) << second;
  EXPECT_EQ(second.find("call 1"), std::string::npos) << "a previous packet's data leaked: " << second;
}

TEST(CheckMKHandlerImpl, NoRegisteredCallbackYieldsAnEmptyPacket) {
  // A manager with no scripts has no s_callback: the handler must answer with
  // an empty agent dump instead of crashing the connection.
  auto runtime = std::make_shared<lua::lua_runtime>(".");
  auto scripts = std::make_shared<scripts::script_manager<lua::lua_traits> >(runtime, std::make_shared<fake_nscp_runtime>(), 42, "test");

  handler_impl handler(scripts);
  const check_mk::packet packet = handler.process();

  EXPECT_TRUE(packet.write().empty());
}

TEST(CheckMKHandlerImpl, AFailingCallbackYieldsAnEmptyPacket) {
  loaded_script script("handler_impl_test_fail.lua",
                       "function bad_process(packet)\n"
                       "  error('boom')\n"
                       "end\n"
                       "local reg = mk.new()\n"
                       "reg:server_callback(bad_process)\n");

  handler_impl handler(script.manager());
  const check_mk::packet packet = handler.process();

  EXPECT_TRUE(packet.write().empty());
}

// ============================================================================
// The Lua API a check_mk script is written against (mk, packet, section, line,
// Metrics and Submissions). A script is the operator's, so the names, the
// 1-based indexes and the way a bad call fails are a contract.
// ============================================================================

namespace {

// Runs `body` as the server callback and returns what it wrote. `out(value)`
// reports one value as a line of the section `out`; `fails(f)` reports whether
// f raised, and is what keeps a refused call from emptying the whole packet.
std::string run_script(const std::string &name, const std::string &body) {
  loaded_script script(name,
                       "local packet_class = packet\n"  // the parameter below hides the class
                       "function server_process(packet)\n"
                       "  local report = section.new()\n"
                       "  report:set_title('out')\n"
                       "  local function out(value) report:add_line(tostring(value)) end\n"
                       "  local function fails(f) local ok, err = pcall(f); out(ok and 'no error' or err) end\n" +
                           body +
                           "\n  packet:add_section(report)\n"
                           "end\n"
                           "local reg = mk.new()\n"
                           "reg:server_callback(server_process)\n");
  handler_impl handler(script.manager());
  return handler.process().write();
}

bool has(const std::string &wire, const std::string &needle) { return wire.find(needle) != std::string::npos; }

}  // namespace

TEST(CheckMKLuaApi, SectionDecorationsReachTheHeader) {
  const std::string wire = run_script("lua_api_decorations.lua",
                                      "  local s = section.new()\n"
                                      "  s:set_title('df')\n"
                                      "  s:set_separator(124)\n"
                                      "  s:set_cached(1700000000, 60)\n"
                                      "  s:set_persist(1700000600)\n"
                                      "  s:add_line('a b')\n"
                                      "  packet:add_section(s)\n");
  // The separator also joins the items of each line.
  EXPECT_TRUE(has(wire, "<<<df:sep(124):cached(1700000000,60):persist(1700000600)>>>\na|b\n")) << wire;
}

TEST(CheckMKLuaApi, SectionsAndLinesAreReadBackByOneBasedIndex) {
  const std::string wire = run_script("lua_api_index.lua",
                                      "  local p = packet_class.new()\n"
                                      "  local s = section.new()\n"
                                      "  s:set_title('first')\n"
                                      "  s:add_line('one two')\n"
                                      "  s:add_line('three')\n"
                                      "  p:add_section(s)\n"
                                      "  out('sections=' .. p:size_section())\n"
                                      "  local got = p:get_section(1)\n"
                                      "  out('title=' .. got:get_title())\n"
                                      "  out('lines=' .. got:size_line())\n"
                                      "  out('items=' .. got:get_line(1):size_item())\n"
                                      "  out('item=' .. got:get_line(1):get_item(2))\n"
                                      "  out('line=' .. got:get_line(2):get_line())\n");
  EXPECT_TRUE(has(wire, "\nsections=1\n")) << wire;
  EXPECT_TRUE(has(wire, "\ntitle=first\n")) << wire;
  EXPECT_TRUE(has(wire, "\nlines=2\n")) << wire;
  EXPECT_TRUE(has(wire, "\nitems=2\n")) << wire;
  EXPECT_TRUE(has(wire, "\nitem=two\n")) << wire;
  EXPECT_TRUE(has(wire, "\nline=three\n")) << wire;
}

TEST(CheckMKLuaApi, ALineBuiltItemByItemIsAddedToASection) {
  const std::string wire = run_script("lua_api_line.lua",
                                      "  local l = line.new()\n"
                                      "  l:set_line('a b')\n"
                                      "  l:add_item('c d')\n"
                                      "  out('items=' .. l:size_item())\n"
                                      "  local s = section.new()\n"
                                      "  s:set_title('built')\n"
                                      "  s:set_separator(124)\n"
                                      "  s:add_line(l)\n"
                                      "  packet:add_section(s)\n");
  EXPECT_TRUE(has(wire, "\nitems=3\n")) << wire;
  // add_item() keeps its text whole where set_line() splits on spaces.
  EXPECT_TRUE(has(wire, "<<<built:sep(124)>>>\na|b|c d\n")) << wire;
}

TEST(CheckMKLuaApi, PiggybackedSectionsAreGroupedPerHost) {
  const std::string wire = run_script("lua_api_piggyback.lua",
                                      "  for _, title in ipairs({'uptime', 'mem'}) do\n"
                                      "    local s = section.new()\n"
                                      "    s:set_title(title)\n"
                                      "    s:add_line('1')\n"
                                      "    packet:add_piggyback('vm1', s)\n"
                                      "  end\n");
  EXPECT_TRUE(has(wire, "<<<<vm1>>>>\n<<<uptime>>>\n1\n<<<mem>>>\n1\n<<<<>>>>\n")) << wire;
}

TEST(CheckMKLuaApi, BadCallsRaiseInTheScriptAndLeaveTheRestOfThePacketAlone) {
  const std::string wire = run_script("lua_api_errors.lua",
                                      "  local s = section.new()\n"
                                      "  local l = line.new()\n"
                                      "  fails(function() packet:get_section(9) end)\n"
                                      "  fails(function() s:get_line(1) end)\n"
                                      "  fails(function() l:get_item(0) end)\n"
                                      "  fails(function() packet:add_piggyback('', s) end)\n"
                                      "  fails(function() packet:add_piggyback('vm1') end)\n"
                                      "  fails(function() s:set_separator() end)\n"
                                      "  fails(function() s:set_cached(1) end)\n"
                                      "  fails(function() s:set_persist() end)\n"
                                      "  fails(function() Submissions():get('nrpe') end)\n"
                                      "  fails(function() Submissions():get() end)\n"
                                      "  fails(function() Metrics():value() end)\n");
  EXPECT_TRUE(has(wire, "Failed to get section: Invalid section")) << wire;
  EXPECT_TRUE(has(wire, "Failed to get line: Invalid line")) << wire;
  EXPECT_TRUE(has(wire, "Failed to get item: Invalid line")) << wire;
  EXPECT_TRUE(has(wire, "piggyback host must be non-empty")) << wire;
  EXPECT_TRUE(has(wire, "Invalid syntax: add_piggyback(host, section)")) << wire;
  EXPECT_TRUE(has(wire, "Invalid syntax: set_separator(ascii_code)")) << wire;
  EXPECT_TRUE(has(wire, "Invalid syntax: set_cached(generated_epoch, interval)")) << wire;
  EXPECT_TRUE(has(wire, "Invalid syntax: set_persist(epoch)")) << wire;
  EXPECT_TRUE(has(wire, "Unknown channel: nrpe (expected 'mrpe' or 'local')")) << wire;
  EXPECT_TRUE(has(wire, "Invalid syntax: get(channel)")) << wire;
  EXPECT_TRUE(has(wire, "Invalid syntax: value(key, [default])")) << wire;
  EXPECT_FALSE(has(wire, "no error")) << wire;
  // None of the refused piggyback calls opened a block.
  EXPECT_FALSE(has(wire, "<<<<")) << wire;
}

TEST(CheckMKLuaApi, MetricsAreFilteredBySubstringAndReadByExactKey) {
  PB::Metrics::MetricsMessage message;
  PB::Metrics::MetricsBundle *bundle = message.add_payload()->add_bundles();
  bundle->set_key("mem");
  for (const char *key : {"used", "used_pct"}) {
    PB::Metrics::Metric *metric = bundle->add_value();
    metric->set_key(key);
    metric->mutable_gauge_value()->set_value(key == std::string("used") ? 34359738368.0 : 12.5);
  }
  check_mk::shared_metrics_store().set(message);

  const std::string wire = run_script("lua_api_metrics.lua",
                                      "  local m = Metrics()\n"
                                      "  local n = 0\n"
                                      "  for _ in pairs(m:get('used')) do n = n + 1 end\n"
                                      "  out('matched=' .. n)\n"
                                      "  out('pct=' .. m:get()['mem.used_pct'])\n"
                                      "  out('exact=' .. m:value('mem.used'))\n"
                                      "  out('fallback=' .. m:value('mem.use', 'none'))\n"
                                      "  out('missing=' .. tostring(m:value('mem.use')))\n");
  check_mk::shared_metrics_store().set(PB::Metrics::MetricsMessage());

  EXPECT_TRUE(has(wire, "\nmatched=2\n")) << wire;
  EXPECT_TRUE(has(wire, "\npct=12.5\n")) << wire;
  EXPECT_TRUE(has(wire, "\nexact=34359738368\n")) << wire;
  // A key that is only a prefix of others is not a hit.
  EXPECT_TRUE(has(wire, "\nfallback=none\n")) << wire;
  EXPECT_TRUE(has(wire, "\nmissing=nil\n")) << wire;
}

TEST(CheckMKLuaApi, SubmissionsAreKeptPerChannelAndTheLatestWins) {
  check_mk::submission_store &store = check_mk::shared_submission_store();
  store.put(check_mk::submission_store::kind_mrpe, "disk", {100, 60, 0, "old", ""});
  store.put(check_mk::submission_store::kind_mrpe, "disk", {200, 60, 2, "full", "used=99"});
  store.put(check_mk::submission_store::kind_local, "job", {300, 90, 1, "late", ""});

  const std::string wire = run_script("lua_api_submissions.lua",
                                      "  for _, channel in ipairs({'mrpe', 'local'}) do\n"
                                      "    local entries = Submissions():get(channel)\n"
                                      "    out(channel .. '=' .. #entries)\n"
                                      "    for _, e in ipairs(entries) do\n"
                                      "      out(string.format('%s/%d/%s/%s/%d/%d', e.name, e.code, e.message, e.perf, e.generated, e.ttl))\n"
                                      "    end\n"
                                      "  end\n");
  EXPECT_TRUE(has(wire, "\nmrpe=1\ndisk/2/full/used=99/200/60\n")) << wire;
  EXPECT_TRUE(has(wire, "\nlocal=1\njob/1/late//300/90\n")) << wire;
}
