// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

/*
 * Integration tests for Mongoose::ServerBeastImpl — the Boost.Beast
 * implementation of `Mongoose::Server`. These mirror the assertions in
 * Server_test.cpp but talk to the server via a synchronous Beast client
 * so the suite never depends on mongoose, and exercise `ServerBeastImpl`
 * directly (bypassing the `make_server` factory).
 */

#include "ServerBeastImpl.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/thread/thread.hpp>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "MatchController.h"
#include "Request.h"
#include "RequestHandler.h"
#include "Response.h"
#include "Server.h"
#include "StreamResponse.h"

#ifdef _WIN32
#include <process.h>
#define MWT_GETPID _getpid
#else
#include <unistd.h>
#define MWT_GETPID getpid
#endif

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = boost::beast::http;
using tcp = boost::asio::ip::tcp;

using Mongoose::MatchController;
using Mongoose::Request;
using Mongoose::RequestHandlerBase;
using Mongoose::Response;
using Mongoose::ServerBeastImpl;
using Mongoose::StreamResponse;
using Mongoose::WebLogger;
using Mongoose::WebLoggerPtr;

namespace {

class CollectingLogger : public WebLogger {
 public:
  void log_error(const std::string& m) override {
    std::lock_guard<std::mutex> g(mu);
    errors.push_back(m);
  }
  void log_info(const std::string& m) override {
    std::lock_guard<std::mutex> g(mu);
    infos.push_back(m);
  }
  void log_debug(const std::string& m) override {
    std::lock_guard<std::mutex> g(mu);
    debugs.push_back(m);
  }
  std::size_t error_count() {
    std::lock_guard<std::mutex> g(mu);
    return errors.size();
  }
  std::mutex mu;
  std::vector<std::string> errors;
  std::vector<std::string> infos;
  std::vector<std::string> debugs;
};

class FixedHandler : public RequestHandlerBase {
 public:
  FixedHandler(int code, std::string body) : code(code), body(std::move(body)) {}
  Response* process(Request& request) override {
    {
      // The worker-thread tests call one handler from several threads.
      std::lock_guard<std::mutex> g(mu);
      last_method = request.getMethod();
      last_url = request.getUrl();
    }
    auto* r = new StreamResponse(code);
    r->setCode(code, "OK");
    r->append(body);
    return r;
  }
  int code;
  std::string body;
  std::string last_method;
  std::string last_url;
  std::mutex mu;
};

class CookieHandler : public RequestHandlerBase {
 public:
  CookieHandler(std::string name, std::string value, Response::cookie_attrs attrs) : name(std::move(name)), value(std::move(value)), attrs(std::move(attrs)) {}
  Response* process(Request& /*request*/) override {
    auto* r = new StreamResponse(200);
    r->setCode(200, "OK");
    r->setCookie(name, value, attrs);
    r->append("ok");
    return r;
  }
  std::string name;
  std::string value;
  Response::cookie_attrs attrs;
};

int choose_port_base() {
  const int pid = static_cast<int>(MWT_GETPID());
  // Offset from Server_test.cpp's range (38000+pid%1000) so the two
  // suites don't collide when run in the same process or in parallel.
  return 40000 + (pid % 1000);
}

std::string bind_url(const int port) { return "http://127.0.0.1:" + std::to_string(port); }

// Start `server` on `port`, falling back to successive ports when the bind
// fails. The fixed test ports sit inside the Linux ephemeral port range
// (32768-60999 by default), so on a busy CI runner an unrelated outgoing
// connection can occasionally hold the port — EADDRINUSE that SO_REUSEADDR
// cannot paper over. start() is synchronous through open/bind/listen and
// logs an error on every failure path before returning, so "no new error
// logged" means the acceptor is listening. Returns the port actually bound.
int start_listening(ServerBeastImpl& server, const std::shared_ptr<CollectingLogger>& logger, int port, bool scheme_less = false) {
  for (int attempt = 0; attempt < 40; ++attempt, ++port) {
    const std::size_t errors_before = logger->error_count();
    server.start(scheme_less ? "127.0.0.1:" + std::to_string(port) : bind_url(port));
    if (logger->error_count() == errors_before) return port;
  }
  ADD_FAILURE() << "no bindable port found in [" << (port - 40) << ", " << port << ")";
  return port;
}

struct ServerFixture {
  std::shared_ptr<CollectingLogger> logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server{new ServerBeastImpl(logger)};

  // Returns the port actually bound (shifted from `port` on a bind collision).
  int start(int port, MatchController* controller) const {
    server->registerController(controller);  // ownership transferred
    return start_listening(*server, logger, port);
  }
};

// Synchronous Beast client: opens a TCP connection, sends `req`, reads
// the response, returns the parsed result. Bounded by a per-call timeout
// driven by tcp_stream::expires_after.
struct RawResponse {
  int status = 0;
  std::string body;
  std::vector<std::string> set_cookies;
  std::vector<std::pair<std::string, std::string>> headers;
  // Whether the answer lets the client keep the connection (its Connection
  // header read against its HTTP version).
  bool keep_alive = false;
  bool received = false;
  bool error = false;
};

RawResponse beast_fetch(const std::string& host, int port, const std::string& target,
                        const std::vector<std::pair<std::string, std::string>>& extra_headers = {}) {
  RawResponse out;
  try {
    asio::io_context ioc;
    tcp::resolver resolver(ioc);
    const auto endpoints = resolver.resolve(host, std::to_string(port));
    beast::tcp_stream stream(ioc);
    stream.expires_after(std::chrono::seconds(2));
    stream.connect(endpoints);

    http::request<http::string_body> req{http::verb::get, target, 11};
    req.set(http::field::host, host + ":" + std::to_string(port));
    req.set(http::field::user_agent, "ServerBeastImpl_test/1");
    // insert(), not set(): a header sent twice has to arrive twice.
    for (const auto& h : extra_headers) req.insert(h.first, h.second);
    req.keep_alive(false);

    stream.expires_after(std::chrono::seconds(2));
    http::write(stream, req);

    beast::flat_buffer buffer;
    http::response<http::string_body> res;
    stream.expires_after(std::chrono::seconds(2));
    http::read(stream, buffer, res);

    out.status = static_cast<int>(res.result_int());
    out.body = res.body();
    for (const auto& f : res) {
      out.headers.emplace_back(std::string(f.name_string()), std::string(f.value()));
      if (f.name() == http::field::set_cookie) {
        out.set_cookies.emplace_back(f.value());
      }
    }
    out.received = true;

    boost::system::error_code ec;
    stream.socket().shutdown(tcp::socket::shutdown_both, ec);
  } catch (const std::exception&) {
    out.error = true;
  }
  return out;
}

// Wait until the server is accepting on `port` (a TCP connect succeeds)
// or the deadline expires. The accept coroutine is spawned via
// asio::spawn and listen() returns synchronously, so this normally
// returns on the first attempt — but the loop keeps the test robust
// against scheduler jitter on busy CI runners.
bool wait_listening(int port, std::chrono::milliseconds deadline) {
  const auto end = std::chrono::steady_clock::now() + deadline;
  while (std::chrono::steady_clock::now() < end) {
    try {
      asio::io_context ioc;
      tcp::socket sock(ioc);
      sock.connect(tcp::endpoint(asio::ip::make_address("127.0.0.1"), port));
      // The test ports sit in the Linux ephemeral range, so a connect to a
      // port nothing listens on can be handed that same port as its source
      // and connect to itself (TCP simultaneous open). That is not a
      // listener, and a negative probe retrying for 300 ms hit it on CI.
      if (sock.local_endpoint() == sock.remote_endpoint()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        continue;
      }
      return true;
    } catch (const std::exception&) {
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
  }
  return false;
}

}  // namespace

// ---- Factory / lifecycle (no network) -------------------------------------

TEST(ServerBeastImpl, ConstructsAndDestructs) {
  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  ASSERT_NE(server, nullptr);
}

TEST(ServerBeastImpl, StopWithoutStartIsSafe) {
  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  server->stop();
  SUCCEED();
}

TEST(ServerBeastImpl, RegisterControllerAndDestructDeletesController) {
  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  server->registerController(new MatchController());
  server->registerController(new MatchController("/api"));
  SUCCEED();  // pass by not leaking / crashing
}

TEST(ServerBeastImpl, StartThenStopShutsDownCleanly) {
  const ServerFixture fx;
  auto* controller = new MatchController();
  const int port = fx.start(choose_port_base() + 10, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));
  fx.server->stop();
  SUCCEED();
}

// ---- Routing / dispatch behaviour -----------------------------------------

TEST(ServerBeastImpl, RespondsToRegisteredRoute) {
  auto* controller = new MatchController();
  auto* handler = new FixedHandler(200, "hello world");
  controller->registerRoute("GET", "/echo", handler);

  const ServerFixture fx;
  const int port = fx.start(choose_port_base(), controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto resp = beast_fetch("127.0.0.1", port, "/echo");
  fx.server->stop();

  ASSERT_TRUE(resp.received) << "no response (error=" << resp.error << ")";
  EXPECT_EQ(resp.status, 200);
  EXPECT_NE(resp.body.find("hello world"), std::string::npos);
  EXPECT_EQ(handler->last_method, "GET");
  EXPECT_EQ(handler->last_url, "/echo");
}

TEST(ServerBeastImpl, ReturnsHttp404ForUnknownRoute) {
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/known", new FixedHandler(200, "ok"));

  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 1, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto resp = beast_fetch("127.0.0.1", port, "/missing");
  fx.server->stop();

  ASSERT_TRUE(resp.received);
  EXPECT_EQ(resp.status, 404);
}

TEST(ServerBeastImpl, RespectsHttpVerb) {
  auto* controller = new MatchController();
  controller->registerRoute("POST", "/only-post", new FixedHandler(200, "post-ok"));

  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 2, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  // GET to a POST-only route should not match any controller -> 404.
  auto resp = beast_fetch("127.0.0.1", port, "/only-post");
  fx.server->stop();

  ASSERT_TRUE(resp.received);
  EXPECT_EQ(resp.status, 404);
}

TEST(ServerBeastImpl, MultipleControllersDispatched) {
  auto* first = new MatchController();
  first->registerRoute("GET", "/alpha", new FixedHandler(200, "alpha-body"));
  auto* second = new MatchController();
  second->registerRoute("GET", "/beta", new FixedHandler(200, "beta-body"));

  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 3, first);
  fx.server->registerController(second);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto a = beast_fetch("127.0.0.1", port, "/alpha");
  auto b = beast_fetch("127.0.0.1", port, "/beta");
  fx.server->stop();

  ASSERT_TRUE(a.received);
  EXPECT_EQ(a.status, 200);
  EXPECT_NE(a.body.find("alpha-body"), std::string::npos);

  ASSERT_TRUE(b.received);
  EXPECT_EQ(b.status, 200);
  EXPECT_NE(b.body.find("beta-body"), std::string::npos);
}

TEST(ServerBeastImpl, ReturnsHandlerStatusCode) {
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/teapot", new FixedHandler(418, "i'm a teapot"));

  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 4, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto resp = beast_fetch("127.0.0.1", port, "/teapot");
  fx.server->stop();

  ASSERT_TRUE(resp.received);
  EXPECT_EQ(resp.status, 418);
  EXPECT_NE(resp.body.find("teapot"), std::string::npos);
}

// ---- Cookie / SameSite guard ----------------------------------------------

TEST(ServerBeastImpl, SameSiteNoneOverHttpDropsCookie) {
  auto* controller = new MatchController();
  Response::cookie_attrs attrs;
  attrs.same_site = "None";
  attrs.secure = true;  // requested, but is_ssl=false -> Secure won't be emitted, cookie dropped
  controller->registerRoute("GET", "/c", new CookieHandler("session", "abc", attrs));

  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 5, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto resp = beast_fetch("127.0.0.1", port, "/c");
  fx.server->stop();

  ASSERT_TRUE(resp.received);
  EXPECT_EQ(resp.status, 200);
  EXPECT_TRUE(resp.set_cookies.empty()) << "expected no Set-Cookie, got: " << (resp.set_cookies.empty() ? "" : resp.set_cookies.front());
}

TEST(ServerBeastImpl, SameSiteStrictOverHttpEmitsCookieWithoutSecure) {
  // Sanity check the guard only targets SameSite=None.
  auto* controller = new MatchController();
  Response::cookie_attrs attrs;  // defaults: SameSite=Strict, http_only=true, secure=true
  controller->registerRoute("GET", "/c", new CookieHandler("session", "abc", attrs));

  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 8, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto resp = beast_fetch("127.0.0.1", port, "/c");
  fx.server->stop();

  ASSERT_TRUE(resp.received);
  ASSERT_EQ(resp.set_cookies.size(), 1u);
  const std::string& sc = resp.set_cookies.front();
  EXPECT_NE(sc.find("session=abc"), std::string::npos) << sc;
  EXPECT_NE(sc.find("HttpOnly"), std::string::npos) << sc;
  EXPECT_NE(sc.find("SameSite=Strict"), std::string::npos) << sc;
  EXPECT_EQ(sc.find("Secure"), std::string::npos) << "Secure must not appear on http: " << sc;
}

TEST(ServerBeastImpl, DoesNotEmitWildcardCors) {
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/cors", new FixedHandler(200, "ok"));

  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 9, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto resp = beast_fetch("127.0.0.1", port, "/cors");
  fx.server->stop();

  ASSERT_TRUE(resp.received);
  for (const auto& kv : resp.headers) {
    EXPECT_FALSE(kv.first.size() == 27 &&
                 std::equal(kv.first.begin(), kv.first.end(), "Access-Control-Allow-Origin",
                            [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }))
        << "wildcard CORS header still present: " << kv.first << ": " << kv.second;
  }
}

// ---- "No shared state" property (design doc decision 3) -------------------
//
// Two ServerBeastImpl instances on different ports in the same process
// must serve independent traffic — each owns its own io_context, accept
// thread, and controller list, so cross-talk is impossible.

TEST(ServerBeastImpl, TwoInstancesOnDifferentPortsAreIndependent) {
  auto logger_a = std::make_shared<CollectingLogger>();
  auto logger_b = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server_a(new ServerBeastImpl(logger_a));
  std::unique_ptr<ServerBeastImpl> server_b(new ServerBeastImpl(logger_b));

  auto* controller_a = new MatchController();
  controller_a->registerRoute("GET", "/", new FixedHandler(200, "from-a"));
  auto* controller_b = new MatchController();
  controller_b->registerRoute("GET", "/", new FixedHandler(200, "from-b"));

  server_a->registerController(controller_a);
  server_b->registerController(controller_b);

  const int port_a = start_listening(*server_a, logger_a, choose_port_base() + 20);
  const int port_b = start_listening(*server_b, logger_b, port_a + 1);
  ASSERT_TRUE(wait_listening(port_a, std::chrono::seconds(2)));
  ASSERT_TRUE(wait_listening(port_b, std::chrono::seconds(2)));

  // Each instance must return its own body. Cross-fetch to prove the
  // routes are not shared.
  auto resp_a = beast_fetch("127.0.0.1", port_a, "/");
  auto resp_b = beast_fetch("127.0.0.1", port_b, "/");

  server_a->stop();
  server_b->stop();

  ASSERT_TRUE(resp_a.received);
  ASSERT_TRUE(resp_b.received);
  EXPECT_EQ(resp_a.status, 200);
  EXPECT_EQ(resp_b.status, 200);
  EXPECT_NE(resp_a.body.find("from-a"), std::string::npos);
  EXPECT_NE(resp_b.body.find("from-b"), std::string::npos);
  // Critically: A's body did NOT leak into B's response and vice versa.
  EXPECT_EQ(resp_a.body.find("from-b"), std::string::npos);
  EXPECT_EQ(resp_b.body.find("from-a"), std::string::npos);
}

// ---- TLS regression: scheme-less bind + setSsl ----------------------------
//
// WEBServer.cpp calls `server->start("0.0.0.0:<port>")` with no scheme
// prefix. Before this regression test, the Beast backend keyed its
// "use TLS" decision off the URL scheme alone, so the server ran
// plain-HTTP, parsed the inbound ClientHello as garbage, and reset the
// socket — exactly what `curl --insecure https://localhost:8443`
// surfaced from a real beast-build deployment. The fix: TLS is on if
// setSsl() loaded a cert/key, regardless of the bind URL scheme. This
// test locks that behaviour in by mirroring WEBServer's call shape.

namespace {

// Self-signed RSA-2048 cert and matching private key, generated with:
//   openssl req -x509 -newkey rsa:2048 -nodes -days 36500 \
//     -subj "/CN=ServerBeastImpl-test" -keyout key.pem -out cert.pem
// Neither the server's own handshake nor the test client (verify_none)
// validates expiry, so the ~100-year window is plenty. If this ever
// needs rotating, regenerate both blobs together (cert + matching key).
constexpr const char* kTestCertPem =
    "-----BEGIN CERTIFICATE-----\n"
    "MIIDITCCAgmgAwIBAgIUA9ed0e3xtS6fd/T1wN0XrIoJDiAwDQYJKoZIhvcNAQEL\n"
    "BQAwHzEdMBsGA1UEAwwUU2VydmVyQmVhc3RJbXBsLXRlc3QwIBcNMjYwNTIzMTI1\n"
    "OTE1WhgPMjEyNjA0MjkxMjU5MTVaMB8xHTAbBgNVBAMMFFNlcnZlckJlYXN0SW1w\n"
    "bC10ZXN0MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEA1f2DUoVWi9OC\n"
    "1sIJzo62CRHLthttQAU5CJNJsru7MkTwZ0gN0y8i+Kw22GRZdHRwTivaZSNc9Lma\n"
    "vpHkAmypcOUrrrXuJciAimWjgekmSLgkiy1X1I1zA1SLi63+h1r1WU995XcrtwxX\n"
    "b5bsR9eQlp9AL/uV9IcCm8tGNlHCp9HBKIGecBpK4n4fJdxxTVIRdOXTzwvs6vAg\n"
    "b9hn+gnSsS5jUg72opbSPIVoh8TRoqkP65+viP0zMBFFlkrDzEbU/xSnTn/jQowr\n"
    "Ftf5p/QNa7ATe24tfGU0B3z435av5rT7mUZ0Fj1lSiAgYu7lNg5kGgGYQ3YQs5YW\n"
    "4XyoQNuHVQIDAQABo1MwUTAdBgNVHQ4EFgQUe3BAwt81kmydvFRVF+oxs0A8lY4w\n"
    "HwYDVR0jBBgwFoAUe3BAwt81kmydvFRVF+oxs0A8lY4wDwYDVR0TAQH/BAUwAwEB\n"
    "/zANBgkqhkiG9w0BAQsFAAOCAQEAqhA9j1LLuPZh9UhwNrLf9lrbSXjtzXZc6azB\n"
    "Zrw1e5tlESERtmM5qhg/wPcFQr3o2JxdNYhuJ92TakylqHarb/HAW4tRaUPIyMv9\n"
    "RPVcrZN4A2l4c4U2rLhj1Ur1XNNzGDtH63I0vp/h9D1fXpnxGHMradO4X1ZVMgTm\n"
    "hPWhpYBJ125aQQqtbAaVGQjDgAgzfE5ihs5SKadxf0WdlGO9J5EnjnzhbZV0/Pbw\n"
    "gF7j/gwmJujfsSpjmfRafZUZlntDSrFpX0ow1UFPFxjf/uA+p7nNar+/aW+DZaNk\n"
    "YgM9dpdH2PB/stmRZ5H1ys3h0qyQ68wXmbaegYpWWDCgv16Zkw==\n"
    "-----END CERTIFICATE-----\n";

constexpr const char* kTestKeyPem =
    "-----BEGIN PRIVATE KEY-----\n"
    "MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcwggSjAgEAAoIBAQDV/YNShVaL04LW\n"
    "wgnOjrYJEcu2G21ABTkIk0myu7syRPBnSA3TLyL4rDbYZFl0dHBOK9plI1z0uZq+\n"
    "keQCbKlw5Suute4lyICKZaOB6SZIuCSLLVfUjXMDVIuLrf6HWvVZT33ldyu3DFdv\n"
    "luxH15CWn0Av+5X0hwKby0Y2UcKn0cEogZ5wGkrifh8l3HFNUhF05dPPC+zq8CBv\n"
    "2Gf6CdKxLmNSDvailtI8hWiHxNGiqQ/rn6+I/TMwEUWWSsPMRtT/FKdOf+NCjCsW\n"
    "1/mn9A1rsBN7bi18ZTQHfPjflq/mtPuZRnQWPWVKICBi7uU2DmQaAZhDdhCzlhbh\n"
    "fKhA24dVAgMBAAECggEAAPA73piSsmN63ZtvB/nco7OK4I4qoq8JlGQ/XLCxqtz3\n"
    "u1KeK02EnYr1ZQOKC0mx1S+G2KflpQ9/Tzo8KFddP6jk0fJR5gm4DpaD6tjtf9oj\n"
    "rUlfBKHOKrb4zOPP2IlPx1Svtg1MvGCQemVmCd0D8RuOE4FkVsGU0FjjqO9SdDWK\n"
    "nmzeTD9ciyDVLv96FsLplXIFneMQy3mHIn2ZQGmznWZ/qbwwQescwYjeDlQZYIFI\n"
    "piIc8Jr9kwQ9NJbrp4dc7oEEIQpWSjeHO9B6fmdlEHoJevUY6DYpuKja3ASeGvkl\n"
    "+i1C8bfh/1yBFPiYylJMoR9yGsnuTFTp9DZBR7C4rQKBgQDy2uYaVy6yZtq1I9kI\n"
    "h+TAvh5bKKArLiHBxyP74SzbORTe6F6K13meODXOBJWhz9G2RAuW4y2OX4XCexfu\n"
    "JvQSwEPA9dYQZo2k0sq3jk/COa7eRD6sSYx7uHT1emaiHCnsYQ9wvN+aXcGIo2j0\n"
    "EUvCPD45SZdWVRNN1Z1oTXQt5wKBgQDhkqbO0RLL41eZ5w8W93xUIukWCWX7sGeR\n"
    "xXIzyrKK4rWyhfgLJDcli4FQwy4GIhA4gPQ7R/0XAHSC5xEgEXGz7w1DSiylpoiL\n"
    "e7ZnQomCttBBVatCv+DL4o9M5+FhWee9sa2NbrheCPX7FpFgvNHRlyY4G91nS8tk\n"
    "0IpedoUhYwKBgQCMC+G/9OCv7pJW/SouOjeXUsuso/vhisPavF0q5op4jS1U8kl6\n"
    "5ZFzxVR5zrj/TBnScuEADVf7D2jSYyvEoWAE5CzuPJZKdOlf0FMokP+7sIoAEPjX\n"
    "X76Mpi2EViaTe4xNjRdbWv/TRBfUFO/0N3kptJXpcV+9YGg2bWZNfMTvpwKBgEcw\n"
    "bDp7Gy6DiiMFG+sIohE/j0YoIypiit0jbh5QSzavw94aj6Scglb0BxTA9GZ1G59p\n"
    "eyq2VnaK6zpgyDPRrYu21v20jBCfVRqIKZG/GvzIy0LDUbBYNA7Eaqs/xw5dPFjO\n"
    "mVI4bjEnLNJYVfssvB8kT6iHisFN11vywKh9SRi3AoGAYrES1oRc7rD9m7DZu4yU\n"
    "BmXPTh9JSEAxhV4r0aAjApKpxbz7KLQGmBezu9yUrqq7vJr7CBeYUj+pqril2kir\n"
    "wWILLhJacKSpsPQajh8/NCPerK80Y2FLW6DfvWHAOlJFAuJdNLG5zPECzV+vhCEx\n"
    "6qZZpGuERdmAAd9Puhm/zc8=\n"
    "-----END PRIVATE KEY-----\n";

// Write a string to `path`; returns false (and the test fails) on I/O error.
bool write_pem(const std::string& path, const char* content) {
  std::ofstream f(path, std::ios::binary);
  if (!f) return false;
  f << content;
  return f.good();
}

// Synchronous TLS Beast client that doesn't verify the server cert —
// the test cert is self-signed and we're only proving the handshake
// completes and the response body round-trips. `method` picks the client's
// protocol so a test can prove which versions the listener will negotiate;
// a version-pinned client method fails the handshake against a listener that
// excludes that version, which is exactly the assertion.
RawResponse beast_fetch_tls(const std::string& host, int port, const std::string& target,
                            asio::ssl::context::method method = asio::ssl::context::tlsv12_client) {
  RawResponse out;
  try {
    asio::io_context ioc;
    asio::ssl::context ctx(method);
    ctx.set_verify_mode(asio::ssl::verify_none);

    tcp::resolver resolver(ioc);
    const auto endpoints = resolver.resolve(host, std::to_string(port));
    asio::ssl::stream<beast::tcp_stream> stream(beast::tcp_stream(ioc), ctx);
    beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
    beast::get_lowest_layer(stream).connect(endpoints);
    beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
    stream.handshake(asio::ssl::stream_base::client);

    http::request<http::string_body> req{http::verb::get, target, 11};
    req.set(http::field::host, host + ":" + std::to_string(port));
    req.set(http::field::user_agent, "ServerBeastImpl_test/1");
    req.keep_alive(false);
    beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
    http::write(stream, req);

    beast::flat_buffer buffer;
    http::response<http::string_body> res;
    beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(2));
    http::read(stream, buffer, res);
    out.status = static_cast<int>(res.result_int());
    out.body = res.body();
    out.received = true;

    boost::system::error_code ec;
    stream.shutdown(ec);  // best-effort graceful close
  } catch (const std::exception&) {
    out.error = true;
  }
  return out;
}

}  // namespace

TEST(ServerBeastImpl, SchemeLessBindWithSslCertEnablesTls) {
  // Write the embedded test PEMs to disk; setSsl() takes file paths
  // (matching the WEBServer call shape we're regressing).
  const std::string scratch = (std::filesystem::temp_directory_path() / ("server_beast_impl_test_" + std::to_string(MWT_GETPID()))).string();
  std::error_code mkdir_ec;
  std::filesystem::create_directories(scratch, mkdir_ec);
  const std::string cert_path = scratch + "/cert.pem";
  const std::string key_path = scratch + "/key.pem";
  ASSERT_TRUE(write_pem(cert_path, kTestCertPem)) << "failed to write " << cert_path;
  ASSERT_TRUE(write_pem(key_path, kTestKeyPem)) << "failed to write " << key_path;

  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/", new FixedHandler(200, "hello-tls"));
  server->registerController(controller);

  std::string cert_path_copy = cert_path;  // setSsl takes non-const refs
  std::string key_path_copy = key_path;
  server->setSsl(cert_path_copy, key_path_copy);

  // Critically: bind with NO scheme prefix — same call shape as
  // WEBServer.cpp:316 ("server->start(\"0.0.0.0:\" + port)"). Before the
  // fix this would have left use_tls_=false, plain-HTTP-parsing the
  // ClientHello and resetting the connection.
  const int port = start_listening(*server, logger, choose_port_base() + 22, /*scheme_less=*/true);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto resp = beast_fetch_tls("127.0.0.1", port, "/");
  server->stop();

  // Clean up the temp dir so concurrent test runs don't pile up.
  std::filesystem::remove_all(scratch, mkdir_ec);

  ASSERT_TRUE(resp.received) << "TLS handshake failed (logger errors: "
                              << (logger->errors.empty() ? std::string("(none)") : logger->errors.front()) << ")";
  EXPECT_EQ(resp.status, 200);
  EXPECT_NE(resp.body.find("hello-tls"), std::string::npos);
}

// ---- setTlsOptions: what `tls version` and `allowed ciphers` actually do ----
//
// The change these cover replaced asio's tlsv12_server - which pins BOTH ends
// of the range, so TLS 1.3 could never be negotiated on any Linux package -
// with a generic context plus an explicit floor and ceiling. That claim was
// previously untested: the only TLS test here handshook with a tlsv12_client,
// which passes either way.

namespace {

// Write the embedded PEMs to a fresh scratch directory and hand back its path.
// The caller removes it; on a failing assertion the leftovers are in temp,
// which is the same trade the existing TLS test makes.
struct TlsScratch {
  std::string dir;
  std::string cert;
  std::string key;
};

bool make_tls_scratch(TlsScratch& out, const std::string& tag) {
  out.dir = (std::filesystem::temp_directory_path() / ("server_beast_impl_test_" + tag + "_" + std::to_string(MWT_GETPID()))).string();
  std::error_code ec;
  std::filesystem::create_directories(out.dir, ec);
  out.cert = out.dir + "/cert.pem";
  out.key = out.dir + "/key.pem";
  return write_pem(out.cert, kTestCertPem) && write_pem(out.key, kTestKeyPem);
}

// Start a TLS server with the given tls version / cipher settings, without the
// bind-retry loop: these tests care whether start() refused, so a logged error
// must not be read as "port busy, try the next one".
void start_tls_server(ServerBeastImpl& server, TlsScratch& scratch, const std::string& tls_version, const std::string& ciphers, int port) {
  std::string cert_copy = scratch.cert;
  std::string key_copy = scratch.key;
  server.setSsl(cert_copy, key_copy);
  server.setTlsOptions(tls_version, ciphers);
  server.start("127.0.0.1:" + std::to_string(port));
}

}  // namespace

TEST(ServerBeastImpl, TlsVersion13IsNegotiable) {
  TlsScratch scratch;
  ASSERT_TRUE(make_tls_scratch(scratch, "tls13"));

  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/", new FixedHandler(200, "hello-tls13"));
  server->registerController(controller);

  std::string cert_copy = scratch.cert;
  std::string key_copy = scratch.key;
  server->setSsl(cert_copy, key_copy);
  server->setTlsOptions("1.3", "");
  const int port = start_listening(*server, logger, choose_port_base() + 50, /*scheme_less=*/true);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  // A TLS 1.3 client completes; this is the case tlsv12_server made impossible.
  auto resp = beast_fetch_tls("127.0.0.1", port, "/", asio::ssl::context::tlsv13_client);
  // ... and a client pinned to 1.2 is refused, proving the floor is real
  // rather than the listener accepting everything.
  auto refused = beast_fetch_tls("127.0.0.1", port, "/", asio::ssl::context::tlsv12_client);
  server->stop();

  std::error_code ec;
  std::filesystem::remove_all(scratch.dir, ec);

  ASSERT_TRUE(resp.received) << "TLS 1.3 handshake failed (logger errors: " << (logger->errors.empty() ? std::string("(none)") : logger->errors.front()) << ")";
  EXPECT_EQ(resp.status, 200);
  EXPECT_NE(resp.body.find("hello-tls13"), std::string::npos);
  EXPECT_FALSE(refused.received) << "a TLS 1.2 client should not reach a listener pinned to 1.3";
}

TEST(ServerBeastImpl, UnknownTlsVersionLeavesServerUnstarted) {
  TlsScratch scratch;
  ASSERT_TRUE(make_tls_scratch(scratch, "badver"));

  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  const int port = choose_port_base() + 51;
  start_tls_server(*server, scratch, "1.4", "", port);

  std::error_code ec;
  std::filesystem::remove_all(scratch.dir, ec);

  EXPECT_FALSE(wait_listening(port, std::chrono::milliseconds(300))) << "a listener came up despite an unusable tls version";
  ASSERT_GE(logger->error_count(), 1u);
  EXPECT_NE(logger->errors.front().find("Invalid tls version"), std::string::npos) << logger->errors.front();
}

TEST(ServerBeastImpl, ExactSslv3LeavesServerUnstarted) {
  // sslv3 is in the shared vocabulary, but the context excludes SSL 3.0
  // unconditionally - so pinning both ends of the range to it used to start a
  // listener that reported success and then failed every handshake with
  // nothing logged. It is refused up front instead.
  TlsScratch scratch;
  ASSERT_TRUE(make_tls_scratch(scratch, "sslv3"));

  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  const int port = choose_port_base() + 52;
  start_tls_server(*server, scratch, "sslv3", "", port);

  std::error_code ec;
  std::filesystem::remove_all(scratch.dir, ec);

  EXPECT_FALSE(wait_listening(port, std::chrono::milliseconds(300))) << "a listener came up that could not have completed a handshake";
  ASSERT_GE(logger->error_count(), 1u);
  EXPECT_NE(logger->errors.front().find("SSL 3.0 is never served"), std::string::npos) << logger->errors.front();
}

TEST(ServerBeastImpl, Sslv3PlusIsAFloorAndStarts) {
  // The '+' form is a floor, not a pin: it means "the oldest we speak", and
  // has to keep working where the exact spelling is refused.
  TlsScratch scratch;
  ASSERT_TRUE(make_tls_scratch(scratch, "sslv3plus"));

  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/", new FixedHandler(200, "hello-floor"));
  server->registerController(controller);

  std::string cert_copy = scratch.cert;
  std::string key_copy = scratch.key;
  server->setSsl(cert_copy, key_copy);
  server->setTlsOptions("sslv3+", "");
  const int port = start_listening(*server, logger, choose_port_base() + 53, /*scheme_less=*/true);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto resp = beast_fetch_tls("127.0.0.1", port, "/", asio::ssl::context::tlsv12_client);
  server->stop();

  std::error_code ec;
  std::filesystem::remove_all(scratch.dir, ec);

  ASSERT_TRUE(resp.received) << "logger errors: " << (logger->errors.empty() ? std::string("(none)") : logger->errors.front());
  EXPECT_EQ(resp.status, 200);
}

TEST(ServerBeastImpl, UnusableCipherListLeavesServerUnstarted) {
  // Refusing is the point: a cipher list OpenSSL rejects leaves the default
  // suite set in place, which is the opposite of what an operator narrowing it
  // asked for.
  TlsScratch scratch;
  ASSERT_TRUE(make_tls_scratch(scratch, "badcipher"));

  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  const int port = choose_port_base() + 54;
  start_tls_server(*server, scratch, "1.2+", "NOT-A-REAL-CIPHER", port);

  std::error_code ec;
  std::filesystem::remove_all(scratch.dir, ec);

  EXPECT_FALSE(wait_listening(port, std::chrono::milliseconds(300))) << "a listener came up with a cipher list OpenSSL rejected";
  ASSERT_GE(logger->error_count(), 1u);
  EXPECT_NE(logger->errors.front().find("allowed ciphers"), std::string::npos) << logger->errors.front();
}

TEST(ServerBeastImpl, SetTlsOptionsAfterStartIsRejected) {
  ServerFixture f;
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/", new FixedHandler(200, "ok"));
  const int port = f.start(choose_port_base() + 55, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  const std::size_t before = f.logger->error_count();
  f.server->setTlsOptions("1.3", "");
  f.server->stop();

  EXPECT_GT(f.logger->error_count(), before) << "setTlsOptions() after start() should say it was ignored";
}

TEST(ServerBeastImpl, UnmatchedRouteCarriesTheSameSecurityHeaders) {
  // The 404 never goes through a Response, so it assembles the headers itself
  // - from the shared list, not a hand-rolled third policy.
  ServerFixture f;
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/known", new FixedHandler(200, "ok"));
  const int port = f.start(choose_port_base() + 56, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto resp = beast_fetch("127.0.0.1", port, "/nothing-here");
  f.server->stop();

  ASSERT_TRUE(resp.received);
  EXPECT_EQ(resp.status, 404);

  auto header_value = [&resp](const std::string& name) {
    for (const auto& kv : resp.headers) {
      if (kv.first.size() == name.size() &&
          std::equal(kv.first.begin(), kv.first.end(), name.begin(),
                     [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); })) {
        return kv.second;
      }
    }
    return std::string();
  };

  // The full policy, the one add_security_headers() emits - not a narrower
  // variant that only happens to satisfy a frame-ancestors assertion.
  const std::string csp = header_value("Content-Security-Policy");
  EXPECT_NE(csp.find("default-src 'self'"), std::string::npos) << csp;
  EXPECT_NE(csp.find("frame-ancestors 'none'"), std::string::npos) << csp;
  EXPECT_EQ(header_value("X-Frame-Options"), "DENY");
  EXPECT_EQ(header_value("X-Content-Type-Options"), "nosniff");
  EXPECT_EQ(header_value("Referrer-Policy"), "no-referrer");
}

// ---- Hardening: port validation, body limit, header injection, misuse ----
//
// Each test below corresponds to a fix landed in the same change:
//   * port range validation in parse_bind
//   * CRLF skip in mongoose_to_beast for controller-supplied headers
//   * body_limit_ wired through setBodyLimit() and the request_parser
//   * already-started guard on start()
//   * setSsl() / setBodyLimit() after start() get rejected with a logged
//     warning instead of silently mismatching the live state
//   * registerController() is safe to call after start() (mutex + snapshot)

namespace {

// Handler that injects an X-Evil header containing a literal CRLF —
// bypassing Response::setHeader() (which strips CRLF at the source) by
// mutating the headers map directly. This exercises mongoose_to_beast's
// defense-in-depth skip; if anyone ever weakens or removes that layer,
// the test will catch a forged X-Injected header reaching the client.
class CrlfHeaderHandler : public RequestHandlerBase {
 public:
  Response* process(Request& /*request*/) override {
    auto* r = new StreamResponse(200);
    r->setCode(200, "OK");
    r->get_headers()["X-Evil"] = "innocent\r\nX-Injected: forged";
    r->append("ok");
    return r;
  }
};

// Echo back the request body length, so the test can prove the request
// was either parsed or rejected based on size.
class EchoBodySizeHandler : public RequestHandlerBase {
 public:
  Response* process(Request& request) override {
    auto* r = new StreamResponse(200);
    r->setCode(200, "OK");
    r->append("body=" + std::to_string(request.getData().size()));
    return r;
  }
};

// Same beast_fetch as above but sends a POST with a body of `body_size`.
RawResponse beast_post(const std::string& host, int port, std::size_t body_size) {
  RawResponse out;
  try {
    asio::io_context ioc;
    tcp::resolver resolver(ioc);
    const auto endpoints = resolver.resolve(host, std::to_string(port));
    beast::tcp_stream stream(ioc);
    stream.expires_after(std::chrono::seconds(2));
    stream.connect(endpoints);

    http::request<http::string_body> req{http::verb::post, "/", 11};
    req.set(http::field::host, host + ":" + std::to_string(port));
    req.set(http::field::content_type, "application/octet-stream");
    req.body() = std::string(body_size, 'x');
    req.prepare_payload();
    req.keep_alive(false);

    stream.expires_after(std::chrono::seconds(2));
    http::write(stream, req);

    beast::flat_buffer buffer;
    http::response<http::string_body> res;
    stream.expires_after(std::chrono::seconds(2));
    http::read(stream, buffer, res);
    out.status = static_cast<int>(res.result_int());
    out.body = res.body();
    out.received = true;
    boost::system::error_code ec;
    stream.socket().shutdown(tcp::socket::shutdown_both, ec);
  } catch (const std::exception&) {
    out.error = true;
  }
  return out;
}

}  // namespace

TEST(ServerBeastImpl, PortOutOfRangeIsRejectedAtStart) {
  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  // Use an out-of-range port whose low 16 bits land on a (likely free) port
  // from our usual range, so the "did it bind the truncated value?" probe
  // below can't collide with an unrelated listener on a fixed port.
  // Historically a value like 99999 truncated to (99999 & 0xFFFF) and bound
  // silently; now it must be refused and logged.
  const int truncated = choose_port_base() + 40;  // within the 40000+ test range
  const long oob_port = 0x10000L + truncated;      // > 65535 -> rejected; (oob_port & 0xFFFF) == truncated
  server->start("127.0.0.1:" + std::to_string(oob_port));
  EXPECT_FALSE(wait_listening(truncated, std::chrono::milliseconds(200))) << "server bound truncated port — guard regressed";
  ASSERT_FALSE(logger->errors.empty());
  EXPECT_NE(logger->errors.front().find("out of range"), std::string::npos) << logger->errors.front();
}

TEST(ServerBeastImpl, MalformedPortIsRejectedAtStart) {
  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  server->start("127.0.0.1:abc");
  ASSERT_FALSE(logger->errors.empty());
  EXPECT_NE(logger->errors.front().find("Invalid port"), std::string::npos) << logger->errors.front();
}

TEST(ServerBeastImpl, StrippableTrailingGarbageInPortIsRejected) {
  // "8080abc" used to silently parse as 8080 (stoul stops at the first
  // non-digit). Now we require the whole port substring to be numeric.
  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  server->start("127.0.0.1:8080abc");
  ASSERT_FALSE(logger->errors.empty());
  EXPECT_NE(logger->errors.front().find("Invalid port"), std::string::npos) << logger->errors.front();
}

TEST(ServerBeastImpl, HeaderCrlfFromControllerIsDropped) {
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/h", new CrlfHeaderHandler());

  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 30, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto resp = beast_fetch("127.0.0.1", port, "/h");
  fx.server->stop();

  ASSERT_TRUE(resp.received);
  EXPECT_EQ(resp.status, 200);
  // The controller asked for X-Evil; the server must have dropped it
  // (both halves of the pair contain CR/LF on the value side). Critically
  // X-Injected must NOT appear as a real header — that would be HTTP
  // response splitting.
  for (const auto& kv : resp.headers) {
    EXPECT_NE(kv.first, "X-Injected") << "response splitting succeeded: " << kv.first << ": " << kv.second;
    EXPECT_NE(kv.first, "X-Evil") << "X-Evil should have been suppressed due to CRLF in value";
  }
}

TEST(ServerBeastImpl, BodyLimitIsEnforced) {
  auto* controller = new MatchController();
  controller->registerRoute("POST", "/", new EchoBodySizeHandler());

  auto logger = std::make_shared<CollectingLogger>();
  std::unique_ptr<ServerBeastImpl> server(new ServerBeastImpl(logger));
  server->registerController(controller);
  // Tiny limit so we don't have to send megabytes.
  server->setBodyLimit(1024);
  const int port = start_listening(*server, logger, choose_port_base() + 31);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  // 256 bytes < limit -> accepted.
  auto ok = beast_post("127.0.0.1", port, 256);
  // 4 KiB > limit -> refused from the headers, with an answer that names the
  // setting. The connection used to be dropped without one, which left the
  // client with a reset to explain.
  auto too_big = beast_post("127.0.0.1", port, 4096);

  server->stop();

  ASSERT_TRUE(ok.received);
  EXPECT_EQ(ok.status, 200);
  EXPECT_NE(ok.body.find("body=256"), std::string::npos);
  ASSERT_TRUE(too_big.received) << "the oversized request got no answer";
  EXPECT_EQ(too_big.status, 413);
  EXPECT_NE(too_big.body.find("max request size"), std::string::npos) << too_big.body;
  EXPECT_NE(too_big.body.find("1024"), std::string::npos) << too_big.body;
  bool logged = false;
  for (const std::string& line : logger->errors) logged = logged || line.find("Rejected a request from 127.0.0.1") != std::string::npos;
  EXPECT_TRUE(logged) << "the refusal is logged";
}

namespace {

// A client that keeps its connection: what a browser, or a monitoring server
// polling the REST API, does. Each call reads one answer on the same stream;
// the buffer is shared across calls, as Beast requires when one connection
// carries several messages.
struct KeepAliveClient {
  asio::io_context ioc;
  beast::tcp_stream stream{ioc};
  beast::flat_buffer buffer;

  void connect(const int port) {
    stream.expires_after(std::chrono::seconds(2));
    stream.connect(tcp::endpoint(asio::ip::make_address("127.0.0.1"), static_cast<unsigned short>(port)));
  }

  // `version` is 11 or 10; `close` asks for the connection to be closed after
  // this answer (`Connection: close` on 1.1, the absence of `keep-alive` on
  // 1.0 - Beast's keep_alive() writes whichever the version needs).
  RawResponse get(const int port, const std::string& target, const bool close = false, const unsigned version = 11) {
    RawResponse out;
    try {
      http::request<http::string_body> req{http::verb::get, target, version};
      req.set(http::field::host, "127.0.0.1:" + std::to_string(port));
      req.keep_alive(!close);
      stream.expires_after(std::chrono::seconds(2));
      http::write(stream, req);
      http::response<http::string_body> res;
      stream.expires_after(std::chrono::seconds(2));
      http::read(stream, buffer, res);
      out.status = static_cast<int>(res.result_int());
      out.body = res.body();
      out.keep_alive = res.keep_alive();
      out.received = true;
    } catch (const std::exception&) {
      out.error = true;
    }
    return out;
  }

  // A HEAD request on the kept connection. The parser is told no body follows
  // (skip), as a real client's is: whatever the server sends after the
  // header is left in the buffer, where the next answer is read from.
  RawResponse head(const int port, const std::string& target) {
    RawResponse out;
    try {
      http::request<http::empty_body> req{http::verb::head, target, 11};
      req.set(http::field::host, "127.0.0.1:" + std::to_string(port));
      req.keep_alive(true);
      stream.expires_after(std::chrono::seconds(2));
      http::write(stream, req);
      http::response_parser<http::string_body> parser;
      parser.skip(true);
      stream.expires_after(std::chrono::seconds(2));
      http::read(stream, buffer, parser);
      out.status = static_cast<int>(parser.get().result_int());
      out.keep_alive = parser.get().keep_alive();
      for (const auto& f : parser.get()) out.headers.emplace_back(std::string(f.name_string()), std::string(f.value()));
      out.received = true;
    } catch (const std::exception&) {
      out.error = true;
    }
    return out;
  }

  // True once the server has closed its end: a read returns EOF (or a reset)
  // rather than data or a timeout.
  bool closed_by_server(const std::chrono::seconds within = std::chrono::seconds(2)) {
    char scratch[64];
    boost::system::error_code ec;
    stream.expires_after(within);
    stream.read_some(asio::buffer(scratch), ec);
    return ec && ec != beast::error::timeout;
  }
};

}  // namespace

TEST(ServerBeastImpl, KeepAliveServesSeveralRequestsOnOneConnection) {
  // Every answer used to carry `Connection: close`, so a browser loading the
  // UI and a monitoring server polling checks paid a TCP (and TLS) handshake
  // per request.
  auto* controller = new MatchController();
  auto* handler = new FixedHandler(200, "alive");
  controller->registerRoute("GET", "/ping", handler);
  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 70, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  KeepAliveClient client;
  ASSERT_NO_THROW(client.connect(port));
  for (int i = 0; i < 3; ++i) {
    const RawResponse r = client.get(port, "/ping");
    ASSERT_TRUE(r.received) << "request " << i << " on the kept connection got no answer";
    EXPECT_EQ(r.status, 200);
    EXPECT_EQ(r.body, "alive");
    EXPECT_TRUE(r.keep_alive) << "answer " << i << " told the client to close";
  }
  // An unknown route is answered on the same connection too - the 404 is
  // built on a separate path and must frame itself just as well.
  const RawResponse missing = client.get(port, "/nowhere");
  ASSERT_TRUE(missing.received);
  EXPECT_EQ(missing.status, 404);
  EXPECT_TRUE(missing.keep_alive);

  // The client is done: it says so, gets its answer, and the server hangs up.
  const RawResponse last = client.get(port, "/ping", /*close=*/true);
  ASSERT_TRUE(last.received);
  EXPECT_EQ(last.status, 200);
  EXPECT_FALSE(last.keep_alive);
  EXPECT_TRUE(client.closed_by_server());
  fx.server->stop();
}

TEST(ServerBeastImpl, AHeadRequestOnAKeptConnectionLeavesTheNextAnswerReadable) {
  // No controller tells HEAD from GET, so HEAD /ping is a 404 whose body a
  // GET would carry. With keep-alive, a body sent after a HEAD's header is
  // what the client reads as the start of its next answer; only the header
  // may go out, with the Content-Length the body would have had.
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/ping", new FixedHandler(200, "alive"));
  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 74, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  KeepAliveClient client;
  ASSERT_NO_THROW(client.connect(port));
  const RawResponse head = client.head(port, "/ping");
  ASSERT_TRUE(head.received);
  EXPECT_EQ(head.status, 404);
  EXPECT_TRUE(head.keep_alive);
  const std::string body_length = std::to_string(std::string("Document not found").size());
  bool content_length = false;
  for (const auto& h : head.headers) content_length = content_length || (h.first == "Content-Length" && h.second == body_length);
  EXPECT_TRUE(content_length) << "HEAD carries the Content-Length of the answer it stands for";
  const RawResponse next = client.get(port, "/ping");
  ASSERT_TRUE(next.received) << "the answer after a HEAD could not be read: a body followed the HEAD's header";
  EXPECT_EQ(next.status, 200);
  EXPECT_EQ(next.body, "alive");
  fx.server->stop();
}

TEST(ServerBeastImpl, OversizedRequestsAreLoggedOncePerAddressPerMinute) {
  // The cap is applied before authentication, so the line it logs is one any
  // host that can reach the port can trigger; a loop of them is one line.
  auto* controller = new MatchController();
  controller->registerRoute("POST", "/", new EchoBodySizeHandler());
  const ServerFixture fx;
  fx.server->setBodyLimit(1024);
  const int port = fx.start(choose_port_base() + 75, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  for (int i = 0; i < 3; ++i) {
    const RawResponse refused = beast_post("127.0.0.1", port, 4096);
    ASSERT_TRUE(refused.received) << "request " << i;
    EXPECT_EQ(refused.status, 413) << "request " << i;
  }
  fx.server->stop();

  std::size_t lines = 0;
  for (const std::string& line : fx.logger->errors) lines += line.find("Rejected a request from 127.0.0.1") != std::string::npos ? 1 : 0;
  EXPECT_EQ(lines, 1u) << "every refusal was logged";
}

TEST(ServerBeastImpl, AnHttp10ClientGetsOneAnswerAndTheConnectionClosed) {
  // HTTP/1.0 is close-by-default; the check_http style of client speaks it.
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/ping", new FixedHandler(200, "alive"));
  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 71, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  KeepAliveClient client;
  ASSERT_NO_THROW(client.connect(port));
  const RawResponse r = client.get(port, "/ping", /*close=*/true, /*version=*/10);
  ASSERT_TRUE(r.received);
  EXPECT_EQ(r.status, 200);
  EXPECT_FALSE(r.keep_alive);
  EXPECT_TRUE(client.closed_by_server());
  fx.server->stop();
}

TEST(ServerBeastImpl, StopClosesConnectionsThatAreWaitingForTheClient) {
  // A kept-alive connection waits up to kClientTimeout for the next request,
  // and a peer that connects and never speaks waits as long for its first.
  // stop() must not wait with them: it is what a settings reload and a
  // service stop call, and both used to be instant.
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/ping", new FixedHandler(200, "alive"));
  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 72, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  KeepAliveClient idle_after_a_request;
  ASSERT_NO_THROW(idle_after_a_request.connect(port));
  ASSERT_TRUE(idle_after_a_request.get(port, "/ping").keep_alive);
  KeepAliveClient never_spoke;
  ASSERT_NO_THROW(never_spoke.connect(port));
  // Let the accept loop hand the silent peer to its session before stopping;
  // otherwise it is the acceptor's close that drops it, which proves less.
  std::this_thread::sleep_for(std::chrono::milliseconds(100));

  const auto before = std::chrono::steady_clock::now();
  fx.server->stop();
  const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - before);
  EXPECT_LT(took.count(), 5000) << "stop() waited for idle connections to time out";
  EXPECT_TRUE(idle_after_a_request.closed_by_server());
  EXPECT_TRUE(never_spoke.closed_by_server());
}

TEST(ServerBeastImpl, SecondStartIsRejected) {
  const ServerFixture fx;
  auto* controller = new MatchController();
  const int port = fx.start(choose_port_base() + 32, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  // Second start() on the same instance: the ioc_ was never stop()'d
  // so this is a true double-start. It must refuse and log without
  // throwing or deadlocking.
  fx.server->start(bind_url(port + 1));
  fx.server->stop();

  ASSERT_FALSE(fx.logger->errors.empty());
  bool found = false;
  for (const auto& e : fx.logger->errors) {
    if (e.find("already-started") != std::string::npos) {
      found = true;
      break;
    }
  }
  EXPECT_TRUE(found) << "expected 'already-started' log, got: " << fx.logger->errors.front();
}

TEST(ServerBeastImpl, RestartAfterStopServesAgain) {
  // A plugin can be unloaded and reloaded, so start -> stop -> start must
  // work: each start() re-initializes the io_context run state (restart(),
  // re-arm work guard, clear stopping_) so the restarted server accepts again.
  const ServerFixture fx;
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/", new FixedHandler(200, "ok"));

  int port = fx.start(choose_port_base() + 36, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));
  auto first = beast_fetch("127.0.0.1", port, "/");
  ASSERT_TRUE(first.received);
  EXPECT_EQ(first.status, 200);

  fx.server->stop();
  EXPECT_FALSE(wait_listening(port, std::chrono::milliseconds(300))) << "still listening after stop()";

  // Restart the same instance — it must bind and serve again.
  port = start_listening(*fx.server, fx.logger, port);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2))) << "server did not accept after restart";
  auto second = beast_fetch("127.0.0.1", port, "/");
  fx.server->stop();

  ASSERT_TRUE(second.received) << "no response after restart";
  EXPECT_EQ(second.status, 200);
  EXPECT_NE(second.body.find("ok"), std::string::npos);
}

TEST(ServerBeastImpl, CookieAttributeCrlfIsDropped) {
  // Response::setCookie stores path/same_site verbatim; a controller must not
  // be able to smuggle CR/LF through them into the Set-Cookie header (HTTP
  // response splitting). The whole cookie should be dropped.
  auto* controller = new MatchController();
  Response::cookie_attrs attrs;
  attrs.path = "/\r\nX-Injected: forged";
  controller->registerRoute("GET", "/c", new CookieHandler("session", "abc", attrs));

  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 37, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  auto resp = beast_fetch("127.0.0.1", port, "/c");
  fx.server->stop();

  ASSERT_TRUE(resp.received);
  EXPECT_EQ(resp.status, 200);
  EXPECT_TRUE(resp.set_cookies.empty()) << "cookie with CRLF in path should have been dropped";
  for (const auto& kv : resp.headers) {
    EXPECT_NE(kv.first, "X-Injected") << "response splitting via cookie path: " << kv.first << ": " << kv.second;
  }
}

TEST(ServerBeastImpl, SetSslAfterStartIsRejected) {
  const ServerFixture fx;
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/", new FixedHandler(200, "ok"));
  const int port = fx.start(choose_port_base() + 33, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  // Trying to set SSL on a running server has no path to take effect
  // (ssl_ctx_ was built at start). The implementation logs and bails
  // rather than silently misleading the caller.
  std::string cert = "irrelevant";
  std::string key = "irrelevant";
  fx.server->setSsl(cert, key);

  fx.server->stop();

  bool found = false;
  for (const auto& e : fx.logger->errors) {
    if (e.find("setSsl()") != std::string::npos && e.find("after start") != std::string::npos) {
      found = true;
      break;
    }
  }
  EXPECT_TRUE(found) << "expected 'setSsl after start' warning in log";
}

TEST(ServerBeastImpl, SetBodyLimitAfterStartIsRejected) {
  const ServerFixture fx;
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/", new FixedHandler(200, "ok"));
  const int port = fx.start(choose_port_base() + 34, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  fx.server->setBodyLimit(1);  // Would otherwise reject any non-empty body.

  // Body limit didn't change — a request with no body still gets through.
  auto resp = beast_fetch("127.0.0.1", port, "/");
  fx.server->stop();

  ASSERT_TRUE(resp.received);
  EXPECT_EQ(resp.status, 200);
  bool found = false;
  for (const auto& e : fx.logger->errors) {
    if (e.find("setBodyLimit()") != std::string::npos && e.find("after start") != std::string::npos) {
      found = true;
      break;
    }
  }
  EXPECT_TRUE(found) << "expected 'setBodyLimit after start' warning in log";
}

TEST(ServerBeastImpl, RegisterControllerAfterStartIsThreadSafe) {
  // Locks the snapshot-on-read pattern in dispatch() against the mutex
  // taken by registerController(). Stress with concurrent registrations
  // while requests are in flight; the test passes if no ASan/UB-san
  // report fires and every request gets a sensible response.
  const ServerFixture fx;
  auto* initial = new MatchController();
  initial->registerRoute("GET", "/initial", new FixedHandler(200, "initial-body"));
  const int port = fx.start(choose_port_base() + 35, initial);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  std::atomic<bool> done{false};
  std::thread registrar([&] {
    for (int i = 0; i < 64 && !done; ++i) {
      auto* c = new MatchController();
      c->registerRoute("GET", "/" + std::to_string(i), new FixedHandler(200, "late-" + std::to_string(i)));
      fx.server->registerController(c);
      std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
  });

  // Fire requests against the always-present route while registrations
  // race in. Each must come back 200 with the right body.
  for (int i = 0; i < 32; ++i) {
    auto r = beast_fetch("127.0.0.1", port, "/initial");
    ASSERT_TRUE(r.received) << "request " << i << " dropped";
    EXPECT_EQ(r.status, 200);
    EXPECT_NE(r.body.find("initial-body"), std::string::npos);
  }
  done = true;
  registrar.join();
  fx.server->stop();
}

// ---- Start / TLS failure reporting -----------------------------------------

TEST(ServerBeastImpl, StartReportsAPortThatIsTaken) {
  const ServerFixture first;
  auto* controller = new MatchController();
  const int port = first.start(choose_port_base() + 60, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  const auto logger = std::make_shared<CollectingLogger>();
  ServerBeastImpl second(logger);
  // A caller that reports "listening" after this used to be lying: start()
  // logged the bind failure and returned as if it had worked.
  EXPECT_FALSE(second.start(bind_url(port)));
  first.server->stop();
}

TEST(ServerBeastImpl, StartReportsSuccess) {
  const auto logger = std::make_shared<CollectingLogger>();
  ServerBeastImpl server(logger);
  server.registerController(new MatchController());
  int port = choose_port_base() + 61;
  bool started = false;
  for (int attempt = 0; attempt < 40 && !started; ++attempt) started = server.start(bind_url(++port));
  EXPECT_TRUE(started);
  server.stop();
}

TEST(ServerBeastImpl, SetSslReportsACertificateThatDidNotLoad) {
  // Both backends serve TLS exactly when a certificate loaded, so a caller
  // that must not fall back to cleartext needs to know.
  const auto logger = std::make_shared<CollectingLogger>();
  ServerBeastImpl server(logger);
  std::string cert = "no-such-dir/no-such-certificate.pem";
  std::string key;
  EXPECT_FALSE(server.setSsl(cert, key));
}

// ---- Worker threads ---------------------------------------------------------

namespace {
class SlowHandler : public RequestHandlerBase {
 public:
  explicit SlowHandler(std::chrono::milliseconds delay) : delay(delay) {}
  Response* process(Request& /*request*/) override {
    std::this_thread::sleep_for(delay);
    auto* r = new StreamResponse(200);
    r->setCode(200, "OK");
    r->append("slow");
    return r;
  }
  std::chrono::milliseconds delay;
};
}  // namespace

TEST(ServerBeastImpl, StopLetsARequestInFlightFinishWithItsConnectionClosed) {
  // The other half of the stop() contract: a connection that is busy when
  // stop() lands is not cut off. Its answer goes out, with `Connection: close`
  // instead of the keep-alive it would otherwise have had.
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/slow", new SlowHandler(std::chrono::milliseconds(700)));
  const ServerFixture fx;
  fx.server->setWorkerThreads(2);
  const int port = fx.start(choose_port_base() + 73, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  KeepAliveClient client;
  ASSERT_NO_THROW(client.connect(port));
  RawResponse slow;
  std::thread slow_client([&] { slow = client.get(port, "/slow"); });
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  fx.server->stop();
  slow_client.join();

  ASSERT_TRUE(slow.received) << "stop() cut off a request that was being handled";
  EXPECT_EQ(slow.status, 200);
  EXPECT_EQ(slow.body, "slow");
  EXPECT_FALSE(slow.keep_alive);
}

TEST(ServerBeastImpl, WorkerThreadsKeepOtherRequestsMovingPastASlowHandler) {
  // One handler that blocks (a check, an external script) used to hold up
  // every request on the server, because all of them ran on the one thread
  // running the io_context.
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/slow", new SlowHandler(std::chrono::milliseconds(1500)));
  controller->registerRoute("GET", "/fast", new FixedHandler(200, "fast"));
  const ServerFixture fx;
  fx.server->setWorkerThreads(4);
  const int port = fx.start(choose_port_base() + 62, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  RawResponse slow;
  std::thread slow_client([&] { slow = beast_fetch("127.0.0.1", port, "/slow"); });
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  const auto before = std::chrono::steady_clock::now();
  const RawResponse fast = beast_fetch("127.0.0.1", port, "/fast");
  const auto elapsed = std::chrono::steady_clock::now() - before;
  slow_client.join();
  fx.server->stop();

  ASSERT_TRUE(fast.received);
  EXPECT_EQ(fast.body, "fast");
  EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 1000);
  ASSERT_TRUE(slow.received);
  EXPECT_EQ(slow.body, "slow");
}

TEST(ServerBeastImpl, WorkerThreadsServeManyConcurrentClients) {
  // Several threads run the io_context; each connection lives on its own
  // strand. Hammer it so a race shows up under the sanitizers.
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/x", new FixedHandler(200, "x"));
  const ServerFixture fx;
  fx.server->setWorkerThreads(4);
  const int port = fx.start(choose_port_base() + 63, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  std::atomic<int> ok{0};
  std::vector<std::thread> clients;
  for (int t = 0; t < 8; ++t) {
    clients.emplace_back([&] {
      for (int i = 0; i < 16; ++i) {
        const RawResponse r = beast_fetch("127.0.0.1", port, "/x");
        if (r.received && r.body == "x") ++ok;
      }
    });
  }
  for (std::thread& c : clients) c.join();
  fx.server->stop();
  EXPECT_EQ(ok.load(), 8 * 16);
}

// ---- TLS that did not load / accept filter -----------------------------------

TEST(ServerBeastImpl, StartRefusesAfterAFailedSetSsl) {
  // A caller that ignores setSsl()'s answer (as the WEB server did) must not
  // end up serving plain HTTP: both backends decide TLS by whether a
  // certificate loaded.
  const auto logger = std::make_shared<CollectingLogger>();
  ServerBeastImpl server(logger);
  server.registerController(new MatchController());
  std::string cert = "no-such-dir/no-such-certificate.pem";
  std::string key;
  ASSERT_FALSE(server.setSsl(cert, key));
  const int port = choose_port_base() + 64;
  EXPECT_FALSE(server.start(bind_url(port)));
  EXPECT_FALSE(wait_listening(port, std::chrono::milliseconds(300)));
}

TEST(ServerBeastImpl, AcceptFilterDropsARefusedPeerBeforeAnyRequest) {
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/x", new FixedHandler(200, "x"));
  const ServerFixture fx;
  std::atomic<int> asked{0};
  fx.server->setAcceptFilter([&asked](const std::string& remote) {
    ++asked;
    return remote != "127.0.0.1";
  });
  const int port = fx.start(choose_port_base() + 65, controller);
  const RawResponse r = beast_fetch("127.0.0.1", port, "/x");
  fx.server->stop();
  EXPECT_FALSE(r.received);
  EXPECT_GE(asked.load(), 1);
}

// ---- Releasing a server from its own thread ------------------------------------

namespace {
struct release_state {
  std::shared_ptr<Mongoose::Server> server;
  std::atomic<bool> released{false};
  std::atomic<bool> finished{false};
  // Written before `released` is set, read after it is seen.
  std::shared_ptr<boost::thread> releaser;
};
class ReleaseServerHandler : public RequestHandlerBase {
 public:
  explicit ReleaseServerHandler(std::shared_ptr<release_state> state) : state_(std::move(state)) {}
  Response* process(Request& /*request*/) override {
    state_->releaser = Mongoose::stop_and_release(state_->server, {});
    state_->released = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    auto* r = new StreamResponse(200);
    r->setCode(200, "OK");
    r->append(marker_);
    state_->finished = true;
    return r;
  }

 private:
  std::shared_ptr<release_state> state_;
  std::string marker_ = "released";
};
}  // namespace

TEST(ServerBeastImpl, AHandlerCanReleaseItsOwnServer) {
  // With several io threads, a stop() on one of them detaches the others,
  // which keep using the io_context, the acceptor and the TLS context - and
  // the caller then freed the server under them. stop_and_release() frees it
  // from a thread of its own once they have all finished. Meaningful under
  // ASan.
  const auto state = std::make_shared<release_state>();
  auto* controller = new MatchController();
  controller->registerRoute("GET", "/release", new ReleaseServerHandler(state));
  const auto logger = std::make_shared<CollectingLogger>();
  auto* impl = new ServerBeastImpl(logger);
  state->server.reset(impl);
  const std::weak_ptr<Mongoose::Server> watch = state->server;
  impl->setWorkerThreads(4);
  impl->registerController(controller);
  const int port = start_listening(*impl, logger, choose_port_base() + 66);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  beast_fetch("127.0.0.1", port, "/release");
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!watch.expired() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  ASSERT_TRUE(state->released);
  EXPECT_TRUE(state->finished);
  EXPECT_TRUE(watch.expired()) << "the server is freed once its threads are done";
  // Handed back so an owner can wait for it before unloading the code the
  // controllers' destructors run.
  ASSERT_TRUE(state->releaser);
  state->releaser->join();
}

// ---- X-HTTP-Method-Override (audit finding W-10) ---------------------------
// Honoured, the header lets a GET reach a DELETE or PUT route, which defeats a
// proxy in front of the agent that classifies requests by method. It is
// ignored unless the server was told otherwise.

TEST(ServerBeastImpl, MethodOverrideIsIgnoredByDefault) {
  auto* controller = new MatchController();
  controller->registerRoute("DELETE", "/thing", new FixedHandler(200, "deleted"));
  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 76, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  const auto resp = beast_fetch("127.0.0.1", port, "/thing", {{"X-HTTP-Method-Override", "DELETE"}});
  fx.server->stop();

  ASSERT_TRUE(resp.received);
  EXPECT_EQ(resp.status, 404) << "the GET was dispatched as a DELETE";
}

TEST(ServerBeastImpl, MethodOverrideIsHonouredWhenAllowed) {
  auto* controller = new MatchController();
  controller->registerRoute("DELETE", "/thing", new FixedHandler(200, "deleted"));
  const ServerFixture fx;
  fx.server->setMethodOverride(true);
  const int port = fx.start(choose_port_base() + 77, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));

  const auto once = beast_fetch("127.0.0.1", port, "/thing", {{"x-http-method-override", "DELETE"}});
  // Even when allowed, a repeated override is ambiguous and dropped.
  const auto twice = beast_fetch("127.0.0.1", port, "/thing", {{"X-HTTP-Method-Override", "DELETE"}, {"X-HTTP-Method-Override", "GET"}});
  fx.server->stop();

  ASSERT_TRUE(once.received);
  EXPECT_EQ(once.status, 200);
  EXPECT_EQ(once.body, "deleted");
  ASSERT_TRUE(twice.received);
  EXPECT_EQ(twice.status, 404);
}

TEST(ServerBeastImpl, SetMethodOverrideAfterStartIsRejected) {
  auto* controller = new MatchController();
  controller->registerRoute("DELETE", "/thing", new FixedHandler(200, "deleted"));
  const ServerFixture fx;
  const int port = fx.start(choose_port_base() + 78, controller);
  ASSERT_TRUE(wait_listening(port, std::chrono::seconds(2)));
  const std::size_t errors_before = fx.logger->error_count();

  fx.server->setMethodOverride(true);
  const auto resp = beast_fetch("127.0.0.1", port, "/thing", {{"X-HTTP-Method-Override", "DELETE"}});
  fx.server->stop();

  EXPECT_EQ(fx.logger->error_count(), errors_before + 1);
  ASSERT_TRUE(resp.received);
  EXPECT_EQ(resp.status, 404);
}
