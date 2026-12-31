// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Unit tests for the NCPA controller: what a request on /api and
// /testconnect/ is answered with. The wire helpers it is built from have
// their own tests (ncpa_protocol_test.cpp, ncpa_tree_test.cpp); this drives
// the controller itself through handleRequest(), the entry point the HTTP
// server calls, so it covers what only the controller decides: who gets in,
// who gets blocked, which queries `plugins/` shows and runs, and what a node
// that does not exist is answered with.
//
// The stub core (include/nscapi/test_helpers.hpp) is the registry and runs
// the queries. No test opens a socket.

#include "ncpa_controller.hpp"

#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <memory>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/test_helpers.hpp>
#include <string>

namespace {

namespace json = boost::json;

const char *const kToken = "s3cret";
const char *const kBadCredentials = "Incorrect credentials given.";
const char *const kBlocked = "Too many failed authentication attempts, try again later.";

class NcpaController : public ::testing::Test {
 protected:
  nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }

  void SetUp() override {
    core().reset();
    config_.token = kToken;
  }
  void TearDown() override { core().reset(); }

  // A controller over the fixture's shared state, as the module builds one on
  // every settings (re)load.
  std::unique_ptr<ncpa_controller> make() {
    return std::make_unique<ncpa_controller>(config_, std::make_shared<ncpa_sources>(nscapi::plugin_singleton->get_core(), 42, config_.plugins.needs_module()),
                                             auth_, tree_);
  }
  ncpa_controller &controller() {
    if (!controller_) controller_ = make();
    return *controller_;
  }

  static std::string send(ncpa_controller &c, const std::string &method, const std::string &url, const std::string &query, const std::string &body = "",
                          const std::string &ip = "192.0.2.1", const Mongoose::Request::headers_type &headers = {}) {
    Mongoose::Request request(ip, true, method, url, query, headers, body);
    const std::unique_ptr<Mongoose::Response> response(c.handleRequest(request));
    if (!response) return "<no response>";
    EXPECT_EQ(response->getCode(), 200) << method << " " << url;
    return response->getBody();
  }
  static int code(ncpa_controller &c, const std::string &method, const std::string &url, const std::string &query) {
    Mongoose::Request request("192.0.2.1", true, method, url, query, {}, "");
    const std::unique_ptr<Mongoose::Response> response(c.handleRequest(request));
    return response ? response->getCode() : 0;
  }
  std::string get(const std::string &url, const std::string &query, const std::string &ip = "192.0.2.1") {
    return send(controller(), "GET", url, query, "", ip);
  }
  // GET with the fixture's token in front of `query`.
  std::string authed(const std::string &url, const std::string &query = "") {
    return get(url, std::string("token=") + kToken + (query.empty() ? "" : "&" + query));
  }

  static json::value parse(const std::string &body) {
    boost::system::error_code ec;
    json::value v = json::parse(body, ec);
    EXPECT_FALSE(ec) << body;
    return v;
  }
  static std::string error_of(const std::string &body) {
    const json::value v = parse(body);
    if (!v.is_object() || !v.as_object().contains("error") || !v.as_object().at("error").is_string()) return "<no error: " + body + ">";
    return std::string(v.as_object().at("error").as_string().c_str());
  }
  static int returncode_of(const std::string &body) {
    const json::value v = parse(body);
    if (!v.is_object() || !v.as_object().contains("returncode")) return -1;
    return static_cast<int>(v.as_object().at("returncode").as_int64());
  }
  static std::string stdout_of(const std::string &body) {
    const json::value v = parse(body);
    if (!v.is_object() || !v.as_object().contains("stdout")) return "<no stdout: " + body + ">";
    return std::string(v.as_object().at("stdout").as_string().c_str());
  }

  // Three queries from two modules: one check, and a script with an alias.
  void register_queries() {
    core().add_inventory(PB::Registry::ItemType::MODULE, "CheckHelpers", "", "1");
    core().add_inventory(PB::Registry::ItemType::MODULE, "CheckExternalScripts", "", "2");
    core().add_inventory(PB::Registry::ItemType::QUERY, "check_ok", "1");
    core().add_inventory(PB::Registry::ItemType::QUERY, "My_Script", "2");
    core().add_inventory(PB::Registry::ItemType::QUERY_ALIAS, "alias_disk", "2");
  }
  // The arguments of the last query the controller ran, joined with '|'.
  std::string last_arguments() {
    if (core().queries().empty() || core().queries().back().payload_size() == 0) return "<no query>";
    std::string out;
    for (const std::string &a : core().queries().back().payload(0).arguments()) out += (out.empty() ? "" : "|") + a;
    return out;
  }

  // NSC_LOG_ERROR and NSC_LOG_WARNING go to stdout in a unit-test build.
  nscapi::test_helpers::stdout_capture out_;
  ncpa_config config_;
  std::shared_ptr<ncpa_auth_state> auth_ = std::make_shared<ncpa_auth_state>();
  std::shared_ptr<ncpa_tree_state> tree_ = std::make_shared<ncpa_tree_state>();
  std::unique_ptr<ncpa_controller> controller_;
};

// ============================================================================
// Routes
// ============================================================================

TEST_F(NcpaController, RoutesOnlyApiAndTestconnect) {
  ncpa_controller &c = controller();
  const std::string token = std::string("token=") + kToken;
  for (const char *method : {"GET", "POST"}) {
    for (const char *url : {"/api", "/api/", "/api/system/agent_version", "/testconnect", "/testconnect/"}) {
      EXPECT_EQ(code(c, method, url, token), 200) << method << " " << url;
    }
  }
  // Everything else is not found, as in NCPA - and never reaches the token
  // check, so it cannot be used to guess one. A prefix match on `/api` would
  // let `/apifoo` through.
  const std::pair<const char *, const char *> unrouted[] = {{"GET", "/apifoo"}, {"GET", "/testconnect/more"}, {"GET", "/"},
                                                            {"GET", "/API"},    {"DELETE", "/api"},           {"PUT", "/api/plugins"}};
  for (const auto &r : unrouted) {
    EXPECT_EQ(code(c, r.first, r.second, token), 404) << r.first << " " << r.second;
    EXPECT_EQ(code(c, r.first, r.second, "token=wrong"), 404) << r.first << " " << r.second;
  }
  EXPECT_FALSE(out_.contains("rejected request")) << out_.str();
}

// ============================================================================
// The token
// ============================================================================

TEST_F(NcpaController, TestconnectAnswersInNcpasWords) {
  EXPECT_EQ(get("/testconnect/", std::string("token=") + kToken), R"({"value":"Success."})");
  EXPECT_EQ(error_of(get("/testconnect/", "token=wrong")), "Bad token.");
  EXPECT_EQ(error_of(get("/testconnect", "")), "Bad token.");
}

TEST_F(NcpaController, ApiRefusesAWrongOrMissingTokenWithOneWording) {
  // The caller learns nothing about which it was; the log says.
  EXPECT_EQ(error_of(get("/api", "token=wrong", "192.0.2.10")), kBadCredentials);
  EXPECT_TRUE(out_.contains("rejected request from 192.0.2.10: wrong token.")) << out_.str();
  EXPECT_EQ(error_of(get("/api", "", "192.0.2.11")), kBadCredentials);
  EXPECT_TRUE(out_.contains("rejected request from 192.0.2.11: no token given.")) << out_.str();
  // An empty token is a token that was given, and wrong.
  EXPECT_EQ(error_of(get("/api", "token=", "192.0.2.12")), kBadCredentials);
  EXPECT_TRUE(out_.contains("rejected request from 192.0.2.12: wrong token.")) << out_.str();
}

TEST_F(NcpaController, BackupTokenIsAccepted) {
  config_.backup_token = "spare";
  EXPECT_EQ(get("/testconnect/", "token=spare"), R"({"value":"Success."})");
  EXPECT_EQ(get("/testconnect/", std::string("token=") + kToken), R"({"value":"Success."})");
  EXPECT_EQ(error_of(get("/testconnect/", "token=other")), "Bad token.");
}

TEST_F(NcpaController, TokenIsReadFromAFormBody) {
  ncpa_controller &c = controller();
  const std::string form = std::string("token=") + kToken;
  // No Content-Type and the form type are both read as a form, as NCPA does.
  EXPECT_EQ(send(c, "POST", "/testconnect/", "", form), R"({"value":"Success."})");
  EXPECT_EQ(send(c, "POST", "/testconnect/", "", form, "192.0.2.1", {{"Content-Type", "Application/X-WWW-Form-Urlencoded; charset=utf-8"}}),
            R"({"value":"Success."})");
  // Any other body is not parsed for parameters.
  EXPECT_EQ(error_of(send(c, "POST", "/testconnect/", "", form, "192.0.2.1", {{"Content-Type", "application/json"}})), "Bad token.");
  // A GET's body is never read.
  EXPECT_EQ(error_of(send(c, "GET", "/testconnect/", "", form)), "Bad token.");
  // The query string comes first, so its token is the one that counts.
  EXPECT_EQ(error_of(send(c, "POST", "/testconnect/", "token=wrong", form)), "Bad token.");
}

TEST_F(NcpaController, NothingIsAcceptedWhileNoTokenIsConfigured) {
  config_.token.clear();
  config_.auth_max_failures = 2;
  for (int i = 0; i < 5; ++i) EXPECT_EQ(error_of(get("/api", "token=anything")), kBadCredentials) << i;
  EXPECT_TRUE(out_.contains("no token is configured. Set 'token' under /settings/NCPA/server.")) << out_.str();

  // Those were not guesses, so they did not count towards the block: once the
  // operator sets a token (a reload builds a new controller over the same
  // limiter), the same address gets in.
  config_.token = kToken;
  const std::unique_ptr<ncpa_controller> reloaded = make();
  EXPECT_EQ(send(*reloaded, "GET", "/testconnect/", std::string("token=") + kToken), R"({"value":"Success."})");
}

TEST_F(NcpaController, RepeatedWrongTokensBlockTheAddress) {
  config_.auth_max_failures = 3;
  for (int i = 0; i < 3; ++i) EXPECT_EQ(error_of(get("/api", "token=wrong")), kBadCredentials) << i;
  // Blocked now: even the right token is refused, on both routes, and
  // /testconnect/ says so rather than "Bad token.".
  EXPECT_EQ(error_of(authed("/api")), kBlocked);
  EXPECT_EQ(error_of(authed("/testconnect/")), kBlocked);
  // Another address is not affected.
  EXPECT_EQ(get("/testconnect/", std::string("token=") + kToken, "192.0.2.99"), R"({"value":"Success."})");
}

TEST_F(NcpaController, ASuccessClearsTheFailuresCountedSoFar) {
  config_.auth_max_failures = 3;
  for (int round = 0; round < 3; ++round) {
    EXPECT_EQ(error_of(get("/api", "token=wrong")), kBadCredentials) << round;
    EXPECT_EQ(error_of(get("/api", "token=wrong")), kBadCredentials) << round;
    // The first of these verifies the token, the later ones match the digest
    // kept from it; both have to clear the count.
    EXPECT_EQ(authed("/testconnect/"), R"({"value":"Success."})") << round;
  }
}

TEST_F(NcpaController, ABlockSurvivesASettingsReload) {
  config_.auth_max_failures = 2;
  for (int i = 0; i < 2; ++i) EXPECT_EQ(error_of(get("/api", "token=wrong")), kBadCredentials) << i;
  ASSERT_EQ(error_of(authed("/api")), kBlocked);
  // A reload builds a new controller; a guesser must not get fresh tries.
  const std::unique_ptr<ncpa_controller> reloaded = make();
  EXPECT_EQ(error_of(send(*reloaded, "GET", "/api", std::string("token=") + kToken)), kBlocked);
}

TEST_F(NcpaController, ANewControllerAppliesItsOwnLimits) {
  // The limiter is shared, its limits follow the configuration: zero turns
  // the block off.
  config_.auth_max_failures = 0;
  for (int i = 0; i < 20; ++i) EXPECT_EQ(error_of(get("/api", "token=wrong")), kBadCredentials) << i;
  EXPECT_EQ(authed("/testconnect/"), R"({"value":"Success."})");
}

TEST_F(NcpaController, RefusalsAreLoggedOncePerAddress) {
  config_.auth_max_failures = 0;
  for (int i = 0; i < 4; ++i) get("/api", "token=wrong", "192.0.2.20");
  const std::string log = out_.str();
  const std::string line = "rejected request from 192.0.2.20";
  const std::size_t first = log.find(line);
  ASSERT_NE(first, std::string::npos) << log;
  EXPECT_EQ(log.find(line, first + 1), std::string::npos) << log;
  // Another address still gets its own line.
  get("/api", "token=wrong", "192.0.2.21");
  EXPECT_TRUE(out_.contains("rejected request from 192.0.2.21")) << out_.str();
}

// ============================================================================
// plugins/
// ============================================================================

TEST_F(NcpaController, PluginsListsEveryQuerySorted) {
  register_queries();
  EXPECT_EQ(authed("/api/plugins"), R"({"plugins":["My_Script","alias_disk","check_ok"]})");
  // The node name is matched loosely, and listing is a walk even with check=1.
  EXPECT_EQ(authed("/api/Plugins/", "check=1"), R"({"plugins":["My_Script","alias_disk","check_ok"]})");
}

TEST_F(NcpaController, PluginsNeedsTheTokenToo) {
  register_queries();
  core().set_query_result("check_ok", PB::Common::ResultCode::OK, "fine");
  EXPECT_EQ(error_of(get("/api/plugins", "")), kBadCredentials);
  EXPECT_EQ(error_of(get("/api/plugins/check_ok", "token=wrong")), kBadCredentials);
  EXPECT_TRUE(core().queries().empty());
}

TEST_F(NcpaController, ScriptsPolicyExposesOnlyTheScriptModulesQueries) {
  register_queries();
  std::string error;
  ASSERT_TRUE(ncpa::plugin_policy::parse("scripts", config_.plugins, error)) << error;
  core().set_query_result("check_ok", PB::Common::ResultCode::OK, "fine");
  // The stub core answers by the exact name; the real one ignores case.
  core().set_query_result("my_script", PB::Common::ResultCode::WARNING, "script says so");

  EXPECT_EQ(authed("/api/plugins"), R"({"plugins":["My_Script","alias_disk"]})");
  // A query that is registered but not exposed answers exactly like one that
  // does not exist, and is not run.
  const std::string hidden = authed("/api/plugins/check_ok");
  const std::string unknown = authed("/api/plugins/check_nope");
  EXPECT_NE(hidden.find("The plugin requested does not exist."), std::string::npos) << hidden;
  EXPECT_NE(unknown.find("The plugin requested does not exist."), std::string::npos) << unknown;
  EXPECT_TRUE(core().queries().empty());
  EXPECT_EQ(returncode_of(authed("/api/plugins/check_ok", "check=1")), 3);
  EXPECT_EQ(stdout_of(authed("/api/plugins/check_ok", "check=1")), "UNKNOWN: The plugin (check_ok) requested does not exist.");
  EXPECT_TRUE(core().queries().empty());

  // The exposed one runs, whatever case it is asked for in.
  const std::string ran = authed("/api/plugins/my_script");
  EXPECT_EQ(returncode_of(ran), 1);
  EXPECT_EQ(stdout_of(ran), "script says so");
}

TEST_F(NcpaController, ListPolicyExposesOnlyTheNamedQueries) {
  register_queries();
  std::string error;
  ASSERT_TRUE(ncpa::plugin_policy::parse("check_ok, alias_disk", config_.plugins, error)) << error;
  EXPECT_EQ(authed("/api/plugins"), R"({"plugins":["alias_disk","check_ok"]})");
  EXPECT_NE(authed("/api/plugins/My_Script").find("The plugin requested does not exist."), std::string::npos);
}

TEST_F(NcpaController, MissingPluginNamesThePathAndThePlugin) {
  const json::value body = parse(authed("/api/plugins/check_nope/arg"));
  const json::object &error = body.as_object().at("error").as_object();
  EXPECT_EQ(error.at("path").as_string(), "/api/plugins/check_nope/arg");
  EXPECT_EQ(error.at("plugin").as_string(), "check_nope");
  EXPECT_EQ(error.at("code").as_int64(), 100);
}

TEST_F(NcpaController, PluginResultCarriesStatusMessageAndPerfdata) {
  register_queries();
  PB::Commands::QueryResponseMessage reply;
  PB::Commands::QueryResponseMessage::Response *payload = reply.add_payload();
  payload->set_command("check_ok");
  payload->set_result(PB::Common::ResultCode::CRITICAL);
  PB::Commands::QueryResponseMessage::Response::Line *line = payload->add_lines();
  line->set_message("load is high");
  PB::Common::PerformanceData *perf = line->add_perf();
  perf->set_alias("load");
  perf->mutable_float_value()->set_value(7);
  core().set_query_response("check_ok", reply);

  const std::string body = authed("/api/plugins/check_ok");
  EXPECT_EQ(returncode_of(body), 2);
  EXPECT_EQ(stdout_of(body), "load is high|'load'=7");
  // The request went to the core as this module's, with no arguments.
  ASSERT_EQ(core().queries().size(), 1u);
  EXPECT_EQ(core().queries().back().payload(0).command(), "check_ok");
  EXPECT_EQ(core().queries().back().payload(0).arguments_size(), 0);
}

TEST_F(NcpaController, ArgumentsAreRefusedUnlessAllowed) {
  register_queries();
  core().set_query_result("check_ok", PB::Common::ResultCode::OK, "fine");
  for (const char *request : {"/api/plugins/check_ok/warn=1", "/api/plugins/check_ok?args=warn=1"}) {
    const std::string full(request);
    const std::size_t q = full.find('?');
    const std::string body = authed(full.substr(0, q), q == std::string::npos ? "" : full.substr(q + 1));
    EXPECT_EQ(returncode_of(body), 3) << request;
    EXPECT_NE(stdout_of(body).find("Arguments are not allowed"), std::string::npos) << body;
  }
  EXPECT_TRUE(core().queries().empty());
  EXPECT_TRUE(out_.contains("refused plugin 'check_ok' from 192.0.2.1")) << out_.str();
  // Without arguments the same plugin still runs.
  EXPECT_EQ(returncode_of(authed("/api/plugins/check_ok")), 0);
}

TEST_F(NcpaController, ArgumentsArePassedArgsFirstThenThePath) {
  register_queries();
  config_.allow_arguments = true;
  core().set_query_result("check_ok", PB::Common::ResultCode::OK, "fine");
  EXPECT_EQ(returncode_of(authed("/api/plugins/check_ok/crit=9/last", "args=warn=1&args=second%20third")), 0);
  // NCPA's order: every args= value, then the path segments; a value holding
  // a space is split into two arguments.
  EXPECT_EQ(last_arguments(), "warn=1|second|third|crit=9|last");
}

TEST_F(NcpaController, AQueryTheCoreCannotRunIsAnsweredNotThrown) {
  register_queries();
  // Registered, but nothing answers it: the core fails the call.
  const std::string body = authed("/api/plugins/check_ok");
  EXPECT_EQ(returncode_of(body), 3) << body;
}

// ============================================================================
// The built-in tree
// ============================================================================

TEST_F(NcpaController, RootListsThePluginsWithTheSections) {
  register_queries();
  config_.tree.agent_version = "1.2.3";
  const json::value body = parse(authed("/api"));
  ASSERT_TRUE(body.is_object() && body.as_object().contains("root")) << body;
  const json::object &root = body.as_object().at("root").as_object();
  // No check answers here, so the sections fed by one are left out; the
  // plugins node and the facts-backed system node are always there.
  ASSERT_TRUE(root.contains("plugins")) << body;
  EXPECT_EQ(json::serialize(root.at("plugins")), R"(["My_Script","alias_disk","check_ok"])");
  ASSERT_TRUE(root.contains("system")) << body;
  EXPECT_EQ(root.at("system").as_object().at("agent_version").as_string(), "1.2.3");
  // `/api/` is the same node.
  EXPECT_TRUE(parse(authed("/api/")).as_object().contains("root"));
}

TEST_F(NcpaController, SystemNodeWalksAndHidesTheVersionWhenToldTo) {
  config_.tree.agent_version = "1.2.3";
  EXPECT_EQ(authed("/api/system/agent_version"), R"({"agent_version":"1.2.3"})");
  controller_.reset();
  config_.tree.expose_version = false;
  const std::string hidden = authed("/api/system/agent_version");
  EXPECT_EQ(hidden.find("1.2.3"), std::string::npos) << hidden;
}

TEST_F(NcpaController, MissingNodeIsAnErrorOnAWalkAndUnknownOnACheck) {
  const json::value walk = parse(authed("/api/nosuch/thing"));
  const json::object &error = walk.as_object().at("error").as_object();
  EXPECT_EQ(error.at("path").as_string(), "/api/nosuch/thing");
  EXPECT_EQ(error.at("node").as_string(), "nosuch");
  EXPECT_EQ(error.at("code").as_int64(), 100);
  EXPECT_EQ(error.at("message").as_string(), "The node requested does not exist.");

  const std::string check = authed("/api/nosuch/thing", "check=1");
  EXPECT_EQ(returncode_of(check), 3);
  EXPECT_NE(stdout_of(check).find("(nosuch) requested does not exist."), std::string::npos) << check;
}

TEST_F(NcpaController, AMisspelledSectionGetsAHint) {
  // Held against every section name, as NCPA does.
  const json::value walk = parse(authed("/api/mem"));
  EXPECT_EQ(walk.as_object().at("error").as_object().at("message").as_string(),
            "The node requested does not exist. You may be trying to access the 'memory' node.");
}

TEST_F(NcpaController, ACheckOnASectionWhoseCheckDoesNotAnswerIsUnknown) {
  // cpu/percent is measured by a check; with none registered the check
  // request has nothing to be judged by.
  const std::string body = authed("/api/cpu/percent", "check=1&warning=80&critical=90");
  EXPECT_EQ(returncode_of(body), 3) << body;
}

}  // namespace
