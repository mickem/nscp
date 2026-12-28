// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The REST controllers driven through handleRequest(), the entry point the web
// server uses: routing, the grant each route asks for, argument validation and
// the JSON a client reads. The session manager and the stores are the real
// ones; only the core behind nscapi::core_wrapper is a fake.

#include <Request.h>
#include <StreamResponse.h>
#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <cstring>
#include <map>
#include <memory>
#include <nscapi/nscapi_core_wrapper.hpp>
#include <nscapi/protobuf/failures.hpp>
#include <nscapi/protobuf/health.hpp>
#include <string>
#include <vector>

#include "event_store.hpp"
#include "events_controller.hpp"
#include "failures_controller.hpp"
#include "health_controller.hpp"
#include "log_controller.hpp"
#include "login_controller.hpp"
#include "metrics_controller.hpp"
#include "openmetrics_controller.hpp"
#include "result_store.hpp"
#include "results_controller.hpp"
#include "session_manager_interface.hpp"
#include "tags_controller.hpp"

namespace json = boost::json;

namespace {

// --- a core that answers from memory ----------------------------------------

struct logged_line {
  int level;
  std::string file;
  int line;
  std::string message;
};

struct fake_core_state {
  std::vector<logged_line> log;
  std::string tags;
  // What NSAPIFailuresQuery answers, and the request it was asked with.
  std::string failures_response;
  PB::Failures::FailuresRequestMessage::Request failures_request;
  // The same for NSAPIHealthQuery.
  std::string health_response;
  PB::Health::HealthRequestMessage::Request health_request;
};
fake_core_state g_core;

void hand_back(const std::string &data, char **buffer, unsigned int *size) {
  *buffer = new char[data.size() + 1];
  std::memcpy(*buffer, data.c_str(), data.size() + 1);
  *size = static_cast<unsigned int>(data.size());
}

void fake_destroy_buffer(char **buffer) {
  delete[] *buffer;
  *buffer = nullptr;
}
void fake_simple_message(const char *, int level, const char *file, int line, const char *message) { g_core.log.push_back({level, file, line, message}); }
NSCAPI::errorReturn fake_get_tags(char **buffer, unsigned int *size) {
  hand_back(g_core.tags, buffer, size);
  return NSCAPI::api_return_codes::isSuccess;
}
NSCAPI::errorReturn fake_failures_query(const char *request, const unsigned int request_len, char **buffer, unsigned int *size) {
  PB::Failures::FailuresRequestMessage message;
  if (!message.ParseFromArray(request, static_cast<int>(request_len)) || message.payload_size() != 1) return NSCAPI::api_return_codes::hasFailed;
  g_core.failures_request = message.payload(0);
  hand_back(g_core.failures_response, buffer, size);
  return NSCAPI::api_return_codes::isSuccess;
}

NSCAPI::errorReturn fake_health_query(const char *request, const unsigned int request_len, char **buffer, unsigned int *size) {
  PB::Health::HealthRequestMessage message;
  if (!message.ParseFromArray(request, static_cast<int>(request_len)) || message.payload_size() != 1) return NSCAPI::api_return_codes::hasFailed;
  g_core.health_request = message.payload(0);
  hand_back(g_core.health_response, buffer, size);
  return NSCAPI::api_return_codes::isSuccess;
}

nscapi::core_api::FUNPTR fake_loader(const char *name) {
  const std::string n = name;
  if (n == "NSAPIDestroyBuffer") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_destroy_buffer);
  if (n == "NSAPISimpleMessage") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_simple_message);
  if (n == "NSAPIGetTags") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_get_tags);
  if (n == "NSAPIFailuresQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_failures_query);
  if (n == "NSAPIHealthQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&fake_health_query);
  return nullptr;
}

// --- fixture ----------------------------------------------------------------

const char *const kPassword = "s3cret";

class RestControllersTest : public ::testing::Test {
 protected:
  std::shared_ptr<session_manager_interface> session = std::make_shared<session_manager_interface>();
  nscapi::core_wrapper core;

  void SetUp() override {
    g_core = fake_core_state();
    core.load_endpoints(&fake_loader);
    session->set_allowed_hosts("127.0.0.1");
    session->boot();
    // The `password` header implies the user "admin"; what that user may do is
    // left to each test, so a route asking for the wrong grant is a 403 here.
    session->add_user("admin", "role", kPassword);
  }

  void grant(const std::string &name) { session->add_grant("role", name); }

  static Mongoose::Request make_request(const std::string &method, const std::string &url, const std::string &query = "", const std::string &body = "") {
    Mongoose::Request::headers_type headers;
    headers["password"] = kPassword;
    headers["Host"] = "agent:8443";
    return Mongoose::Request("127.0.0.1", true, method, url, query, headers, body);
  }

  static std::unique_ptr<Mongoose::Response> send(Mongoose::Controller &controller, Mongoose::Request request) {
    return std::unique_ptr<Mongoose::Response>(controller.handleRequest(request));
  }
  static std::unique_ptr<Mongoose::Response> send(Mongoose::Controller &controller, const std::string &method, const std::string &url,
                                                  const std::string &query = "", const std::string &body = "") {
    return send(controller, make_request(method, url, query, body));
  }

  // The described request must be refused without the grant, and without any
  // credentials at all.
  static void expect_forbidden(Mongoose::Controller &controller, const std::string &method, const std::string &url) {
    EXPECT_EQ(send(controller, method, url)->getCode(), HTTP_FORBIDDEN) << method << " " << url;
    Mongoose::Request anonymous("127.0.0.1", true, method, url, "", Mongoose::Request::headers_type(), "");
    EXPECT_EQ(send(controller, anonymous)->getCode(), HTTP_FORBIDDEN) << method << " " << url << " (anonymous)";
  }
};

json::value parse(Mongoose::Response &response) { return json::parse(response.getBody()); }

std::vector<std::string> strings_of(const json::value &list, const char *key) {
  std::vector<std::string> out;
  for (const json::value &v : list.as_array()) out.emplace_back(v.at(key).as_string().c_str());
  return out;
}

typedef std::vector<std::string> strings;

// --- /logs ------------------------------------------------------------------

class LogControllerTest : public RestControllersTest {
 protected:
  log_controller controller{2, session, &core, 1};

  void add(const std::string &level, const std::string &message, const bool is_error = false) const {
    error_handler_interface::log_entry e;
    e.type = level;
    e.message = message;
    e.file = "file.cpp";
    e.line = 7;
    e.date = "2026-01-02";
    session->add_log_message(is_error, e);
  }
  void fill(const int count) const {
    for (int i = 0; i < count; ++i) add("info", "message " + std::to_string(i));
  }
};

TEST_F(LogControllerTest, EveryRouteNeedsItsGrant) {
  add("info", "kept");
  expect_forbidden(controller, "GET", "/api/v2/logs");
  expect_forbidden(controller, "POST", "/api/v2/logs");
  expect_forbidden(controller, "DELETE", "/api/v2/logs");
  expect_forbidden(controller, "GET", "/api/v2/logs/status");
  expect_forbidden(controller, "DELETE", "/api/v2/logs/status");
  expect_forbidden(controller, "GET", "/api/v2/logs/since");
  EXPECT_TRUE(g_core.log.empty());

  grant("logs.list");
  // Reading the log is not enough to empty it, by either route.
  EXPECT_EQ(send(controller, "DELETE", "/api/v2/logs")->getCode(), HTTP_FORBIDDEN);
  EXPECT_EQ(send(controller, "DELETE", "/api/v2/logs/status")->getCode(), HTTP_FORBIDDEN);
  EXPECT_EQ(strings_of(parse(*send(controller, "GET", "/api/v2/logs")), "message"), strings{"kept"});
}

TEST_F(LogControllerTest, ListsEveryFieldOfAnEntry) {
  grant("logs.list");
  add("warning", "disk is slow");
  const json::value entries = parse(*send(controller, "GET", "/api/v2/logs"));
  ASSERT_EQ(entries.as_array().size(), 1u);
  EXPECT_EQ(entries.at(0), json::parse(R"({"file":"file.cpp","line":7,"level":"warning","date":"2026-01-02","message":"disk is slow"})"));
}

TEST_F(LogControllerTest, PagesTheLogAndSaysWhereTheNextPageIs) {
  grant("logs.list");
  fill(5);

  const auto first = send(controller, "GET", "/api/v2/logs", "page=1&per_page=2");
  EXPECT_EQ(strings_of(parse(*first), "message"), (strings{"message 0", "message 1"}));
  EXPECT_EQ(first->get_headers()["X-Pagination-Count"], "5");
  EXPECT_EQ(first->get_headers()["X-Pagination-Page"], "1");
  EXPECT_EQ(first->get_headers()["X-Pagination-Limit"], "2");
  EXPECT_NE(first->get_headers()["Link"].find("/api/v2/logs?page=2&per_page=2>; rel=\"next\""), std::string::npos) << first->get_headers()["Link"];
  EXPECT_NE(first->get_headers()["Link"].find("/api/v2/logs?page=3&per_page=2>; rel=\"last\""), std::string::npos) << first->get_headers()["Link"];

  const auto last = send(controller, "GET", "/api/v2/logs", "page=3&per_page=2");
  EXPECT_EQ(strings_of(parse(*last), "message"), strings{"message 4"});
  EXPECT_EQ(last->get_headers()["Link"].find("rel=\"next\""), std::string::npos) << last->get_headers()["Link"];
}

TEST_F(LogControllerTest, TheLevelFilterIsKeptInThePageLinks) {
  grant("logs.list");
  add("info", "a");
  add("error", "b", true);
  add("warning", "c");
  const auto response = send(controller, "GET", "/api/v2/logs", "level=error,warning");
  EXPECT_EQ(strings_of(parse(*response), "message"), (strings{"b", "c"}));
  EXPECT_NE(response->get_headers()["Link"].find("&level=error,warning>"), std::string::npos) << response->get_headers()["Link"];
}

TEST_F(LogControllerTest, RejectsAnUnreasonablePageSize) {
  grant("logs.list");
  for (const std::string size : {"0", "1", "501"}) {
    EXPECT_EQ(send(controller, "GET", "/api/v2/logs", "per_page=" + size)->getCode(), HTTP_BAD_REQUEST) << size;
    EXPECT_EQ(send(controller, "GET", "/api/v2/logs/since", "per_page=" + size)->getCode(), HTTP_BAD_REQUEST) << size;
  }
  EXPECT_EQ(send(controller, "GET", "/api/v2/logs", "per_page=500")->getCode(), HTTP_OK);
}

TEST_F(LogControllerTest, SinceReturnsTheNewEntriesAndTheIndexToPollFrom) {
  grant("logs.list");
  fill(4);
  const auto response = send(controller, "GET", "/api/v2/logs/since", "since=1");
  EXPECT_EQ(strings_of(parse(*response), "message"), (strings{"message 2", "message 3"}));
  EXPECT_EQ(response->get_headers()["X-Log-Index"], "3");
  EXPECT_NE(response->get_headers()["Link"].find("&since=1>"), std::string::npos) << response->get_headers()["Link"];

  // Nothing new: the index must stay where it was, not fall back to 0.
  const auto idle = send(controller, "GET", "/api/v2/logs/since", "since=3");
  EXPECT_TRUE(parse(*idle).as_array().empty());
  EXPECT_EQ(idle->get_headers()["X-Log-Index"], "3");
}

TEST_F(LogControllerTest, SinceAdvertisesTheNextPage) {
  grant("logs.list");
  fill(6);
  const auto response = send(controller, "GET", "/api/v2/logs/since", "since=0&per_page=2");
  EXPECT_EQ(response->get_headers()["X-Pagination-Count"], "5");
  EXPECT_NE(response->get_headers()["Link"].find("/api/v2/logs/since?page=2&per_page=2&since=0>; rel=\"next\""), std::string::npos)
      << response->get_headers()["Link"];
}

TEST_F(LogControllerTest, PostWritesToTheAgentLog) {
  grant("logs.put");
  EXPECT_EQ(send(controller, "POST", "/api/v2/logs", "", R"({"file":"probe.sh","line":12,"level":"warning","message":"hello"})")->getCode(), HTTP_OK);
  ASSERT_EQ(g_core.log.size(), 1u);
  EXPECT_EQ(g_core.log[0].level, NSCAPI::log_level::warning);
  EXPECT_EQ(g_core.log[0].file, "probe.sh");
  EXPECT_EQ(g_core.log[0].line, 12);
  EXPECT_EQ(g_core.log[0].message, "hello");
}

TEST_F(LogControllerTest, PostFillsInWhatWasLeftOut) {
  grant("logs.put");
  EXPECT_EQ(send(controller, "POST", "/api/v2/logs", "", "{}")->getCode(), HTTP_OK);
  ASSERT_EQ(g_core.log.size(), 1u);
  EXPECT_EQ(g_core.log[0].level, NSCAPI::log_level::error);
  EXPECT_EQ(g_core.log[0].file, "REST");
  EXPECT_EQ(g_core.log[0].line, 0);
  EXPECT_EQ(g_core.log[0].message, "no message");
}

TEST_F(LogControllerTest, PostRejectsABodyItCannotRead) {
  grant("logs.put");
  for (const std::string body : {"", "not json", "[]", R"({"message":12})", R"({"line":"twelve"})"}) {
    EXPECT_EQ(send(controller, "POST", "/api/v2/logs", "", body)->getCode(), HTTP_BAD_REQUEST) << body;
  }
  EXPECT_TRUE(g_core.log.empty());
}

TEST_F(LogControllerTest, StatusCountsErrorsUntilItIsReset) {
  grant("logs.list");
  grant("logs.delete");
  add("error", "first", true);
  add("info", "fine");
  add("error", "second", true);
  EXPECT_EQ(parse(*send(controller, "GET", "/api/v2/logs/status")), json::parse(R"({"errors":2,"last_error":"second"})"));
  EXPECT_EQ(send(controller, "DELETE", "/api/v2/logs/status")->getCode(), HTTP_OK);
  EXPECT_EQ(parse(*send(controller, "GET", "/api/v2/logs/status")), json::parse(R"({"errors":0,"last_error":""})"));
}

TEST_F(LogControllerTest, FilteredAndSincePagesDoNotOverlap) {
  grant("logs.list");
  fill(5);
  EXPECT_EQ(strings_of(parse(*send(controller, "GET", "/api/v2/logs", "level=info&page=2&per_page=2")), "message"), (strings{"message 2", "message 3"}));
  EXPECT_EQ(strings_of(parse(*send(controller, "GET", "/api/v2/logs/since", "since=0&page=2&per_page=2")), "message"), (strings{"message 3", "message 4"}));
}

TEST_F(LogControllerTest, TheLastPageLinkNamesAPageWithEntries) {
  grant("logs.list");
  const auto last_page_is = [this](const std::string &url, const std::string &query, const std::string &page) {
    const auto response = send(controller, "GET", url, query);
    const std::string link = response->get_headers()["Link"];
    EXPECT_NE(link.find("<https://agent:8443" + url + "?page=" + page + "&"), std::string::npos) << link;
    EXPECT_EQ(link.find("rel=\"next\""), std::string::npos) << link;
  };
  last_page_is("/api/v2/logs", "page=1&per_page=2", "1");
  fill(5);
  // Four entries are newer than index 0, five in all.
  last_page_is("/api/v2/logs", "page=1&per_page=5", "1");
  last_page_is("/api/v2/logs/since", "since=0&page=2&per_page=2", "2");
}

TEST_F(LogControllerTest, DeleteEmptiesTheLog) {
  grant("logs.list");
  grant("logs.delete");
  fill(3);
  EXPECT_EQ(parse(*send(controller, "DELETE", "/api/v2/logs")), json::parse(R"({"count":0})"));
  EXPECT_TRUE(parse(*send(controller, "GET", "/api/v2/logs")).as_array().empty());
}

TEST_F(LogControllerTest, TheV1PrefixIsServedToo) {
  grant("logs.list");
  fill(1);
  log_controller v1(1, session, &core, 1);
  EXPECT_TRUE(v1.handles("GET", "/api/v1/logs"));
  EXPECT_FALSE(v1.handles("GET", "/api/v2/logs"));
  EXPECT_EQ(parse(*send(v1, "GET", "/api/v1/logs")).as_array().size(), 1u);
}

// --- /results ---------------------------------------------------------------

class ResultsControllerTest : public RestControllersTest {
 protected:
  std::shared_ptr<result_store> store = std::make_shared<result_store>();
  results_controller controller{2, session, store};

  void SetUp() override {
    RestControllersTest::SetUp();
    store->set_enabled(true);
    store->set_clear_on_poll(false);
  }

  void submit(const std::string &host, const std::string &command, const int status, const std::int64_t when = result_store_now()) const {
    result_store::result_entry e;
    e.key = host + "/" + command;
    e.channel = "WEB";
    e.host = host;
    e.command = command;
    e.status = status;
    e.message = command + " on " + host;
    ASSERT_TRUE(store->submit(e, when));
  }
  strings keys(const std::string &query) { return strings_of(parse(*send(controller, "GET", "/api/v2/results", query)), "key"); }
};

TEST_F(ResultsControllerTest, EveryRouteNeedsItsGrant) {
  submit("srv1", "check_cpu", 0);
  expect_forbidden(controller, "GET", "/api/v2/results");
  expect_forbidden(controller, "DELETE", "/api/v2/results");
  expect_forbidden(controller, "GET", "/api/v2/results/srv1/check_cpu");
  expect_forbidden(controller, "DELETE", "/api/v2/results/srv1/check_cpu");
  EXPECT_EQ(store->size(), 1u);
}

TEST_F(ResultsControllerTest, ADisabledCacheSaysHowToTurnItOn) {
  grant("results.*");
  store->set_enabled(false);
  for (const std::string method : {"GET", "DELETE"}) {
    for (const std::string url : {"/api/v2/results", "/api/v2/results/srv1/check_cpu"}) {
      const auto response = send(controller, method, url);
      EXPECT_EQ(response->getCode(), HTTP_SERVICE_UNAVAILABLE) << method << " " << url;
      EXPECT_NE(response->getBody().find("/settings/WEB/server/results"), std::string::npos);
    }
  }
}

TEST_F(ResultsControllerTest, RendersAResult) {
  grant("results.*");
  submit("srv 1", "check_cpu", 2, result_store_now() - 60);
  const json::value entry = parse(*send(controller, "GET", "/api/v2/results/srv%201/check_cpu"));
  EXPECT_EQ(entry.at("key"), "srv 1/check_cpu");
  EXPECT_EQ(entry.at("status"), 2);
  EXPECT_EQ(entry.at("result"), "CRITICAL");
  EXPECT_EQ(entry.at("message"), "check_cpu on srv 1");
  EXPECT_GE(entry.at("age").as_int64(), 60);
  EXPECT_NE(entry.at("last_seen_date"), "");
  // The advertised URL has to be one a client can fetch: the space is encoded.
  const std::string url(entry.at("result_url").as_string().c_str());
  EXPECT_NE(url.find("/api/v2/results/srv%201/check_cpu"), std::string::npos) << url;
}

TEST_F(ResultsControllerTest, NamesEveryStatus) {
  grant("results.*");
  for (int status = 0; status < 4; ++status) submit("srv", "check_" + std::to_string(status), status);
  EXPECT_EQ(strings_of(parse(*send(controller, "GET", "/api/v2/results")), "result"), (strings{"OK", "WARNING", "CRITICAL", "UNKNOWN"}));
}

TEST_F(ResultsControllerTest, FiltersByFieldAndStatus) {
  grant("results.*");
  submit("srv1", "check_cpu", 0);
  submit("srv1", "check_disk", 2);
  submit("srv10", "check_disk", 1);
  submit("srv10", "check_mem", 3);

  EXPECT_EQ(keys("host=srv1"), (strings{"srv1/check_cpu", "srv1/check_disk"}));
  EXPECT_EQ(keys("command=check_disk"), (strings{"srv1/check_disk", "srv10/check_disk"}));
  EXPECT_TRUE(keys("channel=other").empty());
  EXPECT_TRUE(keys("alias=other").empty());
  // The words, their short forms and the Nagios numbers are the same query.
  for (const std::string status : {"critical", "CRIT", "2"}) EXPECT_EQ(keys("status=" + status), strings{"srv1/check_disk"}) << status;
  for (const std::string status : {"warning", "warn", "1"}) EXPECT_EQ(keys("status=" + status), strings{"srv10/check_disk"}) << status;
  for (const std::string status : {"unknown", "3"}) EXPECT_EQ(keys("status=" + status), strings{"srv10/check_mem"}) << status;
  EXPECT_EQ(keys("status=ok,critical"), (strings{"srv1/check_cpu", "srv1/check_disk"}));

  const auto invalid = send(controller, "GET", "/api/v2/results", "status=critical,bad");
  EXPECT_EQ(invalid->getCode(), HTTP_BAD_REQUEST);
  EXPECT_NE(invalid->getBody().find("bad"), std::string::npos);
}

TEST_F(ResultsControllerTest, ADrainingPollConsumesOnlyWhatItReported) {
  grant("results.*");
  store->set_clear_on_poll(true);
  submit("srv1", "check_cpu", 0);
  submit("srv2", "check_cpu", 0);

  const auto drained = send(controller, "GET", "/api/v2/results", "host=srv1");
  EXPECT_EQ(drained->get_headers()["X-Result-Count"], "1");
  EXPECT_EQ(drained->get_headers()["X-Result-Drained"], "true");

  store->set_clear_on_poll(false);
  const auto rest = send(controller, "GET", "/api/v2/results");
  EXPECT_EQ(rest->get_headers()["X-Result-Drained"], "false");
  EXPECT_EQ(strings_of(parse(*rest), "key"), strings{"srv2/check_cpu"});
}

TEST_F(ResultsControllerTest, DeletesOneOrAll) {
  grant("results.*");
  submit("srv1", "check_cpu", 0);
  submit("srv2", "check_cpu", 0);
  submit("srv3", "check_cpu", 0);

  EXPECT_EQ(parse(*send(controller, "DELETE", "/api/v2/results/srv1/check_cpu")), json::parse(R"({"removed":1})"));
  EXPECT_EQ(send(controller, "DELETE", "/api/v2/results/srv1/check_cpu")->getCode(), HTTP_NOT_FOUND);
  EXPECT_EQ(send(controller, "GET", "/api/v2/results/srv1/check_cpu")->getCode(), HTTP_NOT_FOUND);
  EXPECT_EQ(parse(*send(controller, "DELETE", "/api/v2/results")), json::parse(R"({"removed":2})"));
  EXPECT_EQ(store->size(), 0u);
}

// --- /failures --------------------------------------------------------------

class FailuresControllerTest : public RestControllersTest {
 protected:
  failures_controller controller{2, session, &core, 1};
  PB::Failures::FailuresResponseMessage answer;
  PB::Failures::FailuresResponseMessage::Response *payload = answer.add_payload();

  PB::Failures::FailedCheck *add(const unsigned long long index, const std::string &command, const PB::Common::ResultCode result,
                                 const std::string &alias = "") {
    PB::Failures::FailedCheck *entry = payload->add_entries();
    entry->set_index(index);
    entry->set_timestamp(1700000000);
    entry->set_subject("WEBServer:admin");
    entry->mutable_response()->set_command(command);
    entry->mutable_response()->set_alias(alias);
    entry->mutable_response()->set_result(result);
    entry->mutable_response()->add_lines()->set_message(command + " failed");
    return entry;
  }
  void publish() const { g_core.failures_response = answer.SerializeAsString(); }
  strings commands(const std::string &query) { return strings_of(parse(*send(controller, "GET", "/api/v2/failures", query)).at("entries"), "command"); }
};

TEST_F(FailuresControllerTest, EveryRouteNeedsItsGrant) {
  publish();
  expect_forbidden(controller, "GET", "/api/v2/failures");
  expect_forbidden(controller, "DELETE", "/api/v2/failures");
  expect_forbidden(controller, "GET", "/api/v2/failures/1/context");
  grant("failures.list");
  EXPECT_EQ(send(controller, "DELETE", "/api/v2/failures")->getCode(), HTTP_FORBIDDEN);
}

TEST_F(FailuresControllerTest, ACoreWithoutTheLogReadsAsSwitchedOff) {
  grant("failures.list");
  const json::value body = parse(*send(controller, "GET", "/api/v2/failures"));
  EXPECT_EQ(body.at("enabled"), false);
  EXPECT_EQ(body.at("arguments_mode"), "none");
  EXPECT_EQ(body.at("count"), 0);
  EXPECT_TRUE(body.at("entries").as_array().empty());
}

TEST_F(FailuresControllerTest, DescribesTheLogAndItsEntries) {
  grant("failures.list");
  payload->set_enabled(true);
  payload->set_max_entries(50);
  payload->set_statuses("warning,critical");
  payload->set_last_index(9);
  payload->set_dropped(4);
  add(9, "check_disk", PB::Common::ResultCode::CRITICAL);
  publish();

  const auto response = send(controller, "GET", "/api/v2/failures");
  EXPECT_EQ(response->get_headers()["X-Result-Count"], "1");
  const json::value body = parse(*response);
  EXPECT_EQ(body.at("enabled"), true);
  EXPECT_EQ(body.at("max_entries"), 50);
  EXPECT_EQ(body.at("statuses"), "warning,critical");
  EXPECT_EQ(body.at("last_index"), 9);
  EXPECT_EQ(body.at("dropped"), 4);
  const json::value &entry = body.at("entries").at(0);
  EXPECT_EQ(entry.at("index"), 9);
  EXPECT_EQ(entry.at("subject"), "WEBServer:admin");
  EXPECT_EQ(entry.at("result"), "CRITICAL");
  EXPECT_EQ(entry.at("message"), "check_disk failed");
  EXPECT_GT(entry.at("age").as_int64(), 0);
  EXPECT_NE(entry.at("date"), "");
  // Not recorded is not the same as "none were given": no key at all.
  EXPECT_FALSE(entry.as_object().contains("arguments"));
}

TEST_F(FailuresControllerTest, TheArgumentsModeOfAnOlderCoreIsDerived) {
  grant("failures.list");
  publish();
  EXPECT_EQ(parse(*send(controller, "GET", "/api/v2/failures")).at("arguments_mode"), "none");
  payload->set_arguments_recorded(true);
  publish();
  EXPECT_EQ(parse(*send(controller, "GET", "/api/v2/failures")).at("arguments_mode"), "all");
  payload->set_arguments_mode("masked");
  publish();
  EXPECT_EQ(parse(*send(controller, "GET", "/api/v2/failures")).at("arguments_mode"), "masked");
}

TEST_F(FailuresControllerTest, FiltersByStatusAndCommand) {
  grant("failures.list");
  add(5, "check_disk", PB::Common::ResultCode::CRITICAL);
  add(4, "check_cpu", PB::Common::ResultCode::WARNING, "Load");
  add(3, "check_ping", PB::Common::ResultCode::UNKNOWN);
  add(2, "check_disk", PB::Common::ResultCode::WARNING);
  publish();

  for (const std::string status : {"warning", "WARN", "1"}) EXPECT_EQ(commands("status=" + status), (strings{"check_cpu", "check_disk"})) << status;
  for (const std::string status : {"critical", "crit", "2"}) EXPECT_EQ(commands("status=" + status), strings{"check_disk"}) << status;
  for (const std::string status : {"unknown", "3"}) EXPECT_EQ(commands("status=" + status), strings{"check_ping"}) << status;
  for (const std::string status : {"ok", "0"}) EXPECT_TRUE(commands("status=" + status).empty()) << status;
  EXPECT_EQ(commands("command=CHECK_DISK").size(), 2u);
  EXPECT_EQ(commands("command=load"), strings{"check_cpu"});  // the alias matches as well
}

TEST_F(FailuresControllerTest, TheLimitIsAppliedAfterTheFilter) {
  grant("failures.list");
  add(5, "check_cpu", PB::Common::ResultCode::WARNING);
  add(4, "check_disk", PB::Common::ResultCode::CRITICAL);
  add(3, "check_ping", PB::Common::ResultCode::CRITICAL);
  publish();

  EXPECT_EQ(commands("since=2&limit=1&status=critical"), strings{"check_disk"});
  // The core must not cut the list first, or the critical one is lost.
  EXPECT_EQ(g_core.failures_request.limit(), 0u);
  EXPECT_EQ(g_core.failures_request.since(), 2u);

  commands("limit=2");
  EXPECT_EQ(g_core.failures_request.limit(), 2u);
}

TEST_F(FailuresControllerTest, RejectsArgumentsItCannotRead) {
  grant("failures.list");
  publish();
  for (const std::string query : {"since=x", "since=-1", "limit=x", "status=bad"}) {
    EXPECT_EQ(send(controller, "GET", "/api/v2/failures", query)->getCode(), HTTP_BAD_REQUEST) << query;
  }
  EXPECT_EQ(send(controller, "GET", "/api/v2/failures/0/context")->getCode(), HTTP_BAD_REQUEST);
  EXPECT_EQ(send(controller, "GET", "/api/v2/failures/99999999999999999999999/context")->getCode(), HTTP_BAD_REQUEST);
}

TEST_F(FailuresControllerTest, AContextIsNotFoundOnlyWhenTheEntryIsGone) {
  grant("failures.list");
  publish();
  EXPECT_EQ(send(controller, "GET", "/api/v2/failures/7/context")->getCode(), HTTP_NOT_FOUND);
  EXPECT_EQ(g_core.failures_request.index(), 7u);
  EXPECT_TRUE(g_core.failures_request.include_context());

  // The entry exists but its snapshot was evicted: a 200 that says so.
  add(7, "check_cpu", PB::Common::ResultCode::WARNING)->mutable_context()->set_state(PB::Failures::MetricsContext::EVICTED);
  publish();
  const auto response = send(controller, "GET", "/api/v2/failures/7/context");
  EXPECT_EQ(response->getCode(), HTTP_OK);
  const json::value body = parse(*response);
  EXPECT_EQ(body.at("index"), 7);
  EXPECT_EQ(body.at("state"), "evicted");
  EXPECT_FALSE(body.as_object().contains("metrics"));
}

TEST_F(FailuresControllerTest, AContextCarriesTheMetricsAndWhatTheyMean) {
  grant("failures.list");
  PB::Failures::FailedCheck *entry = add(7, "check_cpu", PB::Common::ResultCode::WARNING);
  entry->mutable_context()->set_state(PB::Failures::MetricsContext::CAPTURED);
  PB::Metrics::MetricsBundle *bundle = entry->mutable_context()->mutable_metrics()->add_payload()->add_bundles();
  bundle->set_key("system");
  PB::Metrics::Metric *metric = bundle->add_value();
  metric->set_key("load");
  metric->set_desc("Load average");
  metric->mutable_gauge_value()->set_value(1.5);
  entry->mutable_diagnostics()->set_state(PB::Failures::DiagnosticsContext::CAPTURED);
  entry->mutable_diagnostics()->mutable_snapshot();
  publish();

  const json::value described = parse(*send(controller, "GET", "/api/v2/failures/7/context"));
  EXPECT_EQ(described.at("state"), "captured");
  EXPECT_EQ(described.at("metrics").at("system.load"), 1.5);
  EXPECT_TRUE(described.at("metadata").as_object().contains("system.load"));
  EXPECT_TRUE(described.at("diagnostics").as_object().contains("sections"));

  const json::value plain = parse(*send(controller, "GET", "/api/v2/failures/7/context", "meta=0"));
  EXPECT_TRUE(plain.as_object().contains("metrics"));
  EXPECT_FALSE(plain.as_object().contains("metadata"));
}

TEST_F(FailuresControllerTest, ClearingReportsWhatWasRemoved) {
  grant("failures.delete");
  EXPECT_EQ(send(controller, "DELETE", "/api/v2/failures")->getCode(), HTTP_SERVER_ERROR);

  payload->set_enabled(true);
  payload->set_removed(3);
  publish();
  const json::value body = parse(*send(controller, "DELETE", "/api/v2/failures"));
  EXPECT_EQ(body.at("removed"), 3);
  EXPECT_EQ(body.at("enabled"), true);
  EXPECT_EQ(g_core.failures_request.command(), PB::Failures::FailuresRequestMessage::Request::CLEAR);
}

// --- /events ----------------------------------------------------------------

TEST_F(RestControllersTest, EventsAreListedAndDrainedByADelete) {
  const auto events = std::make_shared<event_store>();
  events_controller controller(2, session, events);
  events->add("disk", {{"drive", "c:"}});
  expect_forbidden(controller, "GET", "/api/v2/events");
  expect_forbidden(controller, "DELETE", "/api/v2/events");
  EXPECT_EQ(events->size(), 1u);

  grant("events.*");
  for (int i = 0; i < 2; ++i) {
    const json::value listed = parse(*send(controller, "GET", "/api/v2/events"));
    ASSERT_EQ(listed.as_array().size(), 1u);
    EXPECT_EQ(listed.at(0).at("event"), "disk");
    EXPECT_EQ(listed.at(0).at("data").at("drive"), "c:");
  }
  // The delete hands back what it removed.
  EXPECT_EQ(parse(*send(controller, "DELETE", "/api/v2/events")).as_array().size(), 1u);
  EXPECT_TRUE(parse(*send(controller, "GET", "/api/v2/events")).as_array().empty());
}

// --- /login -----------------------------------------------------------------

TEST_F(RestControllersTest, LoginHandsOutATokenAndLogoutRevokesIt) {
  login_controller controller(2, session);
  expect_forbidden(controller, "GET", "/api/v2/login");

  grant("login.get");
  const json::value login = parse(*send(controller, "GET", "/api/v2/login"));
  EXPECT_EQ(login.at("user"), "admin");
  const std::string token(login.at("key").as_string().c_str());
  ASSERT_FALSE(token.empty());
  EXPECT_TRUE(session->validate_token(token));

  Mongoose::Request::headers_type headers;
  headers["Authorization"] = "Bearer " + token;
  const auto logout = send(controller, Mongoose::Request("127.0.0.1", true, "DELETE", "/api/v2/login", "", headers, ""));
  EXPECT_EQ(logout->getCode(), HTTP_OK);
  EXPECT_FALSE(session->validate_token(token));
}

// --- /metrics and /openmetrics ----------------------------------------------

TEST_F(RestControllersTest, MetricsAreFlatUnlessMetadataIsAskedFor) {
  session->set_metrics(R"({"a":1})", R"({"a":{"help":"A"}})", "om", "prom");
  metrics_controller controller(2, session, &core, 1);
  expect_forbidden(controller, "GET", "/api/v2/metrics");

  grant("metrics.list");
  for (const std::string query : {"", "meta=0", "meta"}) {
    EXPECT_EQ(parse(*send(controller, "GET", "/api/v2/metrics", query)), json::parse(R"({"a":1})")) << query;
  }
  for (const std::string query : {"meta=1", "meta=TRUE", "meta=yes"}) {
    const json::value body = parse(*send(controller, "GET", "/api/v2/metrics", query));
    EXPECT_EQ(body.at("metrics").at("a"), 1) << query;
    EXPECT_EQ(body.at("metadata").at("a").at("help"), "A") << query;
  }
}

TEST_F(RestControllersTest, AnUnchangedMetricsBodyIsNotSentAgain) {
  session->set_metrics(R"({"a":1})", "{}", "om", "prom");
  grant("metrics.list");
  metrics_controller controller(2, session, &core, 1);
  const std::string etag = send(controller, "GET", "/api/v2/metrics")->get_headers()["ETag"];
  ASSERT_FALSE(etag.empty());

  Mongoose::Request again = make_request("GET", "/api/v2/metrics");
  again.get_headers()["If-None-Match"] = etag;
  const auto cached = send(controller, again);
  EXPECT_EQ(cached->getCode(), HTTP_NOT_MODIFIED);
  EXPECT_EQ(cached->getBody(), "");

  session->set_metrics(R"({"a":2})", "{}", "om", "prom");
  EXPECT_EQ(send(controller, again)->getCode(), HTTP_OK);
}

TEST_F(RestControllersTest, OpenMetricsAnswersInTheDialectTheScraperAskedFor) {
  session->set_metrics("{}", "{}", "openmetrics body", "prometheus body");
  openmetrics_controller controller(2, session, &core, 1);
  expect_forbidden(controller, "GET", "/api/v2/openmetrics");

  grant("openmetrics.list");
  const auto prometheus = send(controller, "GET", "/api/v2/openmetrics");
  EXPECT_EQ(prometheus->getBody(), "prometheus body");
  EXPECT_EQ(prometheus->get_headers()["Content-Type"].find("text/plain; version=0.0.4"), 0u);
  EXPECT_EQ(prometheus->get_headers()["Vary"], "Accept");

  Mongoose::Request request = make_request("GET", "/api/v2/openmetrics");
  request.get_headers()["Accept"] = "application/openmetrics-text;version=1.0.0,text/plain;q=0.5";
  const auto openmetrics = send(controller, request);
  EXPECT_EQ(openmetrics->getBody(), "openmetrics body");
  EXPECT_EQ(openmetrics->get_headers()["Content-Type"].find("application/openmetrics-text; version=1.0.0"), 0u);
}

// --- /health ----------------------------------------------------------------

class HealthControllerTest : public RestControllersTest {
 protected:
  health_controller controller{2, session, &core, 1};
  PB::Health::HealthResponseMessage answer;
  PB::Health::HealthResponseMessage::Response *payload = answer.add_payload();

  void publish() const { g_core.health_response = answer.SerializeAsString(); }
};

TEST_F(HealthControllerTest, NeedsAGrantOfItsOwn) {
  publish();
  expect_forbidden(controller, "GET", "/api/v2/health");
  grant("failures.list");
  EXPECT_EQ(send(controller, "GET", "/api/v2/health")->getCode(), HTTP_FORBIDDEN);
  grant("health.get");
  EXPECT_EQ(send(controller, "GET", "/api/v2/health")->getCode(), HTTP_OK);
}

TEST_F(HealthControllerTest, ACoreWithoutHealthReadsAsSwitchedOff) {
  grant("health.get");
  const json::value body = parse(*send(controller, "GET", "/api/v2/health"));
  EXPECT_EQ(body.at("enabled"), false);
  EXPECT_EQ(body.at("state"), "disabled");
  EXPECT_EQ(body.at("result"), "UNKNOWN") << "not knowing is not OK";
  EXPECT_EQ(body.at("status"), 3);
  EXPECT_TRUE(body.at("checks").as_array().empty());
}

TEST_F(HealthControllerTest, DescribesTheOverallStatusAndTheFailingChecks) {
  grant("health.get");
  payload->set_enabled(true);
  payload->set_status(PB::Common::ResultCode::CRITICAL);
  payload->set_since(1700000000);
  payload->set_duration(60);
  payload->set_revision(7);
  payload->set_remove_after(3600);
  payload->mutable_counts()->set_total(3);
  payload->mutable_counts()->set_ok(2);
  payload->mutable_counts()->set_critical(1);
  PB::Health::CheckState *check = payload->add_checks();
  check->set_id(4);
  check->set_name("disk");
  check->set_command("check_drive");
  check->set_kind(PB::Health::CheckState::PASSIVE);
  check->set_status(PB::Common::ResultCode::CRITICAL);
  check->set_confirmed(true);
  check->set_changed(true);
  check->set_previous(PB::Common::ResultCode::WARNING);
  check->set_message("full");
  check->add_arguments("drive=c:");
  publish();

  const json::value body = parse(*send(controller, "GET", "/api/v2/health"));
  EXPECT_FALSE(g_core.health_request.include_ok());
  EXPECT_EQ(body.at("state"), "degraded");
  EXPECT_EQ(body.at("status"), 2);
  EXPECT_EQ(body.at("result"), "CRITICAL");
  EXPECT_EQ(body.at("since"), 1700000000);
  EXPECT_EQ(body.at("duration"), 60);
  EXPECT_EQ(body.at("revision"), 7);
  EXPECT_EQ(body.at("remove_after"), 3600);
  EXPECT_EQ(body.at("counts"), json::parse(R"({"total":3,"ok":2,"warning":0,"critical":1,"unknown":0,"pending":0})"));
  ASSERT_EQ(body.at("checks").as_array().size(), 1u);
  const json::value first = body.at("checks").at(0);
  EXPECT_EQ(first.at("id"), 4);
  EXPECT_EQ(first.at("name"), "disk");
  EXPECT_EQ(first.at("kind"), "passive");
  EXPECT_EQ(first.at("result"), "CRITICAL");
  EXPECT_EQ(first.at("previous_result"), "WARNING");
  EXPECT_EQ(first.at("message"), "full");
  EXPECT_EQ(first.at("arguments"), json::parse(R"(["drive=c:"])"));
}

TEST_F(HealthControllerTest, AllAsksForEveryCheck) {
  grant("health.get");
  payload->set_enabled(true);
  publish();
  EXPECT_EQ(parse(*send(controller, "GET", "/api/v2/health", "all=true")).at("state"), "ok");
  EXPECT_TRUE(g_core.health_request.include_ok());
  send(controller, "GET", "/api/v2/health", "all=0");
  EXPECT_FALSE(g_core.health_request.include_ok());
  EXPECT_EQ(send(controller, "GET", "/api/v2/health", "all=maybe")->getCode(), HTTP_BAD_REQUEST);
}

// --- /tags ------------------------------------------------------------------

TEST_F(RestControllersTest, TagsArePassedThroughFromTheCore) {
  g_core.tags = R"({"drives":"c:,d:"})";
  tags_controller controller(2, session, &core, 1);
  expect_forbidden(controller, "GET", "/api/v2/tags");
  grant("tags.get");
  EXPECT_EQ(send(controller, "GET", "/api/v2/tags")->getBody(), g_core.tags);
}

}  // namespace
