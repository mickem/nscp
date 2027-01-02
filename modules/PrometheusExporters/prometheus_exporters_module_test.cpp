// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Unit tests for the PrometheusExporters module class: which exporters it
// takes from the settings, the check, and the three command-line verbs.
//
// Scrapes go through an injected function, so nothing leaves the process.

#include "PrometheusExporters.h"

#include <gtest/gtest.h>

#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/test_helpers.hpp>
#include <string>
#include <vector>

// Test binaries have no generated module glue, so the plugin singleton
// (normally provided by NSC_WRAP_DLL()) must be defined here.
nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

namespace {

const char *const kTargets = "/settings/exporters/targets";

typedef PB::Commands::QueryRequestMessage::Request query_request;
typedef PB::Commands::QueryResponseMessage::Response query_response;
typedef PB::Commands::ExecuteRequestMessage::Request exec_request;
typedef PB::Commands::ExecuteResponseMessage::Response exec_response;

std::string message_of(const query_response &r) { return r.lines_size() > 0 ? r.lines(0).message() : std::string(); }

class ExportersModule : public ::testing::Test {
 protected:
  nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }

  void SetUp() override {
    core().reset();
    module_.set_id(42);
    // No test reaches a real exporter: every scrape is answered here.
    module_.set_scraper([this](const exporters::target_config &target, const std::string &accept) {
      scraped_.push_back(target.name + " " + target.url);
      accepts_.push_back(accept);
      exporters::scrape_result result;
      if (target.name == failing_) {
        result.error = "connection refused";
        return result;
      }
      result.ok = true;
      result.content_type = "text/plain; version=0.0.4; charset=utf-8";
      result.body = "# HELP up Whether it is up\n# TYPE up gauge\nup 1\nnode_load1 0.5\n";
      result.duration_ms = 7;
      return result;
    });
  }
  void TearDown() override {
    module_.unloadModule();
    core().reset();
  }

  // An exporter as a section of its own.
  void configure(const std::string &name, const std::vector<std::pair<std::string, std::string>> &keys) {
    sections_.push_back(name);
    core().set_sections(kTargets, sections_);
    core().set_keys(std::string(kTargets) + "/" + name, keys);
  }

  bool load() { return module_.loadModuleEx("", NSCAPI::dontStart); }

  query_response check(const std::vector<std::string> &args = {}) {
    query_request request;
    request.set_command("check_exporter");
    for (const std::string &a : args) request.add_arguments(a);
    query_response response;
    module_.check_exporter(request, &response);
    return response;
  }

  typedef bool (PrometheusExporters::*cli_fn)(const exec_request &, exec_response *);
  exec_response cli(cli_fn fn, const std::string &verb, const std::vector<std::string> &args = {}) {
    exec_request request;
    request.set_command(verb);
    for (const std::string &a : args) request.add_arguments(a);
    exec_response response;
    (module_.*fn)(request, &response);
    return response;
  }

  std::vector<std::string> names() {
    std::vector<std::string> out;
    for (const exporters::target_config &t : module_.targets()) out.push_back(t.name);
    return out;
  }

  PrometheusExporters module_;
  std::vector<std::string> sections_;
  std::vector<std::string> scraped_;
  std::vector<std::string> accepts_;
  std::string failing_;
};

typedef std::vector<std::string> string_vector;

}  // namespace

// ============================================================================
// Settings
// ============================================================================

TEST_F(ExportersModule, LoadsWithNothingConfigured) {
  ASSERT_TRUE(load());
  EXPECT_TRUE(names().empty());
}

TEST_F(ExportersModule, ReadsAnExporterFromItsSection) {
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}, {"timeout", "3"}});
  ASSERT_TRUE(load());
  ASSERT_EQ(names(), (string_vector{"node"}));
  exporters::target_config t;
  ASSERT_TRUE(module_.find("node", t));
  EXPECT_EQ(t.url, "http://127.0.0.1:9100/metrics");
  EXPECT_EQ(t.timeout, 3);
}

TEST_F(ExportersModule, TheTimeoutIsHeldToItsRange) {
  configure("low", {{"url", "http://127.0.0.1:1/metrics"}, {"timeout", "0"}});
  configure("high", {{"url", "http://127.0.0.1:1/metrics"}, {"timeout", "100000"}});
  ASSERT_TRUE(load());
  exporters::target_config t;
  ASSERT_TRUE(module_.find("low", t));
  EXPECT_EQ(t.timeout, 1);
  ASSERT_TRUE(module_.find("high", t));
  EXPECT_EQ(t.timeout, 300);
}

// A url the agent cannot use keeps its exporter in the list, where the check
// reports it as down; only a name that cannot be a URL segment is left out.
TEST_F(ExportersModule, AnExporterWithABadUrlIsKeptAndABadNameIsLeftOut) {
  nscapi::test_helpers::stdout_capture out;
  configure("good", {{"url", "http://127.0.0.1:9100/metrics"}});
  configure("tls", {{"url", "https://127.0.0.1:9100/metrics"}});
  configure("nourl", {{"timeout", "5"}});
  configure("bad name", {{"url", "http://127.0.0.1:1/metrics"}});
  ASSERT_TRUE(load());
  EXPECT_EQ(names(), (string_vector{"good", "nourl", "tls"}));
  EXPECT_TRUE(out.contains("Exporter 'tls'"));
  EXPECT_TRUE(out.contains("https is not supported"));
  EXPECT_TRUE(out.contains("Exporter 'nourl'"));
  EXPECT_TRUE(out.contains("no url is set"));
  EXPECT_TRUE(out.contains("Ignoring exporter 'bad name'"));
}

// What the check then says of it: the scrape fails on the url, without I/O.
TEST(ExporterScrape, AUrlThatCannotBeUsedIsAFailedScrapeWithTheReason) {
  exporters::target_config target;
  target.name = "tls";
  target.url = "https://127.0.0.1:9100/metrics";
  const exporters::scrape_result result = exporters::scrape_http(target, "");
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error.find("https is not supported"), std::string::npos);
}

TEST_F(ExportersModule, AReloadDoesNotDuplicateTheExporters) {
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  ASSERT_TRUE(load());
  ASSERT_TRUE(load());
  EXPECT_EQ(names(), (string_vector{"node"}));
}

TEST_F(ExportersModule, AReloadDropsAnExporterThatIsGone) {
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  configure("other", {{"url", "http://127.0.0.1:9101/metrics"}});
  ASSERT_TRUE(load());
  EXPECT_EQ(names(), (string_vector{"node", "other"}));
  sections_ = {"other"};
  core().set_sections(kTargets, sections_);
  ASSERT_TRUE(load());
  EXPECT_EQ(names(), (string_vector{"other"}));
}

TEST_F(ExportersModule, RegistersTheKeysOfAnExporter) {
  ASSERT_TRUE(load());
  const std::string sample = std::string(kTargets) + "/sample";
  EXPECT_TRUE(core().has_key(sample, "url"));
  // The agent starts nothing, so there is nothing to say what to start.
  EXPECT_FALSE(core().has_key(sample, "command"));
  EXPECT_EQ(core().default_for(sample, "timeout"), "10");
}

// ============================================================================
// check_exporter
// ============================================================================

TEST_F(ExportersModule, CheckIsUnknownWithNothingConfigured) {
  ASSERT_TRUE(load());
  const query_response r = check();
  EXPECT_EQ(r.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(message_of(r), "No exporters are configured");
}

TEST_F(ExportersModule, CheckIsOkWhenEveryExporterAnswers) {
  configure("kube", {{"url", "http://127.0.0.1:8080/metrics"}});
  ASSERT_TRUE(load());
  const query_response r = check();
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << message_of(r);
  EXPECT_EQ(message_of(r), "OK: kube: 2 lines in 7 ms");
  EXPECT_EQ(scraped_, (string_vector{"kube http://127.0.0.1:8080/metrics"}));
}

TEST_F(ExportersModule, CheckIsCriticalWhenAnExporterDoesNotAnswer) {
  configure("kube", {{"url", "http://127.0.0.1:8080/metrics"}});
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  failing_ = "node";
  ASSERT_TRUE(load());
  const query_response r = check();
  EXPECT_EQ(r.result(), PB::Common::ResultCode::CRITICAL);
  EXPECT_NE(message_of(r).find("node: scrape failed: connection refused"), std::string::npos) << message_of(r);
}

TEST_F(ExportersModule, CheckCanBeHeldToOneExporter) {
  configure("kube", {{"url", "http://127.0.0.1:8080/metrics"}});
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  failing_ = "node";
  ASSERT_TRUE(load());
  const query_response r = check({"exporter=kube"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << message_of(r);
  EXPECT_EQ(scraped_, (string_vector{"kube http://127.0.0.1:8080/metrics"}));
  const query_response unknown = check({"exporter=nope"});
  EXPECT_EQ(unknown.result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_NE(message_of(unknown).find("No exporter named 'nope'"), std::string::npos);
}

// The default warning names scrape_time, which is what puts it in the
// performance data without the caller writing a threshold.
TEST_F(ExportersModule, CheckReportsTheScrapeTimeByDefault) {
  configure("kube", {{"url", "http://127.0.0.1:8080/metrics"}});
  ASSERT_TRUE(load());
  const query_response r = check();
  ASSERT_EQ(r.lines_size(), 1);
  ASSERT_EQ(r.lines(0).perf_size(), 1);
  EXPECT_EQ(r.lines(0).perf(0).alias(), "kube scrape_time");
}

TEST_F(ExportersModule, CheckThresholdsReadTheScrape) {
  configure("kube", {{"url", "http://127.0.0.1:8080/metrics"}});
  ASSERT_TRUE(load());
  EXPECT_EQ(check({"warning=lines < 100"}).result(), PB::Common::ResultCode::WARNING);
  EXPECT_EQ(check({"critical=scrape_time > 5"}).result(), PB::Common::ResultCode::CRITICAL);
}

// ============================================================================
// scrape
// ============================================================================

TEST_F(ExportersModule, ScrapeAnswersTheBody) {
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  ASSERT_TRUE(load());
  const exec_response r = cli(&PrometheusExporters::cli_scrape, "scrape", {"--name", "node"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK);
  EXPECT_EQ(r.message(), "# HELP up Whether it is up\n# TYPE up gauge\nup 1\nnode_load1 0.5\n");
}

TEST_F(ExportersModule, ScrapeWithHeadersFramesTheAnswerForTheWebServer) {
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  ASSERT_TRUE(load());
  const exec_response r = cli(&PrometheusExporters::cli_scrape, "scrape", {"--name", "node", "--with-headers", "--accept", "text/plain"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK);
  EXPECT_EQ(r.message().find("Status: 200\nContent-Type: text/plain; version=0.0.4; charset=utf-8\n\n# HELP up"), 0u) << r.message();
  EXPECT_EQ(accepts_, (string_vector{"text/plain"}));
}

TEST_F(ExportersModule, ScrapeOfAnUnknownExporterIsNotFound) {
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  ASSERT_TRUE(load());
  const exec_response plain = cli(&PrometheusExporters::cli_scrape, "scrape", {"--name", "nope"});
  EXPECT_NE(plain.result(), PB::Common::ResultCode::OK);
  const exec_response framed = cli(&PrometheusExporters::cli_scrape, "scrape", {"--name", "nope", "--with-headers"});
  EXPECT_EQ(framed.result(), PB::Common::ResultCode::OK);
  EXPECT_EQ(framed.message().find("Status: 404\n"), 0u) << framed.message();
  // A name is only ever looked up: one that could be a path is not a name.
  const exec_response traversal = cli(&PrometheusExporters::cli_scrape, "scrape", {"--name", "../node", "--with-headers"});
  EXPECT_EQ(traversal.message().find("Status: 404\n"), 0u);
  EXPECT_TRUE(scraped_.empty());
}

TEST_F(ExportersModule, ScrapeOfAnExporterThatDoesNotAnswerIsABadGateway) {
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  failing_ = "node";
  ASSERT_TRUE(load());
  const exec_response r = cli(&PrometheusExporters::cli_scrape, "scrape", {"--name", "node", "--with-headers"});
  EXPECT_EQ(r.message().find("Status: 502\n"), 0u) << r.message();
  EXPECT_NE(r.message().find("Exporter 'node' could not be read"), std::string::npos) << r.message();
  // Why is for the log and the check: the reason names where the exporter
  // is read from, which a caller who may only scrape is not told.
  EXPECT_EQ(r.message().find("connection refused"), std::string::npos) << r.message();

  // On the command line it is said outright.
  const exec_response plain = cli(&PrometheusExporters::cli_scrape, "scrape", {"--name", "node"});
  EXPECT_NE(plain.message().find("connection refused"), std::string::npos) << plain.message();
}

// The protobuf exposition cannot be carried to the web server, so it is
// never asked for, whatever the scraper prefers.
TEST(ExporterAccept, TheProtobufExpositionIsNeverAskedFor) {
  EXPECT_EQ(exporters::safe_accept("application/vnd.google.protobuf;proto=io.prometheus.client.MetricFamily;encoding=delimited;q=0.6,"
                                   "application/openmetrics-text;version=1.0.0;q=0.5, text/plain;version=0.0.4;q=0.4,*/*;q=0.1"),
            "application/openmetrics-text;version=1.0.0;q=0.5,text/plain;version=0.0.4;q=0.4,*/*;q=0.1");
  EXPECT_EQ(exporters::safe_accept("Application/Vnd.Google.Protobuf"), exporters::kDefaultAccept);
  EXPECT_EQ(exporters::safe_accept("text/plain;version=0.0.4"), "text/plain;version=0.0.4");
  EXPECT_EQ(exporters::safe_accept(""), exporters::kDefaultAccept);
}

TEST_F(ExportersModule, AContentTypeCannotAddHeaders) {
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  module_.set_scraper([](const exporters::target_config &, const std::string &) {
    exporters::scrape_result result;
    result.ok = true;
    result.content_type = "text/plain\r\nSet-Cookie: x=1";
    result.body = "up 1\n";
    return result;
  });
  ASSERT_TRUE(load());
  const exec_response r = cli(&PrometheusExporters::cli_scrape, "scrape", {"--name", "node", "--with-headers"});
  EXPECT_EQ(r.message(), "Status: 200\nContent-Type: text/plainSet-Cookie: x=1\n\nup 1\n");
}

// ============================================================================
// list
// ============================================================================

TEST_F(ExportersModule, ListAsJsonNamesWhereEachIsServed) {
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  ASSERT_TRUE(load());
  const exec_response r = cli(&PrometheusExporters::cli_list, "list", {"--json"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK);
  EXPECT_EQ(r.message(), "[{\"name\":\"node\",\"url\":\"http://127.0.0.1:9100/metrics\",\"timeout\":10,\"metrics\":\"/api/v2/exporters/node/metrics\"}]");
}

TEST_F(ExportersModule, ListInWords) {
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  ASSERT_TRUE(load());
  EXPECT_EQ(cli(&PrometheusExporters::cli_list, "list").message(), "node: http://127.0.0.1:9100/metrics\n");
}

// ============================================================================
// add
// ============================================================================

// Loaded under an alias the module's settings move with it, and so must
// everything that names the section: what is read, what `add` writes, and
// the line in /modules, which the alias already has.
TEST_F(ExportersModule, AnAliasMovesTheSectionForReadingAndForAdd) {
  const std::string aliased = "/settings/second/targets";
  core().set_sections(aliased, {"kube"});
  core().set_keys(aliased + "/kube", {{"url", "http://127.0.0.1:8080/metrics"}});
  // An exporter under the default section belongs to another instance.
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}});
  ASSERT_TRUE(module_.loadModuleEx("second", NSCAPI::dontStart));

  const exec_response listed = cli(&PrometheusExporters::cli_list, "list");
  EXPECT_NE(listed.message().find("kube: http://127.0.0.1:8080/metrics"), std::string::npos) << listed.message();
  EXPECT_EQ(listed.message().find("node:"), std::string::npos) << listed.message();

  const exec_response r = cli(&PrometheusExporters::cli_add, "add", {"--preset", "node"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_NE(r.message().find("(/settings/second/targets)"), std::string::npos) << r.message();
  bool wrote_url = false;
  for (const auto &k : core().updated_settings()) {
    if (k.key == "node") {
      wrote_url = true;
      EXPECT_EQ(k.path, "/settings/second/targets");
    }
    EXPECT_NE(k.path, "/modules") << "add must not enable a second instance beside the aliased one";
  }
  EXPECT_TRUE(wrote_url);
}

TEST_F(ExportersModule, AddFromAPresetWritesTheUrlAndEnablesTheModule) {
  ASSERT_TRUE(load());
  const exec_response r = cli(&PrometheusExporters::cli_add, "add", {"--preset", "node"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  // One line, `node = <url>`, as the settings are documented.
  EXPECT_EQ(core().updated_value("node"), "http://127.0.0.1:9100/metrics");
  EXPECT_FALSE(core().was_updated("url"));
  EXPECT_FALSE(core().was_updated("command"));
  // The module was not enabled, and only a restart loads one.
  EXPECT_NE(r.message().find("Restart NSClient++"), std::string::npos) << r.message();
  EXPECT_EQ(core().updated_value("PrometheusExporters"), "enabled");
  EXPECT_FALSE(core().was_updated("timeout"));
  EXPECT_NE(r.message().find("Added exporter 'node'"), std::string::npos) << r.message();
  EXPECT_NE(r.message().find("does not start it"), std::string::npos) << r.message();
  EXPECT_NE(r.message().find("exporters.get"), std::string::npos) << r.message();
  // The web server is what serves it, and it is not enabled here.
  EXPECT_NE(r.message().find("WEBServer module is not enabled"), std::string::npos) << r.message();
}

// A timeout needs a section, and an exporter is only ever a line or a
// section: the line goes when the section is written.
TEST_F(ExportersModule, AddWithATimeoutMovesALineToASection) {
  core().set_keys(kTargets, {{"kube", "http://127.0.0.1:8080/metrics"}});
  core().set_keys("/modules", {{"PrometheusExporters", "enabled"}});
  ASSERT_TRUE(load());
  ASSERT_EQ(names(), (string_vector{"kube"}));
  const exec_response r = cli(&PrometheusExporters::cli_add, "add", {"--name", "kube", "--url", "http://127.0.0.1:8081/metrics", "--timeout", "30"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  bool wrote_section = false, touched_line = false;
  for (const auto &k : core().updated_settings()) {
    if (k.path == std::string(kTargets) + "/kube" && k.key == "url") wrote_section = true;
    if (k.path == kTargets && k.key == "kube") {
      touched_line = true;
      EXPECT_EQ(k.default_value, "") << "the line is removed, not rewritten";
    }
  }
  EXPECT_TRUE(wrote_section);
  EXPECT_TRUE(touched_line);
  EXPECT_NE(r.message().find("Updated exporter 'kube'"), std::string::npos) << r.message();
  // Already loaded: a reload is enough.
  EXPECT_NE(r.message().find("settings reload"), std::string::npos) << r.message();
}

// An exporter that has a section keeps it, and its timeout.
TEST_F(ExportersModule, AddOfAnExporterWithASectionUpdatesTheSection) {
  configure("node", {{"url", "http://127.0.0.1:9100/metrics"}, {"timeout", "30"}});
  ASSERT_TRUE(load());
  const exec_response r = cli(&PrometheusExporters::cli_add, "add", {"--name", "node", "--url", "http://127.0.0.1:9101/metrics"});
  EXPECT_EQ(core().updated_value("url"), "http://127.0.0.1:9101/metrics");
  EXPECT_FALSE(core().was_updated("node"));
  EXPECT_FALSE(core().was_updated("timeout"));
  EXPECT_NE(r.message().find("Updated exporter 'node'"), std::string::npos) << r.message();
}

TEST_F(ExportersModule, AddOfAnExporterOfYourOwn) {
  ASSERT_TRUE(load());
  const exec_response r = cli(&PrometheusExporters::cli_add, "add", {"--name", "kube", "--url", "http://127.0.0.1:8080/metrics", "--timeout", "30"});
  EXPECT_EQ(r.result(), PB::Common::ResultCode::OK) << r.message();
  EXPECT_EQ(core().updated_value("url"), "http://127.0.0.1:8080/metrics");
  EXPECT_EQ(core().updated_value("timeout"), "30");
}

TEST_F(ExportersModule, AddRefusesWhatLoadWouldIgnore) {
  ASSERT_TRUE(load());
  const auto refused = [this](const std::vector<std::string> &args) {
    const exec_response r = cli(&PrometheusExporters::cli_add, "add", args);
    return r.result() != PB::Common::ResultCode::OK && core().updated_settings().empty();
  };
  EXPECT_TRUE(refused({}));
  EXPECT_TRUE(refused({"--preset", "nope"}));
  EXPECT_TRUE(refused({"--name", "kube"}));
  EXPECT_TRUE(refused({"--name", "a/b", "--url", "http://127.0.0.1:1/metrics"}));
  EXPECT_TRUE(refused({"--name", "default", "--url", "http://127.0.0.1:1/metrics"}));
  EXPECT_TRUE(refused({"--name", "kube", "--url", "https://127.0.0.1:1/metrics"}));
  // The agent starts nothing: a command is not an option.
  EXPECT_TRUE(refused({"--name", "kube", "--url", "http://127.0.0.1:1/metrics", "--command", "/opt/x"}));
  EXPECT_TRUE(refused({"--name", "kube", "--url", "http://127.0.0.1:1/metrics", "--timeout", "0"}));
}
