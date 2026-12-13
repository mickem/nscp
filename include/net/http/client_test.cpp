// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio.hpp>
#include <chrono>
#include <future>
#include <net/http/client.hpp>
#include <sstream>
#include <string>
#include <thread>

namespace {

class loopback_http_server {
 public:
  // `hold`: how long the connection stays open after the response is
  // written, for a peer that stops mid-answer without closing.
  explicit loopback_http_server(std::string response, std::chrono::milliseconds hold = std::chrono::milliseconds(0))
      : response_(std::move(response)), port_(0) {
    std::promise<unsigned short> port_promise;
    std::future<unsigned short> port_future = port_promise.get_future();
    thread_ = std::thread([this, hold, p = std::move(port_promise)]() mutable {
      try {
        boost::asio::io_context io;
        boost::asio::ip::tcp::acceptor acceptor(io, {boost::asio::ip::tcp::v4(), 0});
        p.set_value(acceptor.local_endpoint().port());

        boost::asio::ip::tcp::socket socket(io);
        acceptor.accept(socket);

        boost::asio::streambuf request;
        boost::asio::read_until(socket, request, "\r\n\r\n");
        captured_request_.assign(std::istreambuf_iterator<char>(&request), std::istreambuf_iterator<char>());

        boost::asio::write(socket, boost::asio::buffer(response_));
        if (hold.count() > 0) std::this_thread::sleep_for(hold);
      } catch (...) {
        try {
          p.set_exception(std::current_exception());
        } catch (...) {
        }
      }
    });
    port_ = port_future.get();
  }

  ~loopback_http_server() {
    if (thread_.joinable()) thread_.join();
  }

  unsigned short port() const { return port_; }
  const std::string& captured_request() const { return captured_request_; }

 private:
  std::string response_;
  unsigned short port_;
  std::string captured_request_;
  std::thread thread_;
};

}  // namespace

// =============================================================================
// http_client_options tests
// =============================================================================

TEST(http_client_options, is_https_true) {
  const http::http_client_options opts("https", "1.2", "peer", "ca.pem");
  EXPECT_TRUE(opts.is_https());
}

TEST(http_client_options, is_https_false_for_http) {
  const http::http_client_options opts("http", "1.2", "peer", "");
  EXPECT_FALSE(opts.is_https());
}

TEST(http_client_options, is_pipe_true) {
  const http::http_client_options opts("pipe", "", "", "");
  EXPECT_TRUE(opts.is_pipe());
}

TEST(http_client_options, is_pipe_false_for_http) {
  const http::http_client_options opts("http", "", "", "");
  EXPECT_FALSE(opts.is_pipe());
}

TEST(http_client_options, is_pipe_false_for_https) {
  const http::http_client_options opts("https", "1.2", "peer", "");
  EXPECT_FALSE(opts.is_pipe());
}

TEST(http_client_options, stores_protocol) {
  const http::http_client_options opts("https", "1.2", "peer", "ca.pem");
  EXPECT_EQ(opts.protocol_, "https");
}

TEST(http_client_options, stores_tls_version) {
  const http::http_client_options opts("https", "1.2+", "peer", "ca.pem");
  EXPECT_EQ(opts.tls_version_, "1.2+");
}

TEST(http_client_options, stores_verify) {
  const http::http_client_options opts("https", "1.2", "none", "");
  EXPECT_EQ(opts.verify_, "none");
}

TEST(http_client_options, stores_ca) {
  const http::http_client_options opts("https", "1.2", "peer", "/path/to/ca.pem");
  EXPECT_EQ(opts.ca_, "/path/to/ca.pem");
}

TEST(http_client_options, buffered_responses_are_capped_by_default) {
  // fetch() buffers the whole body in memory, so an unbounded response from a
  // hostile or broken server would be an easy way to exhaust the process.
  const http::http_client_options opts("https", "1.2", "peer", "");
  EXPECT_EQ(opts.max_response_bytes_, 5u * 1024u * 1024u);
}

TEST(http_client_options, response_cap_can_be_lifted) {
  http::http_client_options opts("https", "1.2", "peer", "");
  opts.max_response_bytes_ = 0;
  EXPECT_EQ(opts.max_response_bytes_, 0u) << "0 means unlimited for callers that stream large bodies themselves";
}

TEST(http_client_options, offers_no_alpn_by_default) {
  // An ordinary HTTP/1.1 client has nothing to negotiate, and offering a
  // protocol list changes how an ALPN-routing server answers - so it stays
  // opt-in.
  const http::http_client_options opts("https", "1.2", "peer", "");
  EXPECT_TRUE(opts.alpn_protocols_.empty());
}

// =============================================================================
// alpn_wire_format
// =============================================================================
// OpenSSL takes the ALPN list as length-prefixed names, not as a delimited
// string. Getting this wrong does not fail loudly: the server sees a protocol
// list it cannot parse (or one bogus entry), and the fleet mux then answers on
// its web branch with a certificate the agent's pin rejects - an error that
// points at the certificate rather than at the encoding.

TEST(alpn_wire_format, encodes_the_fleet_agent_list) {
  const std::string wire = http::alpn_wire_format({"nsclient-fleet/1", "http/1.1"});
  const std::string expected = std::string("\x10", 1) + "nsclient-fleet/1" + std::string("\x08", 1) + "http/1.1";
  EXPECT_EQ(wire, expected);
  EXPECT_EQ(wire.size(), 1 + 16 + 1 + 8);
}

TEST(alpn_wire_format, encodes_a_single_protocol) {
  EXPECT_EQ(http::alpn_wire_format({"h2"}), std::string("\x02", 1) + "h2");
}

TEST(alpn_wire_format, empty_list_yields_empty_wire) {
  EXPECT_TRUE(http::alpn_wire_format({}).empty());
}

TEST(alpn_wire_format, rejects_an_empty_protocol_name) {
  // A zero length byte terminates the list as far as the peer is concerned, so
  // this would silently drop every name after it.
  EXPECT_THROW(http::alpn_wire_format({"h2", ""}), socket_helpers::socket_exception);
}

TEST(alpn_wire_format, rejects_a_name_that_does_not_fit_its_length_byte) {
  EXPECT_THROW(http::alpn_wire_format({std::string(256, 'x')}), socket_helpers::socket_exception);
  EXPECT_NO_THROW(http::alpn_wire_format({std::string(255, 'x')}));
}

// =============================================================================
// ssl_socket::make_context - fail-closed mTLS guard
// =============================================================================
// A client certificate presented with neither a pinned server certificate nor
// peer verification is unauthenticated mTLS: the credential would be handed to
// whatever server answers. make_context must refuse that combination at
// construction so no caller can build it by accident (fleet review M4). The PEM
// material here is garbage on purpose - the safe combinations get PAST the guard
// and fail later in the CA/cert parsing, which is exactly what proves the guard
// did not fire for them.

// A host that drops the SYN (powered off, black-holed) must cost the caller's
// timeout, not the OS connect timeout (~21s on Windows, minutes on Linux).
// 192.0.2.1 is TEST-NET-1 (RFC 5737): never routed, so the connect either
// fails at once (no route) or hangs until a deadline ends it. Both are bounded.
TEST(tcp_socket, connect_is_bounded_by_the_timeout) {
  boost::asio::io_context io;
  http::tcp_socket socket(io);
  socket.set_timeouts(1);
  const auto start = std::chrono::steady_clock::now();
  EXPECT_THROW(socket.connect("192.0.2.1", "9"), socket_helpers::socket_exception);
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
}

TEST(tcp_socket, connect_still_reaches_a_listening_peer_with_a_timeout) {
  boost::asio::io_context io;
  boost::asio::ip::tcp::acceptor acceptor(io, {boost::asio::ip::address_v4::loopback(), 0});
  http::tcp_socket socket(io);
  socket.set_timeouts(5);
  EXPECT_NO_THROW(socket.connect("127.0.0.1", std::to_string(acceptor.local_endpoint().port())));
  EXPECT_TRUE(socket.is_open());
}

TEST(ssl_socket, refuses_client_cert_without_pin_or_verification) {
  http::client_identity id;
  id.cert_pem = "client-cert";  // non-empty -> has_client_cert()
  id.key_pem = "client-key";
  // no pinned_ca_pem, verification disabled: the dangerous combination.
  try {
    http::ssl_socket::make_context(boost::asio::ssl::context::sslv23_client, "", id, boost::asio::ssl::verify_none);
    FAIL() << "make_context must refuse an unauthenticated mTLS combination";
  } catch (const std::exception &e) {
    EXPECT_NE(std::string(e.what()).find("no server authentication"), std::string::npos) << e.what();
  }
}

TEST(ssl_socket, allows_a_pinned_server_even_without_verify_mode) {
  // The fleet agent's normal path: verify=none, but a pin is present. The guard
  // must not fire - it gets past it and fails only on the garbage pin PEM.
  http::client_identity id;
  id.cert_pem = "client-cert";
  id.key_pem = "client-key";
  id.pinned_ca_pem = "pinned-server-cert";
  try {
    http::ssl_socket::make_context(boost::asio::ssl::context::sslv23_client, "", id, boost::asio::ssl::verify_none);
    FAIL() << "garbage pin PEM should fail to load";
  } catch (const std::exception &e) {
    EXPECT_NE(std::string(e.what()).find("pinned server certificate"), std::string::npos) << e.what();
    EXPECT_EQ(std::string(e.what()).find("no server authentication"), std::string::npos) << "the pin must satisfy the guard";
  }
}

TEST(ssl_socket, allows_a_client_cert_when_peer_verification_is_on) {
  http::client_identity id;
  id.cert_pem = "client-cert";
  id.key_pem = "client-key";
  // no pin, but peer verification is enabled: the guard must not fire.
  try {
    http::ssl_socket::make_context(boost::asio::ssl::context::sslv23_client, "", id, boost::asio::ssl::verify_peer);
    FAIL() << "garbage client PEM should fail to load";
  } catch (const std::exception &e) {
    EXPECT_NE(std::string(e.what()).find("client certificate/key"), std::string::npos) << e.what();
    EXPECT_EQ(std::string(e.what()).find("no server authentication"), std::string::npos) << "verify=peer must satisfy the guard";
  }
}

TEST(ssl_socket, plain_tls_without_a_client_cert_is_unaffected) {
  // No client certificate at all: an ordinary one-way TLS client with
  // verification off is legitimate and must build without complaint.
  const http::client_identity id;
  EXPECT_NO_THROW(http::ssl_socket::make_context(boost::asio::ssl::context::sslv23_client, "", id, boost::asio::ssl::verify_none));
}

TEST(ssl_socket, applies_an_alpn_list_to_the_context) {
  // The list has to be on the context, not the stream: SSL_new copies it at
  // creation time, the same reason the client certificate lives here.
  const http::client_identity id;
  EXPECT_NO_THROW(
      http::ssl_socket::make_context(boost::asio::ssl::context::sslv23_client, "", id, boost::asio::ssl::verify_none, {"nsclient-fleet/1", "http/1.1"}));
}

TEST(ssl_socket, refuses_an_unencodable_alpn_name) {
  const http::client_identity id;
  EXPECT_THROW(http::ssl_socket::make_context(boost::asio::ssl::context::sslv23_client, "", id, boost::asio::ssl::verify_none, {""}),
               socket_helpers::socket_exception);
}

TEST(ssl_socket, applies_the_tls_floor_to_the_context) {
  // "1.2+" resolves to the generic method plus a floor; the floor is not part
  // of the method, so make_context must apply it or "1.2+" degrades to "any".
  const http::client_identity id;
  auto ctx = http::ssl_socket::make_context(socket_helpers::tls_method_parser("1.2+"), "", id, boost::asio::ssl::verify_none, {},
                                            socket_helpers::tls_min_version_parser("1.2+"));
  EXPECT_EQ(SSL_CTX_get_min_proto_version(ctx.native_handle()), TLS1_2_VERSION);
}

TEST(http_client_options, exposes_the_tls_floor_for_a_plus_version) {
  const http::http_client_options opts("https", "1.2+", "peer", "");
  EXPECT_EQ(opts.get_tls_min_version(), TLS1_2_VERSION);
  EXPECT_EQ(+opts.get_method(), +boost::asio::ssl::context::tls);
}

TEST(http_client_options, an_exact_tls_version_has_no_floor) {
  const http::http_client_options opts("https", "1.2", "peer", "");
  EXPECT_EQ(opts.get_tls_min_version(), 0);
  EXPECT_EQ(+opts.get_method(), +boost::asio::ssl::context::tlsv12);
}

// =============================================================================
// http::request tests
// =============================================================================

TEST(http_packet, default_constructor) {
  const http::request p;
  EXPECT_TRUE(p.verb_.empty());
  EXPECT_TRUE(p.server_.empty());
  EXPECT_TRUE(p.path_.empty());
  EXPECT_TRUE(p.payload_.empty());
}

TEST(http_packet, constructor_with_verb_server_path) {
  const http::request p("GET", "example.com", "/api/v1");
  EXPECT_EQ(p.verb_, "GET");
  EXPECT_EQ(p.server_, "example.com");
  EXPECT_EQ(p.path_, "/api/v1");
  EXPECT_TRUE(p.payload_.empty());
}

TEST(http_packet, constructor_with_payload) {
  const http::request p("POST", "example.com", "/api/v1", "body data");
  EXPECT_EQ(p.verb_, "POST");
  EXPECT_EQ(p.server_, "example.com");
  EXPECT_EQ(p.path_, "/api/v1");
  EXPECT_EQ(p.payload_, "body data");
}

TEST(http_packet, add_default_headers) {
  http::request p("GET", "example.com", "/");
  // add_default_headers is called by constructor
  EXPECT_EQ(p.headers_["Accept"], "*/*");
  EXPECT_EQ(p.headers_["Connection"], "close");
}

TEST(http_packet, add_header_key_value) {
  http::request p;
  p.add_header("Content-Type", "application/json");
  EXPECT_EQ(p.headers_["Content-Type"], "application/json");
}

TEST(http_packet, set_path) {
  http::request p;
  p.set_path("PUT", "/new/path");
  EXPECT_EQ(p.verb_, "PUT");
  EXPECT_EQ(p.path_, "/new/path");
}

TEST(http_packet, set_payload) {
  http::request p;
  p.set_payload("test payload");
  EXPECT_EQ(p.payload_, "test payload");
}

TEST(http_packet, get_header_contains_verb_and_path) {
  const http::request p("GET", "example.com", "/test");
  const std::string header = p.get_header();
  EXPECT_NE(header.find("GET /test HTTP/1.0\r\n"), std::string::npos);
  EXPECT_NE(header.find("Host: example.com\r\n"), std::string::npos);
}

TEST(http_packet, get_header_no_host_when_server_empty) {
  http::request p;
  p.verb_ = "GET";
  p.path_ = "/test";
  const std::string header = p.get_header();
  EXPECT_EQ(header.find("Host:"), std::string::npos);
}

TEST(http_packet, http_1_1_is_used_by_every_serializer) {
  http::request p("GET", "example.com", "/domain/example.com");
  p.version_ = http::request::version::http_1_1;
  const std::string expected = "GET /domain/example.com HTTP/1.1\r\n";
  EXPECT_EQ(p.get_header().find(expected), 0u);
  const auto packet = p.get_packet();
  EXPECT_EQ(std::string(packet.begin(), packet.end()).find(expected), 0u);
  std::ostringstream output;
  p.build_request(output);
  EXPECT_EQ(output.str().find(expected), 0u);
  EXPECT_NE(output.str().find("Host: example.com\r\n"), std::string::npos);
  EXPECT_NE(output.str().find("Connection: close\r\n"), std::string::npos);
}

TEST(http_packet, proxy_request_preserves_http_version) {
  http::request p("GET", "example.com", "/domain/example.com");
  p.version_ = http::request::version::http_1_1;
  const auto proxied = http::simple_client::make_proxy_request(p, "example.com", "80", http::proxy_config());
  EXPECT_EQ(proxied.get_header().find("GET http://example.com/domain/example.com HTTP/1.1\r\n"), 0u);
}

TEST(http_packet, get_payload_empty) {
  const http::request p;
  EXPECT_EQ(p.get_payload(), "");
}

TEST(http_packet, get_payload_with_data) {
  http::request p;
  p.set_payload("some data");
  EXPECT_EQ(p.get_payload(), "some data");
}

TEST(http_packet, get_packet_combines_header_and_payload) {
  const http::request p("GET", "example.com", "/test", "payload");
  const std::vector<char> pkt = p.get_packet();
  const std::string pkt_str(pkt.begin(), pkt.end());
  EXPECT_NE(pkt_str.find("GET /test HTTP/1.0"), std::string::npos);
  EXPECT_NE(pkt_str.find("payload"), std::string::npos);
}

TEST(http_packet, build_request_output) {
  http::request p("POST", "example.com", "/api");
  p.set_payload("body");
  std::ostringstream os;
  p.build_request(os);
  const std::string result = os.str();
  EXPECT_NE(result.find("POST /api HTTP/1.0\r\n"), std::string::npos);
  EXPECT_NE(result.find("Host: example.com\r\n"), std::string::npos);
  EXPECT_NE(result.find("body"), std::string::npos);
}

TEST(http_packet, build_request_sends_nothing_past_the_body) {
  // Content-Length counts the payload; anything after it is read by the
  // server as the next request.
  http::request p("POST", "example.com", "/api");
  p.add_header("Content-Length", "4");
  p.set_payload("body");
  std::ostringstream os;
  p.build_request(os);
  const std::string result = os.str();
  ASSERT_GE(result.size(), 8u);
  EXPECT_EQ("\r\n\r\nbody", result.substr(result.size() - 8));
  // ...and the same bytes as the other serializer.
  const std::vector<char> pkt = p.get_packet();
  EXPECT_EQ(std::string(pkt.begin(), pkt.end()), result);
}

TEST(http_packet, build_request_without_body_ends_at_the_blank_line) {
  const http::request p("GET", "example.com", "/test");
  std::ostringstream os;
  p.build_request(os);
  const std::string result = os.str();
  EXPECT_EQ(result.find("\r\n\r\n"), result.size() - 4);
}

TEST(http_response, create_timeout) {
  const http::response p = http::response::create_timeout("timed out");
  EXPECT_EQ(p.status_code_, 99u);
  EXPECT_EQ(p.payload_, "timed out");
}

TEST(http_packet, to_string_output) {
  const http::request p("GET", "example.com", "/path");
  const std::string s = p.to_string();
  EXPECT_NE(s.find("verb: GET"), std::string::npos);
  EXPECT_NE(s.find("path: /path"), std::string::npos);
}

TEST(http_packet, add_post_payload_map) {
  http::request p("GET", "example.com", "/");
  http::request::post_map_type payload;
  payload["key1"] = "value1";
  payload["key2"] = "value 2";
  p.add_post_payload(payload);
  EXPECT_EQ(p.verb_, "POST");
  EXPECT_NE(p.headers_.find("Content-Length"), p.headers_.end());
  EXPECT_EQ(p.headers_["Content-Type"], "application/x-www-form-urlencoded");
  EXPECT_NE(p.payload_.find("key1=value1"), std::string::npos);
  EXPECT_NE(p.payload_.find("key2=value+2"), std::string::npos);
}

TEST(http_packet, add_post_payload_string) {
  http::request p("GET", "example.com", "/");
  p.add_post_payload("application/json", "{\"key\":\"value\"}");
  EXPECT_EQ(p.verb_, "POST");
  EXPECT_EQ(p.headers_["Content-Type"], "application/json");
  EXPECT_EQ(p.payload_, "{\"key\":\"value\"}");
  EXPECT_EQ(p.headers_["Content-Length"], std::to_string(std::string("{\"key\":\"value\"}").size()));
}

TEST(http_response, parse_status_line) {
  http::response p;
  p.parse_status_line("HTTP/1.1 200");
  EXPECT_EQ(p.status_code_, 200u);
  EXPECT_EQ(p.http_version_, "HTTP/1.1");
}

TEST(http_response, parse_status_line_no_space) {
  http::response p;
  p.parse_status_line("HTTP/1.1");
  EXPECT_EQ(p.status_code_, 500u);
}

// Every test above fed a status line with no reason phrase, which no real
// server sends. "HTTP/1.1 200 OK" used to be cast whole - "200 OK" - to an
// int, which throws boost::bad_lexical_cast out of the response constructor,
// so every single reply from a real HTTP server failed to parse.
TEST(http_response, parse_status_line_with_reason_phrase) {
  http::response p;
  p.parse_status_line("HTTP/1.1 200 OK");
  EXPECT_EQ(p.status_code_, 200u);
  EXPECT_EQ(p.http_version_, "HTTP/1.1");
  EXPECT_EQ(p.status_message_, "OK");
}

// The agent encodes the Nagios result in the status, so these four are the
// ones the check path depends on reading correctly.
TEST(http_response, parse_status_line_keeps_multi_word_reason_phrase) {
  http::response p;
  p.parse_status_line("HTTP/1.1 503 Service Unavailable");
  EXPECT_EQ(p.status_code_, 503u);
  EXPECT_EQ(p.status_message_, "Service Unavailable");
}

// The whole-buffer path is what the socket client actually calls.
TEST(http_response, parses_a_real_response_off_the_wire) {
  const std::string raw = "HTTP/1.1 202 Accepted\r\nContent-Type: text/plain\r\n\r\nWARNING: getting warm|'a label'=1";
  const http::response r{std::vector<char>(raw.begin(), raw.end())};
  EXPECT_EQ(r.status_code_, 202u);
  EXPECT_EQ(r.status_message_, "Accepted");
  EXPECT_EQ(r.get_payload(), "WARNING: getting warm|'a label'=1");
}

// =============================================================================
// http::response tests
// =============================================================================

TEST(http_response, default_constructor) {
  const http::response r;
  EXPECT_TRUE(r.http_version_.empty());
  EXPECT_TRUE(r.status_message_.empty());
  EXPECT_TRUE(r.payload_.empty());
}

TEST(http_response, parameterized_constructor) {
  const http::response r("HTTP/1.1", 200, "OK");
  EXPECT_EQ(r.http_version_, "HTTP/1.1");
  EXPECT_EQ(r.status_code_, 200u);
  EXPECT_EQ(r.status_message_, "OK");
}

TEST(http_response, copy_constructor) {
  http::response r1("HTTP/1.1", 200, "OK");
  r1.payload_ = "body";
  r1.add_header("Content-Type", "text/html");
  http::response r2(r1);
  EXPECT_EQ(r2.http_version_, "HTTP/1.1");
  EXPECT_EQ(r2.status_code_, 200u);
  EXPECT_EQ(r2.status_message_, "OK");
  EXPECT_EQ(r2.payload_, "body");
  EXPECT_EQ(r2.headers_["content-type"], "text/html");
}

TEST(http_response, assignment_operator) {
  http::response r1("HTTP/1.1", 201, "Created");
  r1.payload_ = "created body";
  http::response r2;
  r2 = r1;
  EXPECT_EQ(r2.http_version_, "HTTP/1.1");
  EXPECT_EQ(r2.status_code_, 201u);
  EXPECT_EQ(r2.status_message_, "Created");
  EXPECT_EQ(r2.payload_, "created body");
}

TEST(http_response, is_2xx_true_for_200) {
  const http::response r("HTTP/1.1", 200, "OK");
  EXPECT_TRUE(r.is_2xx());
}

TEST(http_response, is_2xx_true_for_201) {
  const http::response r("HTTP/1.1", 201, "Created");
  EXPECT_TRUE(r.is_2xx());
}

TEST(http_response, is_2xx_true_for_299) {
  const http::response r("HTTP/1.1", 299, "Custom");
  EXPECT_TRUE(r.is_2xx());
}

TEST(http_response, is_2xx_false_for_300) {
  const http::response r("HTTP/1.1", 300, "Redirect");
  EXPECT_FALSE(r.is_2xx());
}

TEST(http_response, is_2xx_false_for_404) {
  const http::response r("HTTP/1.1", 404, "Not Found");
  EXPECT_FALSE(r.is_2xx());
}

TEST(http_response, is_2xx_false_for_500) {
  const http::response r("HTTP/1.1", 500, "Internal Server Error");
  EXPECT_FALSE(r.is_2xx());
}

TEST(http_response, is_2xx_false_for_199) {
  const http::response r("HTTP/1.1", 199, "Info");
  EXPECT_FALSE(r.is_2xx());
}

TEST(http_response, add_header_key_value) {
  http::response r;
  r.add_header("X-Custom", "value");
  // Keys are lower-cased on storage so callers can do case-blind lookups.
  EXPECT_EQ(r.headers_["x-custom"], "value");
}

TEST(http_response, add_header_from_line) {
  http::response r;
  r.add_header("Content-Type: text/plain");
  // Surrounding whitespace (including the leading space after the colon and
  // any trailing CR) is stripped from the value at storage time.
  EXPECT_EQ(r.headers_["content-type"], "text/plain");
}

TEST(http_response, add_header_from_line_no_colon) {
  http::response r;
  r.add_header("NoColonHeader");
  EXPECT_EQ(r.headers_["nocolonheader"], "");
}

// =============================================================================
// uri_encode tests
// =============================================================================

TEST(uri_encode, encodes_space_as_plus) { EXPECT_EQ(http::uri_encode("hello world"), "hello+world"); }

TEST(uri_encode, leaves_alphanumeric_unchanged) { EXPECT_EQ(http::uri_encode("abcXYZ012"), "abcXYZ012"); }

TEST(uri_encode, encodes_special_characters) {
  const std::string result = http::uri_encode("@#$");
  EXPECT_EQ(result, "%40%23%24");
}

TEST(uri_encode, preserves_mark_characters) { EXPECT_EQ(http::uri_encode("-_.!~*'()"), "-_.!~*'()"); }

TEST(uri_encode, empty_string) { EXPECT_EQ(http::uri_encode(""), ""); }

TEST(uri_encode, encodes_slash) { EXPECT_EQ(http::uri_encode("/"), "%2F"); }

// =============================================================================
// simple_client constructor tests (socket type selection)
// =============================================================================

TEST(simple_client, constructor_http_creates_client) {
  const http::http_client_options opts("http", "", "", "");
  EXPECT_NO_THROW(const http::simple_client client(opts));
}

TEST(simple_client, constructor_https_creates_client) {
  const http::http_client_options opts("https", "1.2", "none", "");
  EXPECT_NO_THROW(const http::simple_client client(opts));
}

#ifdef WIN32
TEST(simple_client, constructor_pipe_creates_client) {
  const http::http_client_options opts("pipe", "", "", "");
  EXPECT_NO_THROW(const http::simple_client client(opts));
}
#endif

// =============================================================================
// simple_client request building test
// =============================================================================

TEST(simple_client, send_request_builds_correct_http) {
  const http::request rq("GET", "example.com", "/test");
  std::ostringstream os;
  rq.build_request(os);
  const std::string request = os.str();
  EXPECT_NE(request.find("GET /test HTTP/1.0"), std::string::npos);
  EXPECT_NE(request.find("Host: example.com"), std::string::npos);
  EXPECT_NE(request.find("Accept: */*"), std::string::npos);
  EXPECT_NE(request.find("Connection: close"), std::string::npos);
}

// =============================================================================
// Packet construction from raw data (vector<char> constructor)
// =============================================================================

TEST(http_response, construct_from_raw_data) {
  const std::string raw = "HTTP/1.1 200\r\nContent-Type: text/html\r\n\r\nHello Body";
  const std::vector<char> data(raw.begin(), raw.end());
  http::response p(data);
  EXPECT_EQ(p.status_code_, 200);
  // Header keys are lower-cased on storage and the value's leading whitespace is stripped.
  EXPECT_EQ(p.headers_["content-type"], "text/html");
  EXPECT_EQ(p.payload_, "Hello Body");
}

TEST(http_response, construct_from_raw_data_no_body) {
  const std::string raw = "HTTP/1.1 404\r\nX-Custom: val\r\n\r\n";
  const std::vector<char> data(raw.begin(), raw.end());
  const http::response p(data);
  EXPECT_EQ(p.status_code_, 404);
}

// =============================================================================
// download static method - connection failure test
// =============================================================================

TEST(simple_client, download_fails_with_bad_host) {
  std::ostringstream os;
  std::string error_msg;
  const bool result = http::simple_client::download("http", "this-host-does-not-exist.invalid", "80", "/", "", "", "", os, error_msg);
  EXPECT_FALSE(result);
  EXPECT_FALSE(error_msg.empty());
}

// =============================================================================
// socket_exception tests
// =============================================================================

TEST(socket_exception, reason_returns_message) {
  const socket_helpers::socket_exception ex("test error");
  EXPECT_EQ(ex.reason(), "test error");
  EXPECT_STREQ(ex.what(), "test error");
}

TEST(socket_exception, copy_constructor) {
  const socket_helpers::socket_exception ex1("original");
  const socket_helpers::socket_exception ex2(ex1);
  EXPECT_EQ(ex2.reason(), "original");
}

// =============================================================================
// simple_client::make_proxy_request — HTTP proxy request rewriting
// =============================================================================

TEST(make_proxy_request, rewrites_path_to_absolute_uri) {
  const http::request original("GET", "target.corp", "/api/v1");
  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "proxy.corp";
  proxy.port = "3128";

  const http::request result = http::simple_client::make_proxy_request(original, "target.corp", "8080", proxy);
  EXPECT_EQ(result.path_, "http://target.corp:8080/api/v1");
}

TEST(make_proxy_request, omits_port_80_from_absolute_uri) {
  const http::request original("GET", "target.corp", "/path");
  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "proxy.corp";
  proxy.port = "3128";

  const http::request result = http::simple_client::make_proxy_request(original, "target.corp", "80", proxy);
  EXPECT_EQ(result.path_, "http://target.corp/path");
}

TEST(make_proxy_request, adds_proxy_authorization_when_credentials_present) {
  const http::request original("GET", "target.corp", "/path");
  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "proxy.corp";
  proxy.port = "3128";
  proxy.username = "alice";
  proxy.password = "secret";

  const http::request result = http::simple_client::make_proxy_request(original, "target.corp", "80", proxy);
  const auto it = result.headers_.find("Proxy-Authorization");
  ASSERT_NE(it, result.headers_.end());
  // "alice:secret" in base64 is "YWxpY2U6c2VjcmV0"
  EXPECT_EQ(it->second, "Basic YWxpY2U6c2VjcmV0");
}

TEST(make_proxy_request, no_proxy_authorization_without_credentials) {
  const http::request original("GET", "target.corp", "/path");
  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "proxy.corp";
  proxy.port = "3128";

  const http::request result = http::simple_client::make_proxy_request(original, "target.corp", "80", proxy);
  EXPECT_EQ(result.headers_.count("Proxy-Authorization"), 0u);
}

TEST(make_proxy_request, preserves_original_headers) {
  http::request original("GET", "target.corp", "/path");
  original.add_header("X-Custom", "value");
  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "proxy.corp";
  proxy.port = "3128";

  const http::request result = http::simple_client::make_proxy_request(original, "target.corp", "80", proxy);
  const auto it = result.headers_.find("X-Custom");
  ASSERT_NE(it, result.headers_.end());
  EXPECT_EQ(it->second, "value");
}

TEST(make_proxy_request, build_request_contains_absolute_uri_in_request_line) {
  const http::request original("GET", "target.corp", "/api/v1");
  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "proxy.corp";
  proxy.port = "3128";

  const http::request result = http::simple_client::make_proxy_request(original, "target.corp", "8080", proxy);
  std::ostringstream os;
  result.build_request(os);
  const std::string built = os.str();
  EXPECT_NE(built.find("GET http://target.corp:8080/api/v1 HTTP/1.0"), std::string::npos);
}

TEST(make_proxy_request, preserves_post_verb_and_payload) {
  http::request original("POST", "target.corp", "/submit");
  original.add_post_payload("application/json", "{\"k\":\"v\"}");
  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "proxy.corp";
  proxy.port = "3128";

  const http::request result = http::simple_client::make_proxy_request(original, "target.corp", "80", proxy);
  EXPECT_EQ(result.verb_, "POST");
  EXPECT_EQ(result.payload_, "{\"k\":\"v\"}");
  EXPECT_EQ(result.headers_.find("Content-Type")->second, "application/json");
  EXPECT_EQ(result.path_, "http://target.corp/submit");

  std::ostringstream os;
  result.build_request(os);
  const std::string built = os.str();
  EXPECT_NE(built.find("POST http://target.corp/submit HTTP/1.0"), std::string::npos);
  EXPECT_NE(built.find("{\"k\":\"v\"}"), std::string::npos);
}

TEST(make_proxy_request, empty_path_produces_origin_only_uri) {
  const http::request original("GET", "target.corp", "");
  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "proxy.corp";
  proxy.port = "3128";

  const http::request result = http::simple_client::make_proxy_request(original, "target.corp", "80", proxy);
  EXPECT_EQ(result.path_, "http://target.corp");
}

TEST(make_proxy_request, custom_target_port_included_in_uri) {
  const http::request original("GET", "target.corp", "/x");
  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;

  const http::request result = http::simple_client::make_proxy_request(original, "target.corp", "8443", proxy);
  EXPECT_EQ(result.path_, "http://target.corp:8443/x");
}

// =============================================================================
// http_client_options — proxy field
// =============================================================================

TEST(http_client_options, proxy_defaults_to_none_when_not_provided) {
  const http::http_client_options opts("http", "", "", "");
  EXPECT_EQ(opts.proxy_.type, http::proxy_type::NONE);
  EXPECT_FALSE(opts.proxy_.is_set());
}

TEST(http_client_options, proxy_stored_when_provided) {
  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "proxy.corp";
  proxy.port = "3128";
  const http::http_client_options opts("http", "", "", "", proxy);
  EXPECT_EQ(opts.proxy_.type, http::proxy_type::HTTP);
  EXPECT_EQ(opts.proxy_.host, "proxy.corp");
  EXPECT_EQ(opts.proxy_.port, "3128");
}

// =============================================================================
// In-process HTTP proxy integration tests
//
// These tests spin up a tiny boost::asio TCP server that impersonates an HTTP
// proxy.  They exercise the full simple_client::execute() path for plain HTTP
// (no TLS, since we have no test certificate infrastructure), verifying:
//   - the request reaches the proxy address (not the target),
//   - the request line uses absolute-URI form,
//   - Proxy-Authorization is set when credentials are configured,
//   - the response body flows back to the caller,
//   - should_bypass() correctly routes around the proxy.
// =============================================================================

namespace {

/// Minimal one-shot TCP server: accepts a single connection, captures the raw
/// request bytes, replies with `response`, then closes.  The server runs on a
/// background thread and is joined in stop().
class FakeProxyServer {
 public:
  explicit FakeProxyServer(const std::string& response = "HTTP/1.0 200 OK\r\nContent-Length: 5\r\n\r\nhello") : response_(response), running_(false) {
    using boost::asio::ip::tcp;
    acceptor_ = std::make_unique<tcp::acceptor>(io_, tcp::endpoint(boost::asio::ip::address_v4::loopback(), 0));
    port_ = acceptor_->local_endpoint().port();
  }

  ~FakeProxyServer() { stop(); }

  void start() {
    running_ = true;
    thread_ = std::thread([this]() {
      try {
        boost::asio::ip::tcp::socket sock(io_);
        acceptor_->accept(sock);

        // Read the request until headers terminate ("\r\n\r\n").
        boost::asio::streambuf buf;
        boost::system::error_code ec;
        boost::asio::read_until(sock, buf, "\r\n\r\n", ec);
        if (ec && ec != boost::asio::error::eof) return;
        request_.assign((std::istreambuf_iterator<char>(&buf)), std::istreambuf_iterator<char>());

        // Reply with the canned response.
        boost::asio::write(sock, boost::asio::buffer(response_), ec);
        sock.shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
        sock.close(ec);
      } catch (...) {
        // Test will fail via assertions on request_/response.
      }
    });
  }

  void stop() {
    if (running_.exchange(false)) {
      // Cancel any outstanding accept and close the listening socket. boost::asio
      // on Linux returns from a blocking accept with operation_aborted/EBADF
      // when the acceptor is closed, but to be robust against platforms that
      // don't, we also try a self-connect that will be either accepted (and
      // immediately discarded) or rejected — either way unblocking the worker.
      boost::system::error_code ec;
      try {
        boost::asio::io_context kick_io;
        boost::asio::ip::tcp::socket kick(kick_io);
        kick.connect(boost::asio::ip::tcp::endpoint(boost::asio::ip::address_v4::loopback(), port_), ec);
        kick.close(ec);
      } catch (...) {
      }
      acceptor_->close(ec);
      if (thread_.joinable()) thread_.join();
    }
  }

  unsigned short port() const { return port_; }
  const std::string& captured_request() const { return request_; }

 private:
  boost::asio::io_context io_;
  std::unique_ptr<boost::asio::ip::tcp::acceptor> acceptor_;
  unsigned short port_ = 0;
  std::string response_;
  std::string request_;
  std::thread thread_;
  std::atomic<bool> running_;
};

}  // namespace

TEST(simple_client_proxy_integration, plain_http_routes_through_proxy_with_absolute_uri) {
  FakeProxyServer server;
  server.start();

  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "127.0.0.1";
  proxy.port = std::to_string(server.port());

  const http::http_client_options opts("http", "", "", "", proxy);
  http::simple_client client(opts);
  http::request rq("GET", "target.example.com", "/api/v1");

  std::ostringstream body;
  ASSERT_NO_THROW(client.execute(body, "target.example.com", "8080", rq));

  server.stop();

  // The proxy (not the target) saw the request, and it used absolute-URI form.
  const std::string& req = server.captured_request();
  EXPECT_NE(req.find("GET http://target.example.com:8080/api/v1 HTTP/1.0"), std::string::npos) << "captured request was: " << req;
  EXPECT_NE(req.find("Host: target.example.com"), std::string::npos);
  // No credentials configured → no Proxy-Authorization header.
  EXPECT_EQ(req.find("Proxy-Authorization"), std::string::npos);
  // Response body propagated to the caller.
  EXPECT_EQ(body.str(), "hello");
}

TEST(simple_client_proxy_integration, plain_http_sends_proxy_authorization_when_credentials_set) {
  FakeProxyServer server;
  server.start();

  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "127.0.0.1";
  proxy.port = std::to_string(server.port());
  proxy.username = "alice";
  proxy.password = "secret";

  const http::http_client_options opts("http", "", "", "", proxy);
  http::simple_client client(opts);
  http::request rq("GET", "target.example.com", "/x");

  std::ostringstream body;
  ASSERT_NO_THROW(client.execute(body, "target.example.com", "80", rq));

  server.stop();

  // "alice:secret" → "YWxpY2U6c2VjcmV0"
  EXPECT_NE(server.captured_request().find("Proxy-Authorization: Basic YWxpY2U6c2VjcmV0"), std::string::npos)
      << "captured request was: " << server.captured_request();
  // Port 80 is omitted from the absolute URI per make_proxy_request().
  EXPECT_NE(server.captured_request().find("GET http://target.example.com/x HTTP/1.0"), std::string::npos);
}

TEST(simple_client_proxy_integration, proxy_404_response_propagates_as_socket_exception) {
  FakeProxyServer server("HTTP/1.0 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n");
  server.start();

  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "127.0.0.1";
  proxy.port = std::to_string(server.port());

  const http::http_client_options opts("http", "", "", "", proxy);
  http::simple_client client(opts);
  http::request rq("GET", "target.example.com", "/x");

  std::ostringstream body;
  EXPECT_THROW(client.execute(body, "target.example.com", "80", rq), socket_helpers::socket_exception);

  server.stop();
}

TEST(simple_client_proxy_integration, no_proxy_pattern_bypasses_proxy_and_fails_to_target) {
  // Configure a proxy that points at our fake server but bypass any host
  // matching ".invalid" — the bypass list should win and the client should
  // attempt a direct connection to the (unresolvable, per RFC 6761) target
  // instead of going through the proxy.
  FakeProxyServer server;
  server.start();

  http::proxy_config proxy;
  proxy.type = http::proxy_type::HTTP;
  proxy.host = "127.0.0.1";
  proxy.port = std::to_string(server.port());
  proxy.no_proxy = {".invalid"};

  const http::http_client_options opts("http", "", "", "", proxy);
  http::simple_client client(opts);
  http::request rq("GET", "nonexistent.invalid", "/x");

  std::ostringstream body;
  // Expect a failure connecting to the (non-existent) target rather than a
  // success via the proxy.  The fake server should NOT have received anything.
  // Note: the resolver in tcp_socket throws boost::system::system_error rather
  // than socket_exception, so we expect the more general std::exception here.
  EXPECT_THROW(client.execute(body, "nonexistent.invalid", "80", rq), std::exception);

  server.stop();
  EXPECT_TRUE(server.captured_request().empty()) << "proxy unexpectedly received: " << server.captured_request();
}

// =============================================================================
// parse_url tests
// =============================================================================

TEST(parse_url, missing_scheme_returns_empty_result) {
  const http::parsed_url parsed = http::parse_url("example.com/path");
  EXPECT_TRUE(parsed.protocol.empty());
  EXPECT_TRUE(parsed.host.empty());
  EXPECT_TRUE(parsed.port.empty());
  EXPECT_TRUE(parsed.path.empty());
}

TEST(parse_url, http_without_explicit_port_defaults_to_80) {
  const http::parsed_url parsed = http::parse_url("http://example.com/path");
  EXPECT_EQ(parsed.protocol, "http");
  EXPECT_EQ(parsed.host, "example.com");
  EXPECT_EQ(parsed.port, "80");
  EXPECT_EQ(parsed.path, "/path");
}

TEST(parse_url, https_without_explicit_port_defaults_to_443) {
  const http::parsed_url parsed = http::parse_url("https://example.com");
  EXPECT_EQ(parsed.protocol, "https");
  EXPECT_EQ(parsed.host, "example.com");
  EXPECT_EQ(parsed.port, "443");
  EXPECT_EQ(parsed.path, "/");
}

TEST(parse_url, explicit_port_is_preserved) {
  const http::parsed_url parsed = http::parse_url("http://127.0.0.1:8080/api");
  EXPECT_EQ(parsed.host, "127.0.0.1");
  EXPECT_EQ(parsed.port, "8080");
  EXPECT_EQ(parsed.path, "/api");
}

TEST(parse_url, unknown_scheme_defaults_to_80_when_port_missing) {
  const http::parsed_url parsed = http::parse_url("ftp://example.com/resource");
  EXPECT_EQ(parsed.protocol, "ftp");
  EXPECT_EQ(parsed.host, "example.com");
  EXPECT_EQ(parsed.port, "80");
  EXPECT_EQ(parsed.path, "/resource");
}

TEST(parse_url, scheme_only_yields_empty_host_and_default_http_port) {
  const http::parsed_url parsed = http::parse_url("http://");
  EXPECT_EQ(parsed.protocol, "http");
  EXPECT_TRUE(parsed.host.empty());
  EXPECT_EQ(parsed.port, "80");
  EXPECT_EQ(parsed.path, "/");
}

TEST(parse_url, empty_port_after_colon_is_preserved) {
  const http::parsed_url parsed = http::parse_url("http://example.com:/path");
  EXPECT_EQ(parsed.protocol, "http");
  EXPECT_EQ(parsed.host, "example.com");
  EXPECT_TRUE(parsed.port.empty());
  EXPECT_EQ(parsed.path, "/path");
}

TEST(parse_url, query_and_fragment_are_kept_in_path) {
  const http::parsed_url parsed = http::parse_url("http://example.com/api?q=1#frag");
  EXPECT_EQ(parsed.host, "example.com");
  EXPECT_EQ(parsed.path, "/api?q=1#frag");
}

TEST(parse_url, uppercase_protocol_is_preserved_and_defaults_to_80) {
  const http::parsed_url parsed = http::parse_url("HTTPS://example.com/api");
  EXPECT_EQ(parsed.protocol, "HTTPS");
  EXPECT_EQ(parsed.host, "example.com");
  EXPECT_EQ(parsed.port, "80");
  EXPECT_EQ(parsed.path, "/api");
}

TEST(parse_url, userinfo_is_treated_as_host_prefix_with_colon_split) {
  const http::parsed_url parsed = http::parse_url("http://user:pass@example.com/secret");
  EXPECT_EQ(parsed.host, "user");
  EXPECT_EQ(parsed.port, "pass@example.com");
  EXPECT_EQ(parsed.path, "/secret");
}

TEST(parse_url, ipv6_bracket_literal_is_split_at_first_colon) {
  const http::parsed_url parsed = http::parse_url("http://[2001:db8::1]:443/path");
  EXPECT_EQ(parsed.host, "[2001");
  EXPECT_EQ(parsed.port, "db8::1]:443");
  EXPECT_EQ(parsed.path, "/path");
}

TEST(parse_url, path_traversal_segments_are_preserved_verbatim) {
  const http::parsed_url parsed = http::parse_url("http://example.com/../../windows/system32");
  EXPECT_EQ(parsed.host, "example.com");
  EXPECT_EQ(parsed.path, "/../../windows/system32");
}

TEST(parse_url, encoded_separator_sequences_are_not_decoded) {
  const http::parsed_url parsed = http::parse_url("http://example.com/%2e%2e/%2fadmin%3a80");
  EXPECT_EQ(parsed.host, "example.com");
  EXPECT_EQ(parsed.port, "80");
  EXPECT_EQ(parsed.path, "/%2e%2e/%2fadmin%3a80");
}

TEST(parse_url, host_header_injection_payload_is_retained_in_path_component) {
  const http::parsed_url parsed = http::parse_url("http://example.com/path\r\nInjected: yes");
  EXPECT_EQ(parsed.host, "example.com");
  EXPECT_EQ(parsed.path, "/path\r\nInjected: yes");
}

TEST(parse_url, request_smuggling_style_authority_is_not_interpreted_as_headers) {
  const http::parsed_url parsed = http::parse_url("http://example.com\r\nHost:evil.test/ok");
  EXPECT_EQ(parsed.host, "example.com\r\nHost");
  EXPECT_EQ(parsed.port, "evil.test");
  EXPECT_EQ(parsed.path, "/ok");
}

TEST(parse_url, embedded_nul_in_path_is_preserved_in_string_storage) {
  const std::string url("http://example.com/a\0b", 22);
  const http::parsed_url parsed = http::parse_url(url);
  EXPECT_EQ(parsed.host, "example.com");
  ASSERT_EQ(parsed.path.size(), 4u);
  EXPECT_EQ(parsed.path[0], '/');
  EXPECT_EQ(parsed.path[1], 'a');
  EXPECT_EQ(parsed.path[2], '\0');
  EXPECT_EQ(parsed.path[3], 'b');
}

// =============================================================================
// simple_client integration tests (loopback server)
// =============================================================================

TEST(simple_client, execute_reads_successful_response_and_body) {
  loopback_http_server server("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\nhello");
  const http::http_client_options opts("http", "", "", "");
  http::simple_client client(opts);
  http::request request("GET", "127.0.0.1", "/health");
  std::ostringstream os;

  const http::response resp = client.execute(os, "127.0.0.1", std::to_string(server.port()), request);

  EXPECT_EQ(resp.status_code_, 200u);
  EXPECT_NE(server.captured_request().find("GET /health HTTP/1.0"), std::string::npos);
  EXPECT_EQ(os.str(), "hello");
}

TEST(simple_client, execute_throws_for_non_2xx_response) {
  loopback_http_server server("HTTP/1.1 500 Internal Error\r\nContent-Type: text/plain\r\n\r\nfail");
  const http::http_client_options opts("http", "", "", "");
  http::simple_client client(opts);
  http::request request("GET", "127.0.0.1", "/boom");
  std::ostringstream os;

  EXPECT_THROW(client.execute(os, "127.0.0.1", std::to_string(server.port()), request), socket_helpers::socket_exception);
}

TEST(simple_client, fetch_returns_payload_for_non_2xx_response) {
  loopback_http_server server("HTTP/1.1 404 Not Found\r\nContent-Type: text/plain\r\n\r\nnot-found");
  const http::http_client_options opts("http", "", "", "");
  http::simple_client client(opts);
  http::request request("GET", "127.0.0.1", "/missing");

  const http::response resp = client.fetch("127.0.0.1", std::to_string(server.port()), request);

  EXPECT_EQ(resp.status_code_, 404u);
  EXPECT_EQ(resp.payload_, "not-found");
}

TEST(simple_client, execute_throws_on_invalid_http_version) {
  loopback_http_server server("INVALID 200 OK\r\nHeader: value\r\n\r\nbody");
  const http::http_client_options opts("http", "", "", "");
  http::simple_client client(opts);
  http::request request("GET", "127.0.0.1", "/invalid");
  std::ostringstream os;

  EXPECT_THROW(client.execute(os, "127.0.0.1", std::to_string(server.port()), request), socket_helpers::socket_exception);
}

TEST(simple_client, download_success_for_loopback_http_server) {
  loopback_http_server server("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\ncontent");
  std::ostringstream os;
  std::string error_msg;

  const bool ok = http::simple_client::download("http", "127.0.0.1", std::to_string(server.port()), "/file", "", "", "", os, error_msg);

  EXPECT_TRUE(ok);
  EXPECT_TRUE(error_msg.empty());
  EXPECT_EQ(os.str(), "content");
}

#ifdef USE_SSL
namespace {

// Live OpenSSL objects, counted through ex_data callbacks: OpenSSL calls an
// index's new/free callback for every SSL (SSL_CTX) it creates and frees,
// whether or not the index is ever set on it.
std::atomic<int> live_ssl{0};
std::atomic<int> live_ssl_ctx{0};
void count_new(void *, void *, CRYPTO_EX_DATA *, int, long argl, void *) { ++(argl == 0 ? live_ssl : live_ssl_ctx); }
void count_free(void *, void *, CRYPTO_EX_DATA *, int, long argl, void *) { --(argl == 0 ? live_ssl : live_ssl_ctx); }
void start_counting_ssl_objects() {
  static const bool registered = [] {
    SSL_get_ex_new_index(0, nullptr, count_new, nullptr, count_free);
    SSL_CTX_get_ex_new_index(1, nullptr, count_new, nullptr, count_free);
    return true;
  }();
  (void)registered;
}

// A TLS server on 127.0.0.1 answering `requests` connections, one request
// each, with a complete response.
class loopback_https_server {
 public:
  loopback_https_server(const int requests, std::string response) : response_(std::move(response)) {
    const socket_helpers::generated_certificate identity = socket_helpers::generate_self_signed("localhost", 2048, 1, false);
    std::promise<unsigned short> port_promise;
    std::future<unsigned short> port_future = port_promise.get_future();
    thread_ = std::thread([this, requests, identity, p = std::move(port_promise)]() mutable {
      try {
        boost::asio::io_context io;
        boost::asio::ssl::context ctx(boost::asio::ssl::context::tls_server);
        ctx.use_certificate_chain(boost::asio::buffer(identity.cert_pem));
        ctx.use_private_key(boost::asio::buffer(identity.key_pem), boost::asio::ssl::context::pem);
        boost::asio::ip::tcp::acceptor acceptor(io, {boost::asio::ip::address_v4::loopback(), 0});
        p.set_value(acceptor.local_endpoint().port());
        for (int i = 0; i < requests; ++i) {
          boost::asio::ssl::stream<boost::asio::ip::tcp::socket> stream(io, ctx);
          acceptor.accept(stream.lowest_layer());
          stream.handshake(boost::asio::ssl::stream_base::server);
          boost::asio::streambuf request;
          boost::asio::read_until(stream, request, "\r\n\r\n");
          boost::asio::write(stream, boost::asio::buffer(response_));
          ++served_;
        }
      } catch (...) {
        try {
          p.set_exception(std::current_exception());
        } catch (...) {
        }
      }
    });
    port_ = std::to_string(port_future.get());
  }
  ~loopback_https_server() {
    if (thread_.joinable()) thread_.join();
  }
  // Waits for the server to finish, so every SSL object it made is freed.
  int join() {
    if (thread_.joinable()) thread_.join();
    return served_;
  }
  const std::string &port() const { return port_; }

 private:
  std::string response_;
  std::string port_;
  int served_ = 0;
  std::thread thread_;
};

}  // namespace

// A client reused for a second request (CheckProxmox makes two per check)
// replaces its TLS stream. Move-assigning the new stream over the old one
// leaked the old SSL object on Boost before 1.87, and with it the context it
// references - the whole parsed CA bundle - once per client.
TEST(simple_client, a_reused_tls_client_frees_every_ssl_object_it_made) {
  start_counting_ssl_objects();
  const int ssl_before = live_ssl.load();
  const int ctx_before = live_ssl_ctx.load();
  {
    loopback_https_server server(3, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok");
    {
      http::http_client_options opts("https", "1.2+", "none", "");
      opts.timeout_seconds_ = 10;
      http::simple_client client(opts);
      for (int i = 0; i < 3; ++i) {
        http::request request("GET", "localhost:" + server.port(), "/api2/json/version");
        const http::response resp = client.fetch_strict("127.0.0.1", server.port(), request);
        EXPECT_EQ(resp.status_code_, 200u) << "request " << i;
        EXPECT_EQ(resp.payload_, "ok") << "request " << i;
      }
    }
    EXPECT_EQ(server.join(), 3);
  }
  EXPECT_EQ(live_ssl.load(), ssl_before) << "SSL objects leaked by a reused TLS client";
  EXPECT_EQ(live_ssl_ctx.load(), ctx_before) << "SSL contexts leaked by a reused TLS client";
}
#endif  // USE_SSL

// =============================================================================
// http_packet parsing edge cases
// =============================================================================

TEST(http_response, construct_from_raw_data_without_status_line_terminator_is_empty) {
  const std::string raw = "HTTP/1.1 200";
  const std::vector<char> data(raw.begin(), raw.end());
  const http::response p(data);
  EXPECT_EQ(p.status_code_, 0);
  EXPECT_TRUE(p.payload_.empty());
}

// This used to assert that an unparseable status code throws, which is what
// the old lexical_cast did. It is the wrong contract: parse_status_line runs
// inside the response(vector<char>) constructor on bytes a remote peer chose,
// so throwing there propagates out of a constructor and past the caller. It
// was not even self-consistent - a status line with no space at all has always
// returned 500 rather than throwing. So a code we cannot read is 500 too,
// which keeps it out of every is_2xx() path.
TEST(http_response, parse_status_line_unreadable_status_code_is_500) {
  http::response p;
  EXPECT_NO_THROW(p.parse_status_line("HTTP/1.1 ABC"));
  EXPECT_EQ(p.status_code_, 500u);

  http::response q;
  EXPECT_NO_THROW(q.parse_status_line("HTTP/1.1 not-a-number Bad"));
  EXPECT_EQ(q.status_code_, 500u);
}

TEST(http_packet_helpers, find_header_break_matches_lf_cr) {
  EXPECT_TRUE(http::find_header_break('\n', '\r'));
  EXPECT_FALSE(http::find_header_break('\r', '\n'));
}

// =============================================================================
// Strict framing uses the same client transport, but rejects partial messages.
TEST(simple_client, strict_fetch_validates_message_framing) {
  for (const auto &raw : {
           "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello",
           "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5;ext=value\r\nhello\r\n0\r\nX-Trailer: yes\r\n\r\n",
           "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nhello",
           "HTTP/1.1 103 Early Hints\r\nLink: </foo>\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello"}) {
    loopback_http_server server(raw);
    http::http_client_options options("http", "", "none", "");
    options.timeout_seconds_ = 1;
    http::simple_client client(options);
    const auto response = client.fetch_strict("127.0.0.1", std::to_string(server.port()), http::request("GET", "localhost", "/"));
    EXPECT_EQ(response.status_code_, 200u);
    EXPECT_EQ(response.payload_, "hello") << raw;
  }
}

TEST(simple_client, strict_fetch_rejects_incomplete_and_malformed_messages) {
  for (const auto &raw : {
           "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhello",
           "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n",
           "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\nX-Trailer: yes\r\n",
           "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhelloXX0\r\n\r\n",
           "HTTP/1.1 200 OK\r\nContent-Length: nope\r\n\r\nhello",
           "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\nhello",
           "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n"}) {
    loopback_http_server server(raw);
    http::http_client_options options("http", "", "none", "");
    options.timeout_seconds_ = 1;
    http::simple_client client(options);
    EXPECT_THROW(client.fetch_strict("127.0.0.1", std::to_string(server.port()), http::request("GET", "localhost", "/")), std::exception) << raw;
  }
}

// A peer that was reached but stopped answering part way is an
// incomplete_response (still a socket_exception), saying how far it got - so
// a caller with a failover list can ask the next server rather than parse a
// partial body.
std::string incomplete_message_of(const std::string &raw, const std::chrono::milliseconds hold = std::chrono::milliseconds(0)) {
  loopback_http_server server(raw, hold);
  http::http_client_options options("http", "", "none", "");
  options.timeout_seconds_ = 1;
  http::simple_client client(options);
  try {
    client.fetch_strict("127.0.0.1", std::to_string(server.port()), http::request("GET", "localhost", "/"));
  } catch (const http::incomplete_response &e) {
    return e.what();
  } catch (const std::exception &e) {
    return std::string("not an incomplete_response: ") + e.what();
  }
  return "no exception";
}

TEST(simple_client, strict_fetch_says_how_far_an_incomplete_answer_got) {
  EXPECT_EQ(incomplete_message_of("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhello"),
            "Incomplete HTTP response: the connection closed after 5 of 10 body bytes");
  EXPECT_EQ(incomplete_message_of("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n"),
            "Incomplete HTTP response: the connection closed after 5 body bytes, before the last chunk");
  EXPECT_EQ(incomplete_message_of("HTTP/1.1 200 OK\r\nContent-Len"),
            "Incomplete HTTP response: the connection closed before the response headers were complete");
}

TEST(simple_client, strict_fetch_says_how_far_a_stalled_answer_got) {
  const std::chrono::milliseconds hold(2500);
  EXPECT_EQ(incomplete_message_of("HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\n{\"data\":{\"release\":\"", hold),
            "HTTP response read timed out after 1s, 20 of 1000 body bytes received");
  EXPECT_EQ(incomplete_message_of("HTTP/1.1 200 OK\r\n", hold), "HTTP response read timed out after 1s before the response headers were complete");
}

// A complete answer whose body arrives in the same read as its header, from a
// peer that then keeps the connection open, is done as soon as it is read:
// the body bytes already buffered behind the header must reach the parser
// before the client waits on the socket again, or a finished response waits
// out the whole timeout and is reported as incomplete.
TEST(simple_client, strict_fetch_finishes_a_body_read_with_its_header) {
  loopback_http_server server("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello", std::chrono::milliseconds(2500));
  http::http_client_options options("http", "", "none", "");
  options.timeout_seconds_ = 1;
  http::simple_client client(options);
  const auto started = std::chrono::steady_clock::now();
  const http::response r = client.fetch_strict("127.0.0.1", std::to_string(server.port()), http::request("GET", "localhost", "/"));
  EXPECT_EQ(200, r.status_code_);
  EXPECT_EQ("hello", r.payload_);
  EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::milliseconds(900));
}

// An answer over max_response_bytes_ is a response_too_large from both
// fetches, with the message it always had.
TEST(simple_client, an_answer_over_the_cap_is_response_too_large) {
  for (const bool strict : {false, true}) {
    loopback_http_server server("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n0123456789");
    http::http_client_options options("http", "", "none", "");
    options.timeout_seconds_ = 1;
    options.max_response_bytes_ = 4;
    http::simple_client client(options);
    const std::string port = std::to_string(server.port());
    try {
      if (strict) {
        client.fetch_strict("127.0.0.1", port, http::request("GET", "localhost", "/"));
      } else {
        client.fetch("127.0.0.1", port, http::request("GET", "localhost", "/"));
      }
      ADD_FAILURE() << "no exception, strict=" << strict;
    } catch (const http::response_too_large &e) {
      EXPECT_EQ(std::string(e.what()), "Response from 127.0.0.1:" + port + " exceeds the maximum size of 4 bytes") << strict;
    }
  }
}

// fetch() (the lenient path) is unchanged: a body cut short is returned as
// far as it got, without an error. Callers that must not accept that use
// fetch_strict().
TEST(simple_client, lenient_fetch_still_returns_a_body_cut_short) {
  loopback_http_server server("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhello");
  http::http_client_options options("http", "", "none", "");
  options.timeout_seconds_ = 1;
  http::simple_client client(options);
  EXPECT_EQ(client.fetch("127.0.0.1", std::to_string(server.port()), http::request("GET", "localhost", "/")).payload_, "hello");
}

TEST(simple_client, strict_fetch_handles_bodyless_responses_and_status_errors) {
  for (const auto &raw : {"HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n", "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n"}) {
    loopback_http_server server(raw);
    http::simple_client client(http::http_client_options("http", "", "none", ""));
    EXPECT_TRUE(client.fetch_strict("127.0.0.1", std::to_string(server.port()), http::request("GET", "localhost", "/")).payload_.empty());
  }
  loopback_http_server server("HTTP/1.1 200 OK\r\nContent-Length: 123\r\n\r\n");
  http::simple_client client(http::http_client_options("http", "", "none", ""));
  EXPECT_TRUE(client.fetch_strict("127.0.0.1", std::to_string(server.port()), http::request("HEAD", "localhost", "/")).payload_.empty());
}

// chunked transfer decoding
// =============================================================================

TEST(decode_chunked, single_chunk_then_terminator) {
  // Real-world shape seen from Icinga 2: <hex-size>\r\n<body>\r\n0\r\n\r\n.
  const std::string body = "{\"results\":[{\"code\":200,\"status\":\"Successfully processed check result for object 'h!s'.\"}]}";
  ASSERT_EQ(body.size(), 91u);                                // sanity: the size below must match the body
  const std::string raw = "5b\r\n" + body + "\r\n0\r\n\r\n";  // 5b == 91
  EXPECT_EQ(http::decode_chunked(raw), body);
}

TEST(decode_chunked, multiple_chunks_concatenate) {
  const std::string raw = "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";
  EXPECT_EQ(http::decode_chunked(raw), "hello world");
}

TEST(decode_chunked, ignores_chunk_extension) {
  const std::string raw = "5;ext=foo\r\nhello\r\n0\r\n\r\n";
  EXPECT_EQ(http::decode_chunked(raw), "hello");
}

TEST(decode_chunked, empty_body) {
  const std::string raw = "0\r\n\r\n";
  EXPECT_TRUE(http::decode_chunked(raw).empty());
}

TEST(decode_chunked, truncated_body_returns_partial) {
  // Chunk says 10 bytes but only 5 are present. The decoder should return
  // what it has rather than throwing.
  const std::string raw = "a\r\nhello";
  EXPECT_EQ(http::decode_chunked(raw), "hello");
}

TEST(decode_chunked, malformed_size_returns_partial) {
  const std::string raw = "5\r\nhello\r\nGARBAGE\r\n";
  EXPECT_EQ(http::decode_chunked(raw), "hello");
}

// =============================================================================
// response header normalisation: keys stored lower-case, values trimmed
// =============================================================================

TEST(http_response, headers_lowercased_on_storage) {
  http::response r;
  r.add_header("Transfer-Encoding", " chunked\r");  // value as it would arrive from add_header(line)
  EXPECT_EQ(r.headers_["transfer-encoding"], "chunked");
  EXPECT_EQ(r.headers_.count("Transfer-Encoding"), 0u);
}

TEST(http_response, parsed_header_line_lowercases_key_and_trims_value) {
  http::response r;
  r.add_header("Content-Type: text/html\r");
  EXPECT_EQ(r.headers_["content-type"], "text/html");
}
