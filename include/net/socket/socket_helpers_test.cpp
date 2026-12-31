// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <boost/algorithm/string.hpp>
#include <boost/asio.hpp>
#include <boost/asio/ip/host_name.hpp>
#include <boost/filesystem.hpp>
#include <fstream>
#include <net/socket/server.hpp>
#include <net/socket/socket_helpers.hpp>
#include <str/utils.hpp>
#include <string>
#include <vector>
#ifndef WIN32
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// =============================================================================
// socket_exception tests
// =============================================================================

TEST(SocketException, WhatReturnsMessage) {
  socket_helpers::socket_exception ex("test error");
  EXPECT_STREQ(ex.what(), "test error");
}

TEST(SocketException, ReasonReturnsMessage) {
  socket_helpers::socket_exception ex("reason text");
  EXPECT_EQ(ex.reason(), "reason text");
}

TEST(SocketException, CopyConstructor) {
  socket_helpers::socket_exception ex1("copy me");
  socket_helpers::socket_exception ex2(ex1);
  EXPECT_STREQ(ex2.what(), "copy me");
  EXPECT_EQ(ex2.reason(), ex1.reason());
}

TEST(SocketException, EmptyMessage) {
  socket_helpers::socket_exception ex("");
  EXPECT_STREQ(ex.what(), "");
  EXPECT_EQ(ex.reason(), "");
}

// =============================================================================
// server_exception tests
// =============================================================================

TEST(ServerException, WhatReturnsMessage) {
  socket_helpers::server::server_exception ex("server error");
  EXPECT_STREQ(ex.what(), "server error");
}

// =============================================================================
// connection_info default values
// =============================================================================

TEST(ConnectionInfo, DefaultValues) {
  socket_helpers::connection_info info;
  EXPECT_EQ(info.back_log, socket_helpers::connection_info::backlog_default);
  EXPECT_EQ(info.port_, "0");
  EXPECT_EQ(info.thread_pool_size, 0u);
  EXPECT_EQ(info.timeout, 30u);
  EXPECT_EQ(info.retry, 2);
  EXPECT_TRUE(info.reuse);
  EXPECT_TRUE(info.address.empty());
}

TEST(ConnectionInfo, GetPort) {
  socket_helpers::connection_info info;
  info.port_ = "5666";
  EXPECT_EQ(info.get_port(), "5666");
}

TEST(ConnectionInfo, GetIntPort) {
  socket_helpers::connection_info info;
  info.port_ = "5666";
  EXPECT_EQ(info.get_int_port(), 5666);
}

TEST(ConnectionInfo, GetAddress) {
  socket_helpers::connection_info info;
  info.address = "127.0.0.1";
  EXPECT_EQ(info.get_address(), "127.0.0.1");
}

TEST(ConnectionInfo, GetEndpointString) {
  socket_helpers::connection_info info;
  info.address = "192.168.1.1";
  info.port_ = "8080";
  EXPECT_EQ(info.get_endpoint_string(), "192.168.1.1:8080");
}

TEST(ConnectionInfo, GetEndpointStringEmptyAddress) {
  socket_helpers::connection_info info;
  info.port_ = "443";
  EXPECT_EQ(info.get_endpoint_string(), ":443");
}

TEST(ConnectionInfo, GetReuse) {
  socket_helpers::connection_info info;
  EXPECT_TRUE(info.get_reuse());
  info.reuse = false;
  EXPECT_FALSE(info.get_reuse());
}

TEST(ConnectionInfo, CopyConstructor) {
  socket_helpers::connection_info info;
  info.address = "10.0.0.1";
  info.port_ = "1234";
  info.thread_pool_size = 5;
  info.timeout = 60;
  info.retry = 3;
  info.reuse = false;
  info.back_log = 128;

  socket_helpers::connection_info copy(info);
  EXPECT_EQ(copy.address, "10.0.0.1");
  EXPECT_EQ(copy.port_, "1234");
  EXPECT_EQ(copy.thread_pool_size, 5u);
  EXPECT_EQ(copy.timeout, 60u);
  EXPECT_EQ(copy.retry, 3);
  EXPECT_FALSE(copy.reuse);
  EXPECT_EQ(copy.back_log, 128);
}

TEST(ConnectionInfo, AssignmentOperator) {
  socket_helpers::connection_info info;
  info.address = "10.0.0.2";
  info.port_ = "9999";
  info.timeout = 120;

  socket_helpers::connection_info other;
  other = info;
  EXPECT_EQ(other.address, "10.0.0.2");
  EXPECT_EQ(other.port_, "9999");
  EXPECT_EQ(other.timeout, 120u);
}

TEST(ConnectionInfo, ValidateSslDisabled) {
  socket_helpers::connection_info info;
  info.ssl.enabled = false;
  auto errors = info.validate_ssl();
  EXPECT_TRUE(errors.empty());
}

TEST(ConnectionInfo, ValidateCallsValidateSsl) {
  socket_helpers::connection_info info;
  info.ssl.enabled = false;
  auto errors = info.validate();
  EXPECT_TRUE(errors.empty());
}

// =============================================================================
// ssl_opts default values and to_string
// =============================================================================

TEST(SslOpts, DefaultValues) {
  socket_helpers::connection_info::ssl_opts opts;
  EXPECT_FALSE(opts.enabled);
  EXPECT_FALSE(opts.debug_verify);
  EXPECT_EQ(opts.tls_version, "1.2+");
  EXPECT_TRUE(opts.certificate.empty());
  EXPECT_TRUE(opts.certificate_format.empty());
  EXPECT_TRUE(opts.certificate_key.empty());
  EXPECT_TRUE(opts.ca_path.empty());
  EXPECT_TRUE(opts.allowed_ciphers.empty());
  EXPECT_TRUE(opts.dh_key.empty());
  EXPECT_TRUE(opts.verify_mode.empty());
  EXPECT_TRUE(opts.ssl_options.empty());
}

TEST(SslOpts, ToStringDisabled) {
  socket_helpers::connection_info::ssl_opts opts;
  EXPECT_EQ(opts.to_string(), "ssl disabled");
}

TEST(SslOpts, ToStringEnabledNoCert) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.enabled = true;
  opts.verify_mode = "none";
  std::string result = opts.to_string();
  EXPECT_NE(result.find("ssl enabled: none"), std::string::npos);
  EXPECT_NE(result.find("no certificate"), std::string::npos);
}

TEST(SslOpts, ToStringEnabledWithCert) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.enabled = true;
  opts.verify_mode = "peer";
  opts.certificate = "/path/to/cert.pem";
  opts.certificate_format = "PEM";
  opts.certificate_key = "/path/to/key.pem";
  std::string result = opts.to_string();
  EXPECT_NE(result.find("ssl enabled: peer"), std::string::npos);
  EXPECT_NE(result.find("cert: /path/to/cert.pem"), std::string::npos);
  EXPECT_NE(result.find("(PEM)"), std::string::npos);
}

TEST(SslOpts, ToStringDebugVerify) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.enabled = true;
  opts.debug_verify = true;
  std::string result = opts.to_string();
  EXPECT_NE(result.find("debug verify: on"), std::string::npos);
}

TEST(SslOpts, CopyConstructor) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.enabled = true;
  opts.debug_verify = true;
  opts.certificate = "cert.pem";
  opts.certificate_format = "PEM";
  opts.certificate_key = "key.pem";
  opts.ca_path = "/ca";
  opts.allowed_ciphers = "ALL";
  opts.dh_key = "dh.pem";
  opts.verify_mode = "peer";
  opts.tls_version = "1.3";
  opts.ssl_options = "no-sslv2";

  socket_helpers::connection_info::ssl_opts copy(opts);
  EXPECT_TRUE(copy.enabled);
  EXPECT_TRUE(copy.debug_verify);
  EXPECT_EQ(copy.certificate, "cert.pem");
  EXPECT_EQ(copy.certificate_format, "PEM");
  EXPECT_EQ(copy.certificate_key, "key.pem");
  EXPECT_EQ(copy.ca_path, "/ca");
  EXPECT_EQ(copy.allowed_ciphers, "ALL");
  EXPECT_EQ(copy.dh_key, "dh.pem");
  EXPECT_EQ(copy.verify_mode, "peer");
  EXPECT_EQ(copy.tls_version, "1.3");
  EXPECT_EQ(copy.ssl_options, "no-sslv2");
}

TEST(SslOpts, AssignmentOperator) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.enabled = true;
  opts.certificate = "cert.pem";
  opts.tls_version = "1.3";

  socket_helpers::connection_info::ssl_opts other;
  other = opts;
  EXPECT_TRUE(other.enabled);
  EXPECT_EQ(other.certificate, "cert.pem");
  EXPECT_EQ(other.tls_version, "1.3");
}

// =============================================================================
// connection_info to_string
// =============================================================================

TEST(ConnectionInfo, ToStringContainsEndpoint) {
  socket_helpers::connection_info info;
  info.address = "localhost";
  info.port_ = "5666";
  std::string result = info.to_string();
  EXPECT_NE(result.find("address: localhost:5666"), std::string::npos);
}

TEST(ConnectionInfo, ToStringContainsSslInfo) {
  socket_helpers::connection_info info;
  info.ssl.enabled = false;
  std::string result = info.to_string();
  EXPECT_NE(result.find("ssl disabled"), std::string::npos);
}

// =============================================================================
// expand_hostname
// =============================================================================

TEST(ExpandHostname, AutoReturnsSystemHostname) {
  std::string host = boost::asio::ip::host_name();
  EXPECT_EQ(socket_helpers::expand_hostname("auto"), host);
}

TEST(ExpandHostname, AutoLcLowercases) {
  std::string host = boost::asio::ip::host_name();
  std::string expected = boost::algorithm::to_lower_copy(host);
  EXPECT_EQ(socket_helpers::expand_hostname("auto-lc"), expected);
}

TEST(ExpandHostname, AutoUcUppercases) {
  std::string host = boost::asio::ip::host_name();
  std::string expected = boost::algorithm::to_upper_copy(host);
  EXPECT_EQ(socket_helpers::expand_hostname("auto-uc"), expected);
}

TEST(ExpandHostname, LiteralPassthroughWithoutPlaceholders) { EXPECT_EQ(socket_helpers::expand_hostname("static-name"), "static-name"); }

TEST(ExpandHostname, EmptyPassthrough) { EXPECT_EQ(socket_helpers::expand_hostname(""), ""); }

TEST(ExpandHostname, HostPlaceholderIsExpanded) {
  std::string out = socket_helpers::expand_hostname("prefix-${host}-suffix");
  EXPECT_EQ(out.find("${host}"), std::string::npos);
  EXPECT_NE(out.find("prefix-"), std::string::npos);
  EXPECT_NE(out.find("-suffix"), std::string::npos);
}

TEST(ExpandHostname, HostnamePlaceholderIsTheFullSystemName) {
  // ${host} stops at the first '.', ${hostname} does not - that is the whole
  // point of having both.
  const std::string host = boost::asio::ip::host_name();
  EXPECT_EQ(socket_helpers::expand_hostname("${hostname}"), host);
  EXPECT_EQ(socket_helpers::expand_hostname("a=${hostname}&b=1"), "a=" + host + "&b=1");
}

TEST(ExpandHostname, HostnameCasePlaceholders) {
  const std::string host = boost::asio::ip::host_name();
  EXPECT_EQ(socket_helpers::expand_hostname("${hostname_lc}"), boost::algorithm::to_lower_copy(host));
  EXPECT_EQ(socket_helpers::expand_hostname("${hostname_uc}"), boost::algorithm::to_upper_copy(host));
}

TEST(ExpandHostname, HostnameAndHostPlaceholdersDoNotCollide) {
  // "${host}" is a character-wise prefix of "${hostname}" up to the brace, so a
  // careless replace order would rewrite "${hostname}" into "<host>name}".
  const std::string host = boost::asio::ip::host_name();
  const std::string out = socket_helpers::expand_hostname("${hostname}|${host}|${hostname_lc}|${host_lc}");
  EXPECT_EQ(out.find("${"), std::string::npos) << out;
  EXPECT_EQ(out.find("name}"), std::string::npos) << out;
  EXPECT_EQ(out.substr(0, host.size()), host) << out;
}

TEST(ExpandHostname, CasePlaceholdersAreExpanded) {
  // No assertion on the exact host name (varies per machine), only that all
  // placeholders are substituted away.
  std::string out = socket_helpers::expand_hostname("${host_lc}|${host_uc}|${domain_lc}|${domain_uc}|${domain}");
  EXPECT_EQ(out.find("${"), std::string::npos);
}

// =============================================================================
// format_ipv6
//
// The pure formatting half of the ${address_ipv6*} placeholders (#349). The
// address discovery half is machine-dependent and covered below only as far as
// determinism allows.
// =============================================================================

TEST(FormatIpv6, CompressedLowercaseIsRfc5952) {
  const auto addr = boost::asio::ip::make_address_v6("2001:0db8:0000:2000:0000:0000:0000:0007");
  EXPECT_EQ(socket_helpers::format_ipv6(addr, false, true), "2001:db8:0:2000::7");
}

TEST(FormatIpv6, CompressedUppercase) {
  const auto addr = boost::asio::ip::make_address_v6("2001:0db8:0000:2000:0000:0000:0000:0007");
  EXPECT_EQ(socket_helpers::format_ipv6(addr, true, true), "2001:DB8:0:2000::7");
}

TEST(FormatIpv6, UncompressedLowercaseIsFullyPadded) {
  const auto addr = boost::asio::ip::make_address_v6("2001:db8:0:2000::7");
  EXPECT_EQ(socket_helpers::format_ipv6(addr, false, false), "2001:0db8:0000:2000:0000:0000:0000:0007");
}

TEST(FormatIpv6, UncompressedUppercase) {
  const auto addr = boost::asio::ip::make_address_v6("2001:db8:0:2000::7");
  EXPECT_EQ(socket_helpers::format_ipv6(addr, true, false), "2001:0DB8:0000:2000:0000:0000:0000:0007");
}

TEST(FormatIpv6, LoopbackBothForms) {
  const auto addr = boost::asio::ip::make_address_v6("::1");
  EXPECT_EQ(socket_helpers::format_ipv6(addr, false, true), "::1");
  EXPECT_EQ(socket_helpers::format_ipv6(addr, false, false), "0000:0000:0000:0000:0000:0000:0000:0001");
}

// =============================================================================
// ${address_*} placeholder expansion
//
// The resolved value is machine-dependent (and a machine may have no address
// in a family at all, in which case the token is deliberately left alone), so
// these assert the shape of the substitution, not a specific address.
// =============================================================================

namespace {
bool looks_like_ipv4(const std::string& value) {
  boost::system::error_code ec;
  boost::asio::ip::make_address_v4(value, ec);
  return !ec;
}
bool looks_like_ipv6(const std::string& value) {
  boost::system::error_code ec;
  boost::asio::ip::make_address_v6(value, ec);
  return !ec;
}
}  // namespace

TEST(ExpandHostname, AddressIpv4IsAnAddressOrLeftAlone) {
  const std::string out = socket_helpers::expand_hostname("ip-${address_ipv4}-end");
  if (out == "ip-${address_ipv4}-end") return;  // no usable IPv4 on this machine
  ASSERT_EQ(out.substr(0, 3), "ip-");
  ASSERT_EQ(out.substr(out.size() - 4), "-end");
  const std::string value = out.substr(3, out.size() - 7);
  EXPECT_TRUE(looks_like_ipv4(value)) << value;
}

TEST(ExpandHostname, AddressIpv6VariantsAgree) {
  const std::string out = socket_helpers::expand_hostname("${address_ipv6}|${address_ipv6_lc}|${address_ipv6_lc_comp}");
  if (out == "${address_ipv6}|${address_ipv6_lc}|${address_ipv6_lc_comp}") return;  // no usable IPv6 on this machine
  // All three spell the same canonical (lowercase, compressed) form.
  std::vector<std::string> parts;
  boost::algorithm::split(parts, out, boost::algorithm::is_any_of("|"));
  ASSERT_EQ(parts.size(), 3u);
  EXPECT_EQ(parts[0], parts[1]);
  EXPECT_EQ(parts[0], parts[2]);
  EXPECT_TRUE(looks_like_ipv6(parts[0])) << parts[0];
  EXPECT_EQ(parts[0], boost::algorithm::to_lower_copy(parts[0]));
}

TEST(ExpandHostname, AddressIpv6CaseAndPaddingVariants) {
  const std::string out = socket_helpers::expand_hostname("${address_ipv6_lc}|${address_ipv6_uc}|${address_ipv6_lc_uncomp}|${address_ipv6_uc_uncomp}");
  if (out.find("${") != std::string::npos) {
    // No usable IPv6: every token must have been left alone, not just some.
    EXPECT_EQ(out, "${address_ipv6_lc}|${address_ipv6_uc}|${address_ipv6_lc_uncomp}|${address_ipv6_uc_uncomp}");
    return;
  }
  std::vector<std::string> parts;
  boost::algorithm::split(parts, out, boost::algorithm::is_any_of("|"));
  ASSERT_EQ(parts.size(), 4u);
  EXPECT_EQ(parts[1], boost::algorithm::to_upper_copy(parts[0]));
  EXPECT_EQ(parts[3], boost::algorithm::to_upper_copy(parts[2]));
  // The uncompressed form is always eight fully padded groups.
  EXPECT_EQ(parts[2].size(), 39u) << parts[2];
  EXPECT_TRUE(looks_like_ipv6(parts[2])) << parts[2];
  // ...and both forms name the same address.
  EXPECT_EQ(boost::asio::ip::make_address_v6(parts[0]), boost::asio::ip::make_address_v6(parts[2]));
}

TEST(ExpandHostnamePlaceholders, AddressTokensAreExpandedWithoutHostTokens) {
  // The cheap "does the spec have any placeholder at all" gate must not skip a
  // spec that only carries address tokens.
  const std::string out = socket_helpers::expand_hostname_placeholders("${address_ipv4}");
  if (out != "${address_ipv4}") EXPECT_TRUE(looks_like_ipv4(out)) << out;
}

// =============================================================================
// expand_hostname_placeholders
//
// The half of expand_hostname which is applied to strings that are not host
// name specs - settings contexts and attachment paths (issue #458). It must
// substitute exactly what expand_hostname substitutes and nothing more.
// =============================================================================

TEST(ExpandHostnamePlaceholders, SubstitutesTheSamePlaceholders) {
  const std::string spec = "${hostname}|${host}|${domain}|${hostname_lc}|${host_uc}|${domain_lc}";
  EXPECT_EQ(socket_helpers::expand_hostname_placeholders(spec), socket_helpers::expand_hostname(spec));
  EXPECT_EQ(socket_helpers::expand_hostname_placeholders(spec).find("${"), std::string::npos);
}

TEST(ExpandHostnamePlaceholders, LeavesTheAutoShorthandsAlone) {
  // The whole reason this is a separate entry point: a settings context or an
  // attachment path named "auto" is a name, not a request for the host name.
  EXPECT_EQ(socket_helpers::expand_hostname_placeholders("auto"), "auto");
  EXPECT_EQ(socket_helpers::expand_hostname_placeholders("auto-lc"), "auto-lc");
  EXPECT_EQ(socket_helpers::expand_hostname_placeholders("auto-uc"), "auto-uc");
  // ...while expand_hostname still resolves them for the submit clients.
  EXPECT_EQ(socket_helpers::expand_hostname("auto"), boost::asio::ip::host_name());
}

TEST(ExpandHostnamePlaceholders, PassesThroughWhatHasNoPlaceholder) {
  EXPECT_EQ(socket_helpers::expand_hostname_placeholders(""), "");
  EXPECT_EQ(socket_helpers::expand_hostname_placeholders("ini:///etc/nsclient/nsclient.ini"), "ini:///etc/nsclient/nsclient.ini");
  // A path token is not ours to resolve - it belongs to the path manager, and
  // has to survive this pass untouched.
  EXPECT_EQ(socket_helpers::expand_hostname_placeholders("${shared-path}/nsclient.ini"), "${shared-path}/nsclient.ini");
}

TEST(ExpandHostnamePlaceholders, MixedWithAPathToken) {
  // The #458 case: the two kinds of placeholder share a syntax and a string,
  // and each pass must leave the other's tokens for it.
  const std::string out = socket_helpers::expand_hostname_placeholders("${shared-path}/${host}-nsclient.ini");
  const std::string host = str::utils::getToken(boost::asio::ip::host_name(), '.').first;
  EXPECT_EQ(out, "${shared-path}/" + host + "-nsclient.ini");
}

// =============================================================================
// expand_hostname_placeholders_in_path / sanitize_path_component
//
// The variant for values that land on the local file system. The host name is
// not fully under the operator's control (DHCP can set it on some systems), so
// what gets substituted into an attachment target or a settings context must
// not be able to carry a path separator or a dots-only component.
// =============================================================================

TEST(SanitizePathComponent, LeavesALegalHostNameAlone) {
  EXPECT_EQ(socket_helpers::sanitize_path_component("my-host"), "my-host");
  EXPECT_EQ(socket_helpers::sanitize_path_component("MY-HOST.example.com"), "MY-HOST.example.com");
  EXPECT_EQ(socket_helpers::sanitize_path_component("srv_01"), "srv_01");
  EXPECT_EQ(socket_helpers::sanitize_path_component(""), "");
}

TEST(SanitizePathComponent, MapsSeparatorsAndFriendsToUnderscore) {
  EXPECT_EQ(socket_helpers::sanitize_path_component("a/b"), "a_b");
  EXPECT_EQ(socket_helpers::sanitize_path_component("a\\b"), "a_b");
  EXPECT_EQ(socket_helpers::sanitize_path_component("../../etc/cron.d/evil"), ".._.._etc_cron.d_evil");
  EXPECT_EQ(socket_helpers::sanitize_path_component("a:b?c"), "a_b_c");
}

TEST(SanitizePathComponent, ADotsOnlyValueIsNotAPathComponent) {
  EXPECT_EQ(socket_helpers::sanitize_path_component("."), "_");
  EXPECT_EQ(socket_helpers::sanitize_path_component(".."), "_");
  // ...but dots inside a name are just dots.
  EXPECT_EQ(socket_helpers::sanitize_path_component("a..b"), "a..b");
}

TEST(ExpandHostnamePlaceholdersInPath, AgreesWithThePlainVariantForARealHostName) {
  // A real system host name is RFC-952 material, so on any sane machine the
  // two variants answer the same - the sanitizer only bites on a hostile name.
  const std::string spec = "${shared-path}/${host}-nsclient.ini|${hostname}|${domain_uc}";
  EXPECT_EQ(socket_helpers::expand_hostname_placeholders_in_path(spec), socket_helpers::expand_hostname_placeholders(spec));
}

TEST(ExpandHostnamePlaceholdersInPath, LeavesNonHostTokensAndShorthandsAlone) {
  EXPECT_EQ(socket_helpers::expand_hostname_placeholders_in_path("${shared-path}/nsclient.ini"), "${shared-path}/nsclient.ini");
  EXPECT_EQ(socket_helpers::expand_hostname_placeholders_in_path("auto"), "auto");
}

// =============================================================================
// client_verify_mode_disables_verification
// =============================================================================
//
// The predicate a client module consults before it sends credentials over a
// TLS session that may not be verified. Pure string logic, so it is exercised
// in every build flavour; the SSL-only block below pins it against the parser
// it mirrors.

TEST(ClientVerifyMode, DisabledWhenNoTokenEnablesPeerVerification) {
  // All of these resolve to verify_none: an empty string parses to no flags at
  // all, "none" is explicit, and fail-if-no-cert does nothing without
  // verify_peer.
  EXPECT_TRUE(socket_helpers::client_verify_mode_disables_verification(""));
  EXPECT_TRUE(socket_helpers::client_verify_mode_disables_verification("none"));
  EXPECT_TRUE(socket_helpers::client_verify_mode_disables_verification("fail-if-no-cert"));
  EXPECT_TRUE(socket_helpers::client_verify_mode_disables_verification("fail-if-no-peer-cert"));
  EXPECT_TRUE(socket_helpers::client_verify_mode_disables_verification("client-certificate"));
}

TEST(ClientVerifyMode, EnabledByAnyPeerToken) {
  EXPECT_FALSE(socket_helpers::client_verify_mode_disables_verification("peer"));
  EXPECT_FALSE(socket_helpers::client_verify_mode_disables_verification("certificate"));
  EXPECT_FALSE(socket_helpers::client_verify_mode_disables_verification("peer-cert"));
  // The parser ORs the flags together, so a list naming peer anywhere verifies
  // even when it also says none.
  EXPECT_FALSE(socket_helpers::client_verify_mode_disables_verification("none,peer"));
  EXPECT_FALSE(socket_helpers::client_verify_mode_disables_verification("peer,fail-if-no-cert"));
}

TEST(ClientVerifyMode, AnUnparsableModeIsNotReportedAsDisabled) {
  // The parser throws on a token it does not know, so such a mode never
  // produces a connection at all - let the attempt report the configuration
  // error rather than warn about an unverified submission that never happens.
  EXPECT_FALSE(socket_helpers::client_verify_mode_disables_verification("workarounds"));
  EXPECT_FALSE(socket_helpers::client_verify_mode_disables_verification("client-once"));
  EXPECT_FALSE(socket_helpers::client_verify_mode_disables_verification("single"));
  EXPECT_FALSE(socket_helpers::client_verify_mode_disables_verification("none,typo"));
}

#ifdef USE_SSL
// =============================================================================
// SSL-specific: get_verify_mode
// =============================================================================

TEST(SslOptsVerifyMode, None) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "none";
  auto mode = opts.get_verify_mode();
  EXPECT_EQ(+mode & +boost::asio::ssl::context_base::verify_none, +boost::asio::ssl::context_base::verify_none);
}

TEST(SslOptsVerifyMode, Peer) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "peer";
  auto mode = opts.get_verify_mode();
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_peer, 0);
}

TEST(SslOptsVerifyMode, FailIfNoCert) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "fail-if-no-cert";
  auto mode = opts.get_verify_mode();
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_fail_if_no_peer_cert, 0);
}

TEST(SslOptsVerifyMode, PeerCert) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "peer-cert";
  auto mode = opts.get_verify_mode();
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_peer, 0);
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_fail_if_no_peer_cert, 0);
}

TEST(SslOptsVerifyMode, ClientOnce) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "client-once";
  auto mode = opts.get_verify_mode();
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_client_once, 0);
}

// `workarounds` and `single` are documented under `verify mode`, but they are
// SSL context options rather than verify bits. They used to be OR-ed into the
// value handed to SSL_CTX_set_verify, which only fed it flags it ignores.
// They now land in get_ctx_opts(), which is applied with
// context.set_options() and is where they take effect.

TEST(SslOptsVerifyMode, WorkaroundsIsNotAVerifyBit) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "workarounds";
  EXPECT_EQ(+opts.get_verify_mode(), +boost::asio::ssl::context_base::verify_none);
  EXPECT_NE(opts.get_ctx_opts() & +boost::asio::ssl::context::default_workarounds, 0);
}

TEST(SslOptsVerifyMode, SingleIsNotAVerifyBit) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "single";
  EXPECT_EQ(+opts.get_verify_mode(), +boost::asio::ssl::context_base::verify_none);
  // single_dh_use is 0x0 (a no-op) on OpenSSL 3.0+, so only assert when non-zero
  if constexpr (+boost::asio::ssl::context::single_dh_use != 0) {
    EXPECT_NE(opts.get_ctx_opts() & +boost::asio::ssl::context::single_dh_use, 0);
  }
}

TEST(SslOptsVerifyMode, ContextOptionsDoNotDisturbTheVerifyBits) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "peer-cert,workarounds";
  const auto mode = opts.get_verify_mode();
  EXPECT_EQ(+mode, +boost::asio::ssl::context_base::verify_peer | +boost::asio::ssl::context_base::verify_fail_if_no_peer_cert);
}

TEST(SslOptsVerifyMode, CommaDelimited) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "peer,fail-if-no-cert";
  auto mode = opts.get_verify_mode();
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_peer, 0);
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_fail_if_no_peer_cert, 0);
}

// The spelling the permissions guide, the `client identity source` help text
// and OpenSSL itself use. It was not in the server vocabulary, and an unknown
// token was dropped, so `peer,fail-if-no-peer-cert` resolved to bare
// verify_peer: the listener asked for a client certificate and completed the
// handshake when none arrived. Mutual TLS an operator believed was on was an
// IP filter.
TEST(SslOptsVerifyMode, DocumentedFailIfNoPeerCertSpellingSetsTheBit) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "peer,fail-if-no-peer-cert";
  const auto mode = opts.get_verify_mode();
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_peer, 0);
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_fail_if_no_peer_cert, 0);
}

TEST(SslOptsVerifyMode, ClientCertificateAndCertificateAliases) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "certificate,client-certificate";
  const auto mode = opts.get_verify_mode();
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_peer, 0);
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_fail_if_no_peer_cert, 0);
}

TEST(SslOptsVerifyMode, WhitespaceAroundTokensIsIgnored) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = " peer , fail-if-no-peer-cert ,";
  const auto mode = opts.get_verify_mode();
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_peer, 0);
  EXPECT_NE(+mode & +boost::asio::ssl::context_base::verify_fail_if_no_peer_cert, 0);
  // And the context-option half of the same string trims identically, so a
  // spaced-out list cannot mean one thing to the verify bits and another to
  // the context flags.
  opts.verify_mode = "peer , workarounds";
  EXPECT_NE(opts.get_ctx_opts() & +boost::asio::ssl::context::default_workarounds, 0);
}

TEST(SslOptsVerifyMode, UnknownTokenIsRejected) {
  // Fail closed: the listener that cannot parse its own verify mode must not
  // come up with whatever bits survived the typo.
  for (const char *mode : {"bogus", "peer,fail-if-no-peer-cet", "Peer", "peer-certificate", "none,typo"}) {
    socket_helpers::connection_info::ssl_opts opts;
    opts.verify_mode = mode;
    EXPECT_THROW(opts.get_verify_mode(), socket_helpers::socket_exception) << "verify mode: '" << mode << "'";
  }
}

TEST(SslOptsVerifyMode, RejectionNamesTheOffendingToken) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.verify_mode = "peer,fail-if-no-peer-cet";
  try {
    opts.get_verify_mode();
    FAIL() << "expected a socket_exception";
  } catch (const socket_helpers::socket_exception &e) {
    EXPECT_NE(e.reason().find("fail-if-no-peer-cet"), std::string::npos) << e.reason();
  }
}

// Every token the server parser accepts, accepted. This is the list the
// settings description advertises; if one is added there it belongs here too.
TEST(SslOptsVerifyMode, EveryAdvertisedTokenParses) {
  for (const char *mode : {"", "none", "peer", "certificate", "fail-if-no-cert", "fail-if-no-peer-cert", "client-certificate", "peer-cert", "client-once",
                           "workarounds", "single"}) {
    socket_helpers::connection_info::ssl_opts opts;
    opts.verify_mode = mode;
    EXPECT_NO_THROW(opts.get_verify_mode()) << "verify mode: '" << mode << "'";
  }
}

// =============================================================================
// SSL-specific: get_tls_min_version
// =============================================================================

TEST(SslOptsTlsMinVersion, Tls13) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "tlsv1.3";
  EXPECT_EQ(opts.get_tls_min_version(), TLS1_3_VERSION);
}

TEST(SslOptsTlsMinVersion, Tls13Short) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "1.3";
  EXPECT_EQ(opts.get_tls_min_version(), TLS1_3_VERSION);
}

TEST(SslOptsTlsMinVersion, Tls12) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "tlsv1.2";
  EXPECT_EQ(opts.get_tls_min_version(), TLS1_2_VERSION);
}

TEST(SslOptsTlsMinVersion, Tls12WithPlus) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "tlsv1.2+";
  EXPECT_EQ(opts.get_tls_min_version(), TLS1_2_VERSION);
}

TEST(SslOptsTlsMinVersion, Tls11) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "tls1.1";
  EXPECT_EQ(opts.get_tls_min_version(), TLS1_1_VERSION);
}

TEST(SslOptsTlsMinVersion, Tls10) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "tls1.0";
  EXPECT_EQ(opts.get_tls_min_version(), TLS1_VERSION);
}

TEST(SslOptsTlsMinVersion, Sslv3) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "sslv3";
  EXPECT_EQ(opts.get_tls_min_version(), SSL3_VERSION);
}

TEST(SslOptsTlsMinVersion, Ssl3Alias) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "ssl3";
  EXPECT_EQ(opts.get_tls_min_version(), SSL3_VERSION);
}

TEST(SslOptsTlsMinVersion, InvalidThrows) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "invalid";
  EXPECT_THROW(opts.get_tls_min_version(), socket_helpers::socket_exception);
}

TEST(SslOptsTlsMinVersion, EmptyThrows) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "";
  EXPECT_THROW(opts.get_tls_min_version(), socket_helpers::socket_exception);
}

TEST(SslOptsTlsMinVersion, CaseInsensitive) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "TLSv1.2";
  EXPECT_EQ(opts.get_tls_min_version(), TLS1_2_VERSION);
}

// =============================================================================
// SSL-specific: get_tls_max_version
// =============================================================================

TEST(SslOptsTlsMaxVersion, Tls13Exact) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "tlsv1.3";
  EXPECT_EQ(opts.get_tls_max_version(), TLS1_3_VERSION);
}

TEST(SslOptsTlsMaxVersion, Tls12Plus) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "tlsv1.2+";
  EXPECT_EQ(opts.get_tls_max_version(), TLS1_3_VERSION);
}

TEST(SslOptsTlsMaxVersion, Tls12Exact) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "tlsv1.2";
  EXPECT_EQ(opts.get_tls_max_version(), TLS1_2_VERSION);
}

TEST(SslOptsTlsMaxVersion, Tls11Exact) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "tlsv1.1";
  EXPECT_EQ(opts.get_tls_max_version(), TLS1_1_VERSION);
}

TEST(SslOptsTlsMaxVersion, Tls10Exact) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "tls1.0";
  EXPECT_EQ(opts.get_tls_max_version(), TLS1_VERSION);
}

TEST(SslOptsTlsMaxVersion, Sslv3Plus) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "sslv3+";
  EXPECT_EQ(opts.get_tls_max_version(), TLS1_3_VERSION);
}

TEST(SslOptsTlsMaxVersion, Sslv3Exact) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "sslv3";
  EXPECT_EQ(opts.get_tls_max_version(), SSL3_VERSION);
}

TEST(SslOptsTlsMaxVersion, InvalidThrows) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "garbage";
  EXPECT_THROW(opts.get_tls_max_version(), socket_helpers::socket_exception);
}

TEST(SslOptsTlsMaxVersion, EmptyThrows) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "";
  EXPECT_THROW(opts.get_tls_max_version(), socket_helpers::socket_exception);
}

TEST(SslOptsTlsMaxVersion, Tls11Plus) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "1.1+";
  EXPECT_EQ(opts.get_tls_max_version(), TLS1_3_VERSION);
}

// =============================================================================
// SSL-specific: get_certificate_format / get_certificate_key_format
// =============================================================================

TEST(SslOptsCertFormat, DefaultIsPem) {
  socket_helpers::connection_info::ssl_opts opts;
  EXPECT_EQ(+opts.get_certificate_format(), +boost::asio::ssl::context::pem);
}

TEST(SslOptsCertFormat, Asn1) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.certificate_format = "asn1";
  EXPECT_EQ(+opts.get_certificate_format(), +boost::asio::ssl::context::asn1);
}

TEST(SslOptsCertFormat, Pem) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.certificate_format = "PEM";
  EXPECT_EQ(+opts.get_certificate_format(), +boost::asio::ssl::context::pem);
}

TEST(SslOptsCertKeyFormat, DefaultIsPem) {
  socket_helpers::connection_info::ssl_opts opts;
  EXPECT_EQ(+opts.get_certificate_key_format(), +boost::asio::ssl::context::pem);
}

TEST(SslOptsCertKeyFormat, Asn1) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.certificate_key_format = "asn1";
  EXPECT_EQ(+opts.get_certificate_key_format(), +boost::asio::ssl::context::asn1);
}

// =============================================================================
// SSL-specific: get_ctx_opts
// =============================================================================

TEST(SslOptsCtxOpts, Empty) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.ssl_options = "";
  EXPECT_EQ(opts.get_ctx_opts(), 0);
}

TEST(SslOptsCtxOpts, DefaultWorkarounds) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.ssl_options = "default-workarounds";
  EXPECT_NE(opts.get_ctx_opts() & +boost::asio::ssl::context::default_workarounds, 0);
}

TEST(SslOptsCtxOpts, NoSslv2) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.ssl_options = "no-sslv2";
  // SSL_OP_NO_SSLv2 is 0x0 (no-op) on OpenSSL 3.0+, so only assert when non-zero
  if constexpr (+boost::asio::ssl::context::no_sslv2 != 0) {
    EXPECT_NE(opts.get_ctx_opts() & +boost::asio::ssl::context::no_sslv2, 0);
  }
}

TEST(SslOptsCtxOpts, NoSslv3) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.ssl_options = "no-sslv3";
  EXPECT_NE(opts.get_ctx_opts() & +boost::asio::ssl::context::no_sslv3, 0);
}

TEST(SslOptsCtxOpts, NoTlsv1) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.ssl_options = "no-tlsv1";
  EXPECT_NE(opts.get_ctx_opts() & +boost::asio::ssl::context::no_tlsv1, 0);
}

TEST(SslOptsCtxOpts, NoTlsv11) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.ssl_options = "no-tlsv1_1";
  EXPECT_NE(opts.get_ctx_opts() & +boost::asio::ssl::context::no_tlsv1_1, 0);
}

TEST(SslOptsCtxOpts, NoTlsv12) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.ssl_options = "no-tlsv1_2";
  EXPECT_NE(opts.get_ctx_opts() & +boost::asio::ssl::context::no_tlsv1_2, 0);
}

TEST(SslOptsCtxOpts, NoTlsv13) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.ssl_options = "no-tlsv1_3";
  EXPECT_NE(opts.get_ctx_opts() & +boost::asio::ssl::context::no_tlsv1_3, 0);
}

TEST(SslOptsCtxOpts, SingleDhUse) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.ssl_options = "single-dh-use";
  // SSL_OP_SINGLE_DH_USE is 0x0 (no-op) on OpenSSL 3.0+, so only assert when non-zero
  if constexpr (+boost::asio::ssl::context::single_dh_use != 0) {
    EXPECT_NE(opts.get_ctx_opts() & +boost::asio::ssl::context::single_dh_use, 0);
  }
}

TEST(SslOptsCtxOpts, MultipleCombined) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.ssl_options = "default-workarounds,no-sslv3,no-tlsv1";
  long result = opts.get_ctx_opts();
  EXPECT_NE(result & +boost::asio::ssl::context::default_workarounds, 0);
  EXPECT_NE(result & +boost::asio::ssl::context::no_sslv3, 0);
  EXPECT_NE(result & +boost::asio::ssl::context::no_tlsv1, 0);
}

TEST(SslOptsCtxOpts, UnknownOptionIgnored) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.ssl_options = "unknown-option";
  EXPECT_EQ(opts.get_ctx_opts(), 0);
}

// =============================================================================
// SSL-specific: connection_info::get_ctx_opts (delegates to ssl_opts)
// =============================================================================

TEST(ConnectionInfoCtxOpts, DelegatesToSslOpts) {
  socket_helpers::connection_info info;
  info.ssl.ssl_options = "no-sslv3";
  EXPECT_NE(info.get_ctx_opts() & +boost::asio::ssl::context::no_sslv3, 0);
}

// =============================================================================
// SSL-specific: tls_method_parser
// =============================================================================

TEST(TlsMethodParser, Tls13) { EXPECT_EQ(+socket_helpers::tls_method_parser("tlsv1.3"), +boost::asio::ssl::context::tlsv13); }

TEST(TlsMethodParser, Tls13Short) { EXPECT_EQ(+socket_helpers::tls_method_parser("1.3"), +boost::asio::ssl::context::tlsv13); }

TEST(TlsMethodParser, Tls12) { EXPECT_EQ(+socket_helpers::tls_method_parser("tlsv1.2"), +boost::asio::ssl::context::tlsv12); }

// A '+' form must resolve to the generic method: the version-pinned methods
// pin the maximum protocol version too, so returning tlsv12 for "1.2+" meant
// TLS 1.2 ONLY and silently excluded TLS 1.3. The floor lives in
// tls_min_version_parser / apply_tls_min_version instead.
TEST(TlsMethodParser, Tls12WithPlus) { EXPECT_EQ(+socket_helpers::tls_method_parser("tlsv1.2+"), +boost::asio::ssl::context::tls); }

TEST(TlsMethodParser, Tls12WithPlusShort) { EXPECT_EQ(+socket_helpers::tls_method_parser("1.2+"), +boost::asio::ssl::context::tls); }

TEST(TlsMethodParser, Tls13WithPlus) { EXPECT_EQ(+socket_helpers::tls_method_parser("1.3+"), +boost::asio::ssl::context::tls); }

// "any" is documented next to the numeric versions and must parse rather than
// throw: generic method, no pin, no floor.
TEST(TlsMethodParser, Any) { EXPECT_EQ(+socket_helpers::tls_method_parser("any"), +boost::asio::ssl::context::tls); }

TEST(TlsMethodParser, InvalidPlusThrows) { EXPECT_THROW(socket_helpers::tls_method_parser("1.4+"), socket_helpers::socket_exception); }

// sslv3+ is advertised by the `tls version` settings description alongside
// the other '+' forms, but the floor lookup this validates through left
// sslv3 out - so it threw here and the listener never started.
TEST(TlsMethodParser, Sslv3WithPlus) { EXPECT_EQ(+socket_helpers::tls_method_parser("sslv3+"), +boost::asio::ssl::context::tls); }

TEST(TlsMethodParser, Ssl3WithPlus) { EXPECT_EQ(+socket_helpers::tls_method_parser("ssl3+"), +boost::asio::ssl::context::tls); }

TEST(TlsMethodParser, Tls11) { EXPECT_EQ(+socket_helpers::tls_method_parser("tls1.1"), +boost::asio::ssl::context::tlsv11); }

TEST(TlsMethodParser, Tls10) { EXPECT_EQ(+socket_helpers::tls_method_parser("tls1.0"), +boost::asio::ssl::context::tlsv1); }

TEST(TlsMethodParser, Sslv3) { EXPECT_EQ(+socket_helpers::tls_method_parser("sslv3"), +boost::asio::ssl::context::sslv23); }

TEST(TlsMethodParser, Ssl3) { EXPECT_EQ(+socket_helpers::tls_method_parser("ssl3"), +boost::asio::ssl::context::sslv23); }

TEST(TlsMethodParser, CaseInsensitive) { EXPECT_EQ(+socket_helpers::tls_method_parser("TLSv1.2"), +boost::asio::ssl::context::tlsv12); }

TEST(TlsMethodParser, InvalidThrows) { EXPECT_THROW(socket_helpers::tls_method_parser("invalid"), socket_helpers::socket_exception); }

TEST(TlsMethodParser, EmptyThrows) { EXPECT_THROW(socket_helpers::tls_method_parser(""), socket_helpers::socket_exception); }

// =============================================================================
// SSL-specific: tls_min_version_parser / apply_tls_min_version
// =============================================================================

TEST(TlsMinVersionParser, Tls12PlusAsksForTls12Floor) { EXPECT_EQ(socket_helpers::tls_min_version_parser("1.2+"), TLS1_2_VERSION); }

TEST(TlsMinVersionParser, Tls13PlusAsksForTls13Floor) { EXPECT_EQ(socket_helpers::tls_min_version_parser("tlsv1.3+"), TLS1_3_VERSION); }

TEST(TlsMinVersionParser, Tls10PlusAsksForTls10Floor) { EXPECT_EQ(socket_helpers::tls_min_version_parser("1.0+"), TLS1_VERSION); }

TEST(TlsMinVersionParser, Sslv3PlusAsksForAnSsl3Floor) { EXPECT_EQ(socket_helpers::tls_min_version_parser("sslv3+"), SSL3_VERSION); }

TEST(TlsMinVersionParser, AnExactVersionCarriesNoFloor) {
  // The pinned method already constrains both ends; a floor would be redundant.
  EXPECT_EQ(socket_helpers::tls_min_version_parser("1.2"), 0);
}

TEST(TlsMinVersionParser, AnyCarriesNoFloor) { EXPECT_EQ(socket_helpers::tls_min_version_parser("any"), 0); }

TEST(TlsMinVersionParser, EmptyCarriesNoFloor) { EXPECT_EQ(socket_helpers::tls_min_version_parser(""), 0); }

TEST(TlsMinVersionParser, InvalidPlusThrows) { EXPECT_THROW(socket_helpers::tls_min_version_parser("1.4+"), socket_helpers::socket_exception); }

TEST(ApplyTlsMinVersion, SetsTheFloorOnAGenericContext) {
  boost::asio::ssl::context ctx(socket_helpers::tls_method_parser("1.2+"));
  socket_helpers::apply_tls_min_version(ctx, "1.2+");
  EXPECT_EQ(SSL_CTX_get_min_proto_version(ctx.native_handle()), TLS1_2_VERSION);
}

TEST(ApplyTlsMinVersion, LeavesAFloorlessVersionAlone) {
  boost::asio::ssl::context ctx(socket_helpers::tls_method_parser("any"));
  const long before = SSL_CTX_get_min_proto_version(ctx.native_handle());
  socket_helpers::apply_tls_min_version(ctx, "any");
  EXPECT_EQ(SSL_CTX_get_min_proto_version(ctx.native_handle()), before);
}

// =============================================================================
// SSL-specific: verify_mode_parser
// =============================================================================

TEST(VerifyModeParser, None) {
  auto mode = socket_helpers::verify_mode_parser("none");
  EXPECT_EQ(+mode & +boost::asio::ssl::verify_none, +boost::asio::ssl::verify_none);
}

TEST(VerifyModeParser, Peer) {
  auto mode = socket_helpers::verify_mode_parser("peer");
  EXPECT_NE(+mode & +boost::asio::ssl::verify_peer, 0);
}

TEST(VerifyModeParser, Certificate) {
  auto mode = socket_helpers::verify_mode_parser("certificate");
  EXPECT_NE(+mode & +boost::asio::ssl::verify_peer, 0);
}

TEST(VerifyModeParser, FailIfNoCert) {
  auto mode = socket_helpers::verify_mode_parser("fail-if-no-cert");
  EXPECT_NE(+mode & +boost::asio::ssl::verify_fail_if_no_peer_cert, 0);
}

TEST(VerifyModeParser, FailIfNoPeerCert) {
  auto mode = socket_helpers::verify_mode_parser("fail-if-no-peer-cert");
  EXPECT_NE(+mode & +boost::asio::ssl::verify_fail_if_no_peer_cert, 0);
}

TEST(VerifyModeParser, ClientCertificate) {
  auto mode = socket_helpers::verify_mode_parser("client-certificate");
  EXPECT_NE(+mode & +boost::asio::ssl::verify_fail_if_no_peer_cert, 0);
}

TEST(VerifyModeParser, PeerCert) {
  auto mode = socket_helpers::verify_mode_parser("peer-cert");
  EXPECT_NE(+mode & +boost::asio::ssl::verify_peer, 0);
  EXPECT_NE(+mode & +boost::asio::ssl::verify_fail_if_no_peer_cert, 0);
}

TEST(VerifyModeParser, InvalidThrows) { EXPECT_THROW(socket_helpers::verify_mode_parser("bogus"), socket_helpers::socket_exception); }

TEST(VerifyModeParser, CommaDelimited) {
  auto mode = socket_helpers::verify_mode_parser("peer,fail-if-no-cert");
  EXPECT_NE(+mode & +boost::asio::ssl::verify_peer, 0);
  EXPECT_NE(+mode & +boost::asio::ssl::verify_fail_if_no_peer_cert, 0);
}

// client_verify_mode_disables_verification() answers the same question as the
// parser - "does this mode leave the peer unverified?" - but has to do it
// without OpenSSL, so it re-implements the token vocabulary rather than calling
// verify_mode_parser. This is the seam where the two can drift apart: a token
// added to the parser and forgotten here would make a client stop warning that
// it is about to send credentials to an unverified peer. Assert them equal on
// every value the parser accepts, and on the shapes it rejects.
TEST(VerifyModeMirror, AgreesWithTheParserOnEveryAcceptedMode) {
  const char *modes[] = {"",
                         "none",
                         "peer",
                         "certificate",
                         "peer-cert",
                         "fail-if-no-cert",
                         "fail-if-no-peer-cert",
                         "client-certificate",
                         "none,peer",
                         "peer,fail-if-no-cert",
                         "none,fail-if-no-cert",
                         "peer-cert,none",
                         "certificate,client-certificate"};
  for (const char *mode : modes) {
    const bool parsed_leaves_peer_unverified = (+socket_helpers::verify_mode_parser(mode) & +boost::asio::ssl::verify_peer) == 0;
    EXPECT_EQ(socket_helpers::client_verify_mode_disables_verification(mode), parsed_leaves_peer_unverified) << "verify mode: '" << mode << "'";
  }
}

TEST(VerifyModeMirror, ReportsAModeTheParserRejectsAsVerifying) {
  // A rejected mode never produces a connection at all - the parser throws and
  // the attempt fails with the configuration error - so calling it "disabled"
  // would warn about an unverified submission that never happens. This includes
  // the tokens ssl_opts::get_verify_mode() accepts on the server side, which is
  // exactly the mode string this predicate must not be pointed at.
  for (const char *mode : {"bogus", "client-once", "workarounds", "single", "none,typo"}) {
    EXPECT_THROW(socket_helpers::verify_mode_parser(mode), socket_helpers::socket_exception) << "verify mode: '" << mode << "'";
    EXPECT_FALSE(socket_helpers::client_verify_mode_disables_verification(mode)) << "verify mode: '" << mode << "'";
  }
}

// =============================================================================
// extract_peer_subject_dn / format_subject_dn_rfc2253
// =============================================================================
//
// extract_peer_subject_dn pulls the verified Subject DN out of an SSL
// session and is what NRPEServer feeds to the permission system as the
// principal. Wrong output here = wrong policy decision in production
// (either silently allowing or silently denying), so the formatting needs
// real coverage.
//
// We can't stand up a TLS session in a unit test, but we CAN construct
// an X509 in memory, set its Subject to a known value, and exercise the
// format helper directly. The format helper is what extract_peer_subject_dn
// delegates to internally, so testing it covers the interesting path.
// The null-input paths of extract_peer_subject_dn we cover separately.

#include <openssl/x509.h>

namespace {

// Build a fresh X509 with the supplied Subject attributes (an ordered
// list of (NID, value) pairs - order matters because the resulting DN
// is printed in the order the entries were appended). Caller takes
// ownership; pair with X509_free.
//
// We construct an X509 rather than just an X509_NAME because the
// public helper takes the cert; this also exercises the
// X509_get_subject_name path inside format_subject_dn_rfc2253.
X509* make_test_cert(const std::vector<std::pair<int, std::string>>& subject_entries) {
  X509* cert = X509_new();
  if (!cert) return nullptr;
  X509_NAME* name = X509_NAME_new();
  if (!name) {
    X509_free(cert);
    return nullptr;
  }
  for (const auto& entry : subject_entries) {
    X509_NAME_add_entry_by_NID(name, entry.first, MBSTRING_UTF8, reinterpret_cast<const unsigned char*>(entry.second.c_str()),
                               static_cast<int>(entry.second.size()), -1, 0);
  }
  X509_set_subject_name(cert, name);
  X509_NAME_free(name);
  return cert;
}

}  // namespace

TEST(ExtractPeerSubjectDn, NullSslReturnsEmpty) {
  // Defensive: extract_peer_subject_dn is called from ssl_connection
  // right after handshake. If something has gone wrong upstream and a
  // null SSL* reaches us, return empty rather than dereferencing.
  EXPECT_EQ("", socket_helpers::extract_peer_subject_dn(nullptr));
}

TEST(FormatSubjectDnRfc2253, NullCertReturnsEmpty) { EXPECT_EQ("", socket_helpers::format_subject_dn_rfc2253(nullptr)); }

TEST(FormatSubjectDnRfc2253, SingleCnRoundTrips) {
  X509* cert = make_test_cert({{NID_commonName, "icinga-master"}});
  ASSERT_NE(nullptr, cert);
  const std::string dn = socket_helpers::format_subject_dn_rfc2253(cert);
  X509_free(cert);
  EXPECT_EQ("CN=icinga-master", dn);
}

TEST(FormatSubjectDnRfc2253, MultiAttributeSubjectInOrder) {
  // RFC 2253 prints in REVERSE order of how the attributes were added
  // (most-specific first). OpenSSL appends in the order given, then
  // X509_NAME_print_ex with XN_FLAG_RFC2253 emits them right-to-left:
  // the entry added LAST appears FIRST in the output. We pin this so
  // operators (who copy DNs from the log into policy files) get a
  // predictable shape.
  X509* cert = make_test_cert({
      {NID_countryName, "US"},
      {NID_organizationName, "Acme"},
      {NID_commonName, "icinga-master"},
  });
  ASSERT_NE(nullptr, cert);
  const std::string dn = socket_helpers::format_subject_dn_rfc2253(cert);
  X509_free(cert);
  EXPECT_EQ("CN=icinga-master,O=Acme,C=US", dn);
}

TEST(FormatSubjectDnRfc2253, ValueWithCommaIsEscaped) {
  // A comma in a CN value MUST be backslash-escaped, otherwise the
  // resulting DN string would be ambiguous (the comma is also the
  // attribute separator). If escaping ever regressed, two distinct
  // certs could format to the same DN string and policies could
  // collide.
  X509* cert = make_test_cert({{NID_commonName, "Smith, John"}});
  ASSERT_NE(nullptr, cert);
  const std::string dn = socket_helpers::format_subject_dn_rfc2253(cert);
  X509_free(cert);
  EXPECT_EQ("CN=Smith\\, John", dn);
}

TEST(FormatSubjectDnRfc2253, ValueWithPlusIsEscaped) {
  // `+` is the multi-valued-RDN separator in RFC 2253 and must be
  // escaped in a value.
  X509* cert = make_test_cert({{NID_commonName, "a+b"}});
  ASSERT_NE(nullptr, cert);
  const std::string dn = socket_helpers::format_subject_dn_rfc2253(cert);
  X509_free(cert);
  EXPECT_EQ("CN=a\\+b", dn);
}

TEST(FormatSubjectDnRfc2253, LeadingHashIsEscaped) {
  // RFC 2253: a leading `#` in a value indicates a hex-encoded BER
  // value, so a literal leading `#` must be escaped to disambiguate.
  X509* cert = make_test_cert({{NID_commonName, "#hashtag"}});
  ASSERT_NE(nullptr, cert);
  const std::string dn = socket_helpers::format_subject_dn_rfc2253(cert);
  X509_free(cert);
  EXPECT_EQ("CN=\\#hashtag", dn);
}

TEST(FormatSubjectDnRfc2253, Utf8ValuePreserved) {
  // We tell OpenSSL the value is MBSTRING_UTF8. RFC 2253 keeps UTF-8
  // bytes intact (no transliteration). Use a fixed byte sequence so
  // the test does not depend on the source file encoding: "Café" =
  // 'C' 'a' 'f' 0xC3 0xA9.
  const std::string cn = std::string("Caf\xc3\xa9");
  X509* cert = make_test_cert({{NID_commonName, cn}});
  ASSERT_NE(nullptr, cert);
  const std::string dn = socket_helpers::format_subject_dn_rfc2253(cert);
  X509_free(cert);
  EXPECT_EQ("CN=" + cn, dn);
}

TEST(FormatSubjectDnRfc2253, EmptySubjectIsEmpty) {
  // X509 with no Subject entries. The output is the empty DN.
  X509* cert = make_test_cert({});
  ASSERT_NE(nullptr, cert);
  const std::string dn = socket_helpers::format_subject_dn_rfc2253(cert);
  X509_free(cert);
  EXPECT_EQ("", dn);
}

TEST(FormatSubjectDnRfc2253, OrganizationalUnitIsEmittedAsOu) {
  // Sanity-check the attribute shortname mapping for an attribute
  // operators routinely use in monitoring deployments. If OpenSSL ever
  // changes the shortname this test catches it.
  X509* cert = make_test_cert({
      {NID_organizationalUnitName, "monitoring"},
      {NID_commonName, "agent-01"},
  });
  ASSERT_NE(nullptr, cert);
  const std::string dn = socket_helpers::format_subject_dn_rfc2253(cert);
  X509_free(cert);
  EXPECT_EQ("CN=agent-01,OU=monitoring", dn);
}

// =============================================================================
// extract_peer_subject_cn / format_subject_cn_only
// =============================================================================
//
// CN-only extraction is what NRPEServer actually uses today (the DN path
// is implemented but unused because INI key syntax can't carry `=`).
// These tests cover the formatter side; the SSL extraction path itself
// just delegates after retrieving the X509 from the session, same shape
// as the DN tests.

TEST(ExtractPeerSubjectCn, NullSslReturnsEmpty) { EXPECT_EQ("", socket_helpers::extract_peer_subject_cn(nullptr)); }

TEST(FormatSubjectCnOnly, NullCertReturnsEmpty) { EXPECT_EQ("", socket_helpers::format_subject_cn_only(nullptr)); }

TEST(FormatSubjectCnOnly, SingleCnReturnsCnValue) {
  // Smoke test: a cert with just a CN should produce just the value
  // (no "CN=" prefix, no trailing components).
  X509* cert = make_test_cert({{NID_commonName, "icinga-master"}});
  ASSERT_NE(nullptr, cert);
  const std::string cn = socket_helpers::format_subject_cn_only(cert);
  X509_free(cert);
  EXPECT_EQ("icinga-master", cn);
}

TEST(FormatSubjectCnOnly, MultiAttributeSubjectReturnsCnOnly) {
  // Multi-attribute subject: only the CN value should come back.
  // Operators write `NRPEServer:icinga-master` in policy, not
  // `NRPEServer:icinga-master,O=Acme`.
  X509* cert = make_test_cert({
      {NID_countryName, "US"},
      {NID_organizationName, "Acme"},
      {NID_commonName, "icinga-master"},
  });
  ASSERT_NE(nullptr, cert);
  const std::string cn = socket_helpers::format_subject_cn_only(cert);
  X509_free(cert);
  EXPECT_EQ("icinga-master", cn);
}

TEST(FormatSubjectCnOnly, NoCnReturnsEmpty) {
  // A cert with no CN entry should produce empty - and NRPEServer's
  // gating logic (use_principal = !empty()) then falls back to the
  // bare `NRPEServer` subject, which is the safe default.
  X509* cert = make_test_cert({
      {NID_organizationName, "Acme"},
      {NID_countryName, "US"},
  });
  ASSERT_NE(nullptr, cert);
  const std::string cn = socket_helpers::format_subject_cn_only(cert);
  X509_free(cert);
  EXPECT_EQ("", cn);
}

TEST(FormatSubjectCnOnly, MultipleCnsReturnsTheLastOne) {
  // Pins the "use the most-specific CN when several are present"
  // policy. The X509_NAME_add_entry_by_NID order matters here:
  // we append two CNs and expect the second one back. Reordering
  // this expectation requires changing format_subject_cn_only's
  // documented behaviour - it's a deliberate convention, not an
  // accident.
  X509* cert = make_test_cert({
      {NID_commonName, "outer"},
      {NID_commonName, "inner"},
  });
  ASSERT_NE(nullptr, cert);
  const std::string cn = socket_helpers::format_subject_cn_only(cert);
  X509_free(cert);
  EXPECT_EQ("inner", cn);
}

TEST(FormatSubjectCnOnly, Utf8CnPreserved) {
  // Same UTF-8-safe guarantee as the DN formatter: the byte sequence
  // round-trips unchanged. Fixed byte sequence so the test does not
  // depend on the source file encoding.
  const std::string cn_in = std::string("Caf\xc3\xa9");
  X509* cert = make_test_cert({{NID_commonName, cn_in}});
  ASSERT_NE(nullptr, cert);
  const std::string cn_out = socket_helpers::format_subject_cn_only(cert);
  X509_free(cert);
  EXPECT_EQ(cn_in, cn_out);
}

TEST(FormatSubjectCnOnly, CnWithSpaceAndPunctuationPreservedVerbatim) {
  // Unlike the DN formatter, CN-only does NOT escape RFC 2253 specials:
  // we hand the raw UTF-8 value back. Operators who put a literal
  // comma or `=` in a CN end up with that character in the policy key,
  // which is fine for the policy matcher but worth pinning so a future
  // "let's helpfully sanitise this" refactor gets caught.
  X509* cert = make_test_cert({{NID_commonName, "Smith, John"}});
  ASSERT_NE(nullptr, cert);
  const std::string cn = socket_helpers::format_subject_cn_only(cert);
  X509_free(cert);
  EXPECT_EQ("Smith, John", cn);
}

#endif  // USE_SSL

// =============================================================================
// write_certs — generated private keys must not be readable by anyone else
//
// write_certs used a plain fopen(cert, "wb"), so the file landed at
// 0666 & ~umask - 0644 under a normal systemd unit - holding an *unencrypted*
// PKCS#8 private key. A default NRPE server start generates that file when it
// is missing, so every default install published its TLS key to every local
// account. The CA branch was worse: it wrote the CA *private key* into the
// very ca.pem operators are told to hand out to clients.
// =============================================================================

TEST(WriteCerts, CaKeyPathSitsBesideTheCertificate) {
  // Assert the naming rule - same directory, "-key" appended to the stem,
  // extension kept - rather than a separator convention. ca_key_path() joins
  // with boost::filesystem::operator/, which uses '\\' on Windows, so
  // comparing against a hardcoded '/'-separated string fails there.
  const auto key_beside = [](const std::string& certificate) {
    const boost::filesystem::path key(socket_helpers::ca_key_path(certificate));
    EXPECT_EQ(key.parent_path(), boost::filesystem::path(certificate).parent_path());
    return key.filename().string();
  };
  EXPECT_EQ(key_beside("/etc/nscp/security/ca.pem"), "ca-key.pem");
  EXPECT_EQ(key_beside("ca.pem"), "ca-key.pem");
  EXPECT_EQ(key_beside("/tmp/my-ca.crt"), "my-ca-key.crt");
}

namespace {
class WriteCertsFixture : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-certs-%%%%-%%%%");
    boost::filesystem::create_directories(dir_);
  }
  void TearDown() override {
    boost::system::error_code ignored;
    boost::filesystem::remove_all(dir_, ignored);
  }
  std::string path_of(const std::string& name) const { return (dir_ / name).string(); }
  static std::string read_file(const std::string& path) {
    std::ifstream in(path.c_str(), std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  }
  boost::filesystem::path dir_;
};
}  // namespace

TEST_F(WriteCertsFixture, CertificateFileHoldsKeyAndCertificate) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));

  const std::string content = read_file(cert);
  EXPECT_NE(content.find("PRIVATE KEY"), std::string::npos);
  EXPECT_NE(content.find("BEGIN CERTIFICATE"), std::string::npos);
}

TEST_F(WriteCertsFixture, CaCertificateDoesNotCarryThePrivateKey) {
  const std::string ca = path_of("ca.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(ca, true));

  const std::string ca_content = read_file(ca);
  EXPECT_NE(ca_content.find("BEGIN CERTIFICATE"), std::string::npos);
  EXPECT_EQ(ca_content.find("PRIVATE KEY"), std::string::npos) << "the file operators hand to clients must not contain the CA key";

  const std::string key = socket_helpers::ca_key_path(ca);
  ASSERT_TRUE(boost::filesystem::is_regular_file(key));
  EXPECT_NE(read_file(key).find("PRIVATE KEY"), std::string::npos);
}

// A write that fails part-way must not leave a truncated file behind:
// validate_certificate only generates when the path is not a regular file, so
// a zero-byte certificate.pem would never be repaired.
TEST_F(WriteCertsFixture, AFailedWriteLeavesThePreviousCertificateIntact) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  const std::string original = read_file(cert);
  ASSERT_FALSE(original.empty());

  // Park a non-empty directory where the temporary has to be created: it
  // cannot be removed and cannot be opened as a file, so the write fails
  // before it ever reaches `cert`. (An *empty* directory would not do -
  // boost::filesystem::remove deletes those.)
  const boost::filesystem::path blocker = boost::filesystem::path(cert).parent_path() / "certificate.pem.new";
  boost::filesystem::create_directories(blocker);
  {
    std::ofstream keep((blocker / "keep").string().c_str());
    keep << "x";
  }

  EXPECT_THROW(socket_helpers::write_certs(cert, false), socket_helpers::socket_exception);
  EXPECT_EQ(read_file(cert), original) << "a failed regeneration must not clobber the working certificate";

  boost::system::error_code ignored;
  boost::filesystem::remove_all(blocker, ignored);
}

TEST_F(WriteCertsFixture, NoTemporaryFileIsLeftBehind) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  EXPECT_FALSE(boost::filesystem::exists(cert + ".new"));
}

TEST_F(WriteCertsFixture, OverwritingAnExistingFileStillNarrowsIt) {
  const std::string cert = path_of("certificate.pem");
  {
    std::ofstream out(cert.c_str());
    out << "stale";
  }
#ifndef WIN32
  ASSERT_EQ(::chmod(cert.c_str(), 0666), 0);
#endif
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));

  // `nscp nrpe install --force` regenerates over a file that is already
  // there, so the move into place has to replace it rather than fail: leaving
  // the old key would keep the listener on exactly the key we set out to
  // replace, and silently.
  const std::string content = read_file(cert);
  EXPECT_EQ(content.find("stale"), std::string::npos) << "the previous file must be replaced, not left in place";
  EXPECT_NE(content.find("PRIVATE KEY"), std::string::npos);
  EXPECT_FALSE(boost::filesystem::exists(cert + ".new"));
#ifndef WIN32
  struct stat st = {};
  ASSERT_EQ(::stat(cert.c_str(), &st), 0);
  EXPECT_EQ(st.st_mode & 0777, 0600) << "an existing certificate file keeps its old mode through O_CREAT";
#endif
}

#ifndef WIN32
TEST_F(WriteCertsFixture, PrivateKeyFilesAreOwnerOnly) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  struct stat st = {};
  ASSERT_EQ(::stat(cert.c_str(), &st), 0);
  EXPECT_EQ(st.st_mode & 0777, 0600);

  const std::string ca = path_of("ca.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(ca, true));
  ASSERT_EQ(::stat(socket_helpers::ca_key_path(ca).c_str(), &st), 0);
  EXPECT_EQ(st.st_mode & 0777, 0600);
}

TEST_F(WriteCertsFixture, WritePrivateFileIsOwnerOnlyAndWritePublicFileIsNot) {
  const std::string key = path_of("agent.key");
  const std::string crt = path_of("agent.crt");
  ASSERT_NO_THROW(socket_helpers::write_private_file(key, "secret"));
  ASSERT_NO_THROW(socket_helpers::write_public_file(crt, "public"));
  EXPECT_EQ(read_file(key), "secret");
  EXPECT_EQ(read_file(crt), "public");
  EXPECT_FALSE(boost::filesystem::exists(key + ".new"));
  struct stat st = {};
  ASSERT_EQ(::stat(key.c_str(), &st), 0);
  EXPECT_EQ(st.st_mode & 0777, 0600);
}
#endif

#include <openssl/pem.h>

// generate_self_signed() is write_certs() without the files: the IcingaAgent
// module stores the key and the certificate apart, under names Icinga uses,
// and needs its endpoint name as the CN.
TEST(GenerateSelfSigned, CarriesTheRequestedCommonNameAndAMatchingKey) {
  const socket_helpers::generated_certificate generated = socket_helpers::generate_self_signed("agent-under-test", 2048, 30, false);
  ASSERT_NE(generated.key_pem.find("PRIVATE KEY"), std::string::npos);

  BIO* cert_bio = BIO_new_mem_buf(generated.cert_pem.data(), static_cast<int>(generated.cert_pem.size()));
  X509* cert = PEM_read_bio_X509(cert_bio, nullptr, nullptr, nullptr);
  BIO_free(cert_bio);
  ASSERT_NE(cert, nullptr);
  BIO* key_bio = BIO_new_mem_buf(generated.key_pem.data(), static_cast<int>(generated.key_pem.size()));
  EVP_PKEY* key = PEM_read_bio_PrivateKey(key_bio, nullptr, nullptr, nullptr);
  BIO_free(key_bio);
  ASSERT_NE(key, nullptr);

  EXPECT_EQ(socket_helpers::format_subject_cn_only(cert), "agent-under-test");
  EXPECT_EQ(X509_check_private_key(cert, key), 1);
  EXPECT_EQ(EVP_PKEY_get_bits(key), 2048);
  EXPECT_EQ(X509_get_extension_flags(cert) & EXFLAG_CA, 0u) << "ca=false must not produce a CA certificate";

  EVP_PKEY_free(key);
  X509_free(cert);
}

// =============================================================================
// Certificate validity and renewal (#1645)
//
// The generated certificate used to be valid for a year, and nothing renewed
// it: clients that verify it refused it a year after the install. It is now
// valid for ten years, the listeners warn in their start-up log as expiry
// nears, and `nscp nrpe make-cert --renew-within` replaces a certificate
// NSClient++ generated - and only such a certificate.
// =============================================================================

namespace {
long expiry_days_of(const std::string& path) {
  std::string error;
  const boost::optional<socket_helpers::peer_certificate> details = socket_helpers::certificate_file_details(path, error);
  EXPECT_TRUE(details) << error;
  if (!details || !details.value().expiry_days) return -100000;
  return details.value().expiry_days.value();
}
// A certificate valid for `days` from now (negative: already expired), written
// the way write_certs() writes the agent's own: key and certificate in one file.
void write_dated_certificate(const std::string& path, const std::string& common_name, const int days) {
  const socket_helpers::generated_certificate generated = socket_helpers::generate_self_signed(common_name, 2048, days, false);
  socket_helpers::write_private_file(path, generated.key_pem + generated.cert_pem);
}
}  // namespace

TEST_F(WriteCertsFixture, TheDefaultValidityIsTenYears) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  // Whole days, floored: a certificate written a moment ago reads the full
  // period, or one short once the clock has ticked past its second.
  EXPECT_NEAR(expiry_days_of(cert), socket_helpers::default_certificate_days, 1);

  const std::string ca = path_of("ca.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(ca, true));
  EXPECT_NEAR(expiry_days_of(ca), socket_helpers::default_certificate_days, 1) << "a CA that expires takes every certificate it issued with it";
}

TEST_F(WriteCertsFixture, TheValidityCanBeChosen) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false, 90));
  EXPECT_NEAR(expiry_days_of(cert), 90, 1);
}

TEST_F(WriteCertsFixture, AValidityOutsideTheRangeIsRefusedAndWritesNothing) {
  const std::string cert = path_of("certificate.pem");
  EXPECT_THROW(socket_helpers::write_certs(cert, false, 0), socket_helpers::socket_exception);
  EXPECT_THROW(socket_helpers::write_certs(cert, false, 36501), socket_helpers::socket_exception);
  EXPECT_FALSE(boost::filesystem::exists(cert));
}

TEST_F(WriteCertsFixture, AGeneratedCertificateIsRecognisedAsOneAndACaIsMarked) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  std::string error;
  const boost::optional<socket_helpers::peer_certificate> details = socket_helpers::certificate_file_details(cert, error);
  ASSERT_TRUE(details) << error;
  EXPECT_TRUE(socket_helpers::is_generated_certificate(details.value())) << details.value().subject;
  EXPECT_FALSE(details.value().is_ca);

  const std::string ca = path_of("ca.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(ca, true));
  const boost::optional<socket_helpers::peer_certificate> ca_details = socket_helpers::certificate_file_details(ca, error);
  ASSERT_TRUE(ca_details) << error;
  EXPECT_TRUE(ca_details.value().is_ca);
}

TEST_F(WriteCertsFixture, ACertificateWithAnotherNameIsNotOneNSClientGenerated) {
  const std::string cert = path_of("operator.pem");
  write_dated_certificate(cert, "agent.example.com", 365);
  std::string error;
  const boost::optional<socket_helpers::peer_certificate> details = socket_helpers::certificate_file_details(cert, error);
  ASSERT_TRUE(details) << error;
  EXPECT_FALSE(socket_helpers::is_generated_certificate(details.value()));
}

TEST_F(WriteCertsFixture, CertificateFileDetailsReportsWhatItCouldNotRead) {
  std::string error;
  EXPECT_FALSE(socket_helpers::certificate_file_details(path_of("absent.pem"), error));
  EXPECT_NE(error.find("absent.pem"), std::string::npos) << error;

  const std::string junk = path_of("junk.pem");
  socket_helpers::write_public_file(junk, "not a certificate");
  error.clear();
  EXPECT_FALSE(socket_helpers::certificate_file_details(junk, error));
  EXPECT_NE(error.find("no PEM certificate"), std::string::npos) << error;
}

TEST_F(WriteCertsFixture, NoExpiryWarningForACertificateWithTimeLeft) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  std::list<std::string> list;
  socket_helpers::check_certificate_expiry(cert, list);
  EXPECT_TRUE(list.empty()) << list.front();
}

TEST_F(WriteCertsFixture, NoExpiryWarningForAMissingOrUnreadableFile) {
  std::list<std::string> list;
  socket_helpers::check_certificate_expiry(path_of("absent.pem"), list);
  socket_helpers::check_certificate_expiry("", list);
  const std::string junk = path_of("junk.pem");
  socket_helpers::write_public_file(junk, "not a certificate");
  socket_helpers::check_certificate_expiry(junk, list);
  EXPECT_TRUE(list.empty()) << "validate_certificate() reports a missing file; this is only about dates";
}

TEST_F(WriteCertsFixture, AGeneratedCertificateNearExpiryWarnsWithTheRenewCommand) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false, 10));
  std::list<std::string> list;
  socket_helpers::check_certificate_expiry(cert, list);
  ASSERT_EQ(list.size(), 1u);
  const std::string& warning = list.front();
  EXPECT_EQ(warning.rfind("WARNING: The certificate " + cert + " expires in ", 0), 0u) << warning;
  EXPECT_TRUE(warning.find(" expires in 9 days,") != std::string::npos || warning.find(" expires in 10 days,") != std::string::npos) << warning;
  EXPECT_NE(warning.find("nscp nrpe make-cert --certificate \"" + cert + "\" --renew-within 30"), std::string::npos) << warning;
  EXPECT_NE(warning.find("peer-cert"), std::string::npos) << warning;
}

TEST_F(WriteCertsFixture, AnExpiredCertificateSaysSo) {
  const std::string cert = path_of("certificate.pem");
  write_dated_certificate(cert, socket_helpers::generated_certificate_common_name, -3);
  std::list<std::string> list;
  socket_helpers::check_certificate_expiry(cert, list);
  ASSERT_EQ(list.size(), 1u);
  EXPECT_NE(list.front().find(" expired "), std::string::npos) << list.front();
  EXPECT_NE(list.front().find(" days ago"), std::string::npos) << list.front();
}

TEST_F(WriteCertsFixture, AnOperatorCertificateNearExpiryIsNotOfferedTheRenewCommand) {
  const std::string cert = path_of("operator.pem");
  write_dated_certificate(cert, "agent.example.com", 5);
  std::list<std::string> list;
  socket_helpers::check_certificate_expiry(cert, list);
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list.front().find("make-cert"), std::string::npos) << "renewing would replace the operator's certificate with a self-signed one";
  EXPECT_NE(list.front().find("from its issuer"), std::string::npos) << list.front();
}

TEST_F(WriteCertsFixture, TheWarningWindowIsTheCallers) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false, 60));
  std::list<std::string> list;
  socket_helpers::check_certificate_expiry(cert, list);
  EXPECT_TRUE(list.empty());
  socket_helpers::check_certificate_expiry(cert, list, 90);
  EXPECT_EQ(list.size(), 1u);
}

TEST(ConnectionInfoValidateExpiry, NothingWhenSslIsOff) {
  socket_helpers::connection_info info;
  info.ssl.enabled = false;
  info.ssl.certificate = "/no/such/certificate.pem";
  EXPECT_TRUE(info.validate_expiry().empty());
}

// =============================================================================
// adopt_file_owner - a generated private key must end up readable by the
// service account
//
// `nscp web install` / `nscp nrpe install` run under sudo on a packaged Linux
// host while the service runs as `nsclient`. The generated certificate.pem is
// root's, mode 0600, so the service could not load it: the install reported
// success and the WEB server never came up. The handoff copies the owner of
// ${data-path}, the directory packaging chowns to the service account.
//
// Only root can chown, so the cases that change an owner run only when the
// test binary is root (the package CI is); everywhere else they pin the no-op
// contract instead of skipping.
// =============================================================================

#ifndef WIN32
namespace {
// An unprivileged account to hand files to, when we are root and one exists.
bool unprivileged_account(uid_t& uid, gid_t& gid) {
  if (::geteuid() != 0) return false;
  for (const char* name : {"nobody", "nogroup", "daemon"}) {
    const struct passwd* pw = ::getpwnam(name);
    if (pw != nullptr && pw->pw_uid != 0) {
      uid = pw->pw_uid;
      gid = pw->pw_gid;
      return true;
    }
  }
  return false;
}
uid_t owner_of(const std::string& path) {
  struct stat st = {};
  return ::stat(path.c_str(), &st) == 0 ? st.st_uid : static_cast<uid_t>(-1);
}
}  // namespace

TEST_F(WriteCertsFixture, AdoptFileOwnerIsANoOpWithoutAReference) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  const uid_t before = owner_of(cert);

  std::string error;
  EXPECT_EQ(socket_helpers::adopt_file_owner(cert, "", error), socket_helpers::owner_handoff::not_needed);
  EXPECT_EQ(socket_helpers::adopt_file_owner(cert, path_of("no-such-state-dir"), error), socket_helpers::owner_handoff::not_needed);
  EXPECT_TRUE(error.empty()) << error;
  EXPECT_EQ(owner_of(cert), before);
}

// The reference belongs to whoever runs the test: as root that is "root owns
// the reference too, nothing to hand over", as anybody else "only root can
// give a file away". Either way the file is left alone.
TEST_F(WriteCertsFixture, AdoptFileOwnerLeavesAFileAloneWhenTheReferenceIsOurs) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  const uid_t before = owner_of(cert);

  std::string error;
  EXPECT_EQ(socket_helpers::adopt_file_owner(cert, dir_.string(), error), socket_helpers::owner_handoff::not_needed);
  EXPECT_TRUE(error.empty()) << error;
  EXPECT_EQ(owner_of(cert), before);
}

// is_private_to_caller - what make-cert uses to tell a key an earlier root run
// left unreadable from a certificate the operator installed readable.
TEST_F(WriteCertsFixture, IsPrivateToCallerRecognisesAGeneratedKeyOnly) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  EXPECT_TRUE(socket_helpers::is_private_to_caller(cert));

  // Readable by others: installed that way on purpose, not ours to give away.
  ASSERT_EQ(::chmod(cert.c_str(), 0644), 0);
  EXPECT_FALSE(socket_helpers::is_private_to_caller(cert));
  ASSERT_EQ(::chmod(cert.c_str(), 0640), 0);
  EXPECT_FALSE(socket_helpers::is_private_to_caller(cert));

  // Not a regular file, a link to one, or nothing at all.
  ASSERT_EQ(::chmod(cert.c_str(), 0600), 0);
  const std::string link = path_of("link.pem");
  ASSERT_EQ(::symlink(cert.c_str(), link.c_str()), 0);
  EXPECT_FALSE(socket_helpers::is_private_to_caller(link));
  EXPECT_FALSE(socket_helpers::is_private_to_caller(dir_.string()));
  EXPECT_FALSE(socket_helpers::is_private_to_caller(path_of("no-such-file.pem")));
}

TEST_F(WriteCertsFixture, AdoptFileOwnerHandsAGeneratedFileToTheReferenceOwner) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  const std::string reference = path_of("state");
  boost::filesystem::create_directories(reference);

  uid_t uid = 0;
  gid_t gid = 0;
  std::string error;
  if (!unprivileged_account(uid, gid)) {
    // Not root: the contract is that nothing changes.
    EXPECT_EQ(socket_helpers::adopt_file_owner(cert, reference, error), socket_helpers::owner_handoff::not_needed);
    EXPECT_EQ(owner_of(cert), ::geteuid());
    return;
  }
  ASSERT_EQ(::chown(reference.c_str(), uid, gid), 0);

  EXPECT_EQ(socket_helpers::adopt_file_owner(cert, reference, error), socket_helpers::owner_handoff::handed_over) << error;
  EXPECT_EQ(owner_of(cert), uid);
  // The mode is untouched: still readable by the new owner alone.
  struct stat st = {};
  ASSERT_EQ(::stat(cert.c_str(), &st), 0);
  EXPECT_EQ(st.st_mode & 0777, 0600);

  // A second run has nothing left to do.
  EXPECT_EQ(socket_helpers::adopt_file_owner(cert, reference, error), socket_helpers::owner_handoff::not_needed);
}

// service_access_warning - what is said when the handoff cannot be done.
TEST_F(WriteCertsFixture, NoWarningWhenWhoTheServiceIsCannotBeTold) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  // Ours to use, whether we are root (nobody owns the folder but root) or not
  // (the folder is ours, and so is the file).
  EXPECT_EQ(socket_helpers::service_access_warning({cert}, path_of("no-such-state-dir")), "");
  EXPECT_EQ(socket_helpers::service_access_warning({cert}, dir_.string(), true), "");
  EXPECT_EQ(socket_helpers::service_access_warning({path_of("no-such-file.pem")}, dir_.string()), "");
}

TEST_F(WriteCertsFixture, AFileTheServiceCannotReadIsWarnedAboutWithTheCommand) {
  uid_t uid = 0;
  gid_t gid = 0;
  if (!unprivileged_account(uid, gid)) GTEST_SKIP() << "needs a file and a state directory of different accounts, so root";
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  const std::string state = path_of("state");
  boost::filesystem::create_directories(state);
  ASSERT_EQ(::chown(state.c_str(), uid, gid), 0);

  EXPECT_EQ(socket_helpers::service_access_warning({cert}, state),
            "The service runs as the owner of " + state + ", which cannot use " + cert + ". Fix it with: chown --reference=" + state + " " + cert);
  // Readable is enough for a certificate, and not for what is written to.
  ASSERT_EQ(::chmod(cert.c_str(), 0644), 0);
  EXPECT_EQ(socket_helpers::service_access_warning({cert}, state), "");
  EXPECT_NE(socket_helpers::service_access_warning({cert}, state, true), "");
  // Fixed is fixed.
  std::string error;
  ASSERT_EQ(socket_helpers::adopt_file_owner(cert, state, error), socket_helpers::owner_handoff::handed_over) << error;
  EXPECT_EQ(socket_helpers::service_access_warning({cert}, state, true), "");
}

// No state directory to go by, but the folder the file was put in is
// somebody's, and that somebody is not who wrote the file.
TEST_F(WriteCertsFixture, TheOwnerOfTheFoldersFileCountsWhenThereIsNoStateDirectory) {
  uid_t uid = 0;
  gid_t gid = 0;
  if (!unprivileged_account(uid, gid)) GTEST_SKIP() << "needs a file and a folder of different accounts, so root";
  const std::string folder = path_of("security");
  boost::filesystem::create_directories(folder);
  const std::string cert = (boost::filesystem::path(folder) / "certificate.pem").string();
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  ASSERT_EQ(::chown(folder.c_str(), uid, gid), 0);

  const std::string expected = folder + " belongs to another account, which cannot use " + cert + ". Fix it with: chown --reference=" + folder + " " + cert;
  EXPECT_EQ(socket_helpers::service_access_warning({cert}, path_of("no-such-state-dir")), expected);
  // Root's own state directory names nobody either.
  EXPECT_EQ(socket_helpers::service_access_warning({cert}, "/"), expected);
}

// Root chowning by path is the classic escalation: the service account plants
// `certificate.pem -> /etc/shadow` in a directory it can write to. The handoff
// opens O_NOFOLLOW and refuses anything that is not the plain file we wrote.
TEST_F(WriteCertsFixture, AdoptFileOwnerRefusesASymbolicLink) {
  uid_t uid = 0;
  gid_t gid = 0;
  if (!unprivileged_account(uid, gid)) return;  // only root reaches the check
  const std::string target = path_of("target.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(target, false));
  const std::string link = path_of("certificate.pem");
  boost::filesystem::create_symlink(target, link);
  const std::string reference = path_of("state");
  boost::filesystem::create_directories(reference);
  ASSERT_EQ(::chown(reference.c_str(), uid, gid), 0);

  std::string error;
  EXPECT_EQ(socket_helpers::adopt_file_owner(link, reference, error), socket_helpers::owner_handoff::failed);
  EXPECT_FALSE(error.empty());
  EXPECT_EQ(owner_of(target), 0u) << "the link target must keep its owner";
}

// validate_certificate with a reference is what the install commands call:
// it generates and hands over in one go, and says what it did.
TEST_F(WriteCertsFixture, ValidateCertificateHandsAGeneratedCertificateOver) {
  const std::string cert = path_of("certificate.pem");
  const std::string reference = path_of("state");
  boost::filesystem::create_directories(reference);
  uid_t uid = 0;
  gid_t gid = 0;
  const bool root = unprivileged_account(uid, gid);
  if (root) ASSERT_EQ(::chown(reference.c_str(), uid, gid), 0);

  std::list<std::string> messages;
  socket_helpers::validate_certificate(cert, messages, reference);

  ASSERT_TRUE(boost::filesystem::is_regular_file(cert));
  const std::string joined = boost::algorithm::join(messages, "\n");
  EXPECT_NE(joined.find("generating a default certificate"), std::string::npos) << joined;
  EXPECT_EQ(joined.find("WARNING"), std::string::npos) << joined;
  if (root) {
    EXPECT_EQ(owner_of(cert), uid);
    EXPECT_NE(joined.find("handed to the service account"), std::string::npos) << joined;
  } else {
    EXPECT_EQ(owner_of(cert), ::geteuid());
    EXPECT_EQ(joined.find("handed to"), std::string::npos) << joined;
  }
}

// A folder the validator creates must be one the service can walk into.
// create_directories() honours the umask, so under `sudo` with `umask 0077`
// it came out 0700 root-owned - and the handed-over certificate inside was as
// unreachable as before the handoff.
TEST_F(WriteCertsFixture, ValidateCertificateCreatesATraversableFolderWhateverTheUmask) {
  const std::string folder = path_of("deep/security");
  const std::string cert = folder + "/certificate.pem";
  const std::string reference = path_of("state");
  boost::filesystem::create_directories(reference);
  uid_t uid = 0;
  gid_t gid = 0;
  const bool root = unprivileged_account(uid, gid);
  if (root) ASSERT_EQ(::chown(reference.c_str(), uid, gid), 0);

  const mode_t previous = ::umask(0077);
  std::list<std::string> messages;
  socket_helpers::validate_certificate(cert, messages, reference);
  ::umask(previous);

  ASSERT_TRUE(boost::filesystem::is_regular_file(cert));
  const std::string joined = boost::algorithm::join(messages, "\n");
  EXPECT_NE(joined.find("Creating certificate folder"), std::string::npos) << joined;
  EXPECT_EQ(joined.find("WARNING"), std::string::npos) << joined;
  for (const std::string& dir : {path_of("deep"), folder}) {
    struct stat st = {};
    ASSERT_EQ(::stat(dir.c_str(), &st), 0) << dir;
    EXPECT_EQ(st.st_mode & 0777, 0755u) << dir;
    EXPECT_EQ(st.st_uid, root ? uid : ::geteuid()) << dir;
  }
  // The pre-existing parent is not ours and keeps whatever it had.
  EXPECT_EQ(owner_of(dir_.string()), ::geteuid());
  struct stat st = {};
  ASSERT_EQ(::stat(cert.c_str(), &st), 0);
  EXPECT_EQ(st.st_mode & 0777, 0600u);
  EXPECT_EQ(st.st_uid, root ? uid : ::geteuid());
}

namespace {
// A TLS listener as the modules configure one: a certificate that is there,
// and the default CA path in the same folder, which is not.
socket_helpers::connection_info tls_listener(const std::string &certificate, const std::string &ca, const std::string &verify_mode) {
  socket_helpers::connection_info info;
  info.ssl.enabled = true;
  info.ssl.certificate = certificate;
  info.ssl.ca_path = ca;
  info.ssl.verify_mode = verify_mode;
  info.ssl.tls_version = "1.2+";
  return info;
}
bool mentions(const std::list<std::string> &messages, const std::string &text) {
  for (const std::string &m : messages)
    if (m.find(text) != std::string::npos) return true;
  return false;
}
}  // namespace

// The default `verify mode = none` checks nothing against the CA, so neither
// generating one nor its absence is worth a word: on a Linux package the
// service cannot write the folder and logged a warning at every start.
TEST_F(WriteCertsFixture, AListenerThatDoesNotVerifyThePeerNeedsNoCa) {
  const std::string cert = path_of("certificate.pem");
  const std::string ca = path_of("ca.pem");
  socket_helpers::write_certs(cert, false);
  for (const std::string &mode : {"", "none", "fail-if-no-cert", "client-once"}) {
    const auto info = tls_listener(cert, ca, mode);
    const std::list<std::string> messages = info.validate_ssl();
    EXPECT_TRUE(messages.empty()) << "verify mode '" << mode << "': " << boost::algorithm::join(messages, "; ");
    EXPECT_FALSE(boost::filesystem::exists(ca)) << "verify mode '" << mode << "' generated a CA nothing uses";

    boost::asio::ssl::context context(boost::asio::ssl::context::tls_server);
    std::list<std::string> errors;
    info.ssl.configure_ssl_context(context, errors);
    EXPECT_TRUE(errors.empty()) << "verify mode '" << mode << "': " << boost::algorithm::join(errors, "; ");
  }
}

TEST_F(WriteCertsFixture, AListenerThatVerifiesThePeerStillGetsItsCa) {
  const std::string cert = path_of("certificate.pem");
  const std::string ca = path_of("ca.pem");
  socket_helpers::write_certs(cert, false);
  const auto info = tls_listener(cert, ca, "peer-cert");
  EXPECT_TRUE(mentions(info.validate_ssl(), "CA not found: " + ca));
  EXPECT_TRUE(boost::filesystem::is_regular_file(ca));

  boost::asio::ssl::context context(boost::asio::ssl::context::tls_server);
  std::list<std::string> errors;
  info.ssl.configure_ssl_context(context, errors);
  EXPECT_TRUE(errors.empty()) << boost::algorithm::join(errors, "; ");
}

TEST_F(WriteCertsFixture, AMissingCaIsStillAnErrorWhereThePeerIsVerified) {
  const std::string cert = path_of("certificate.pem");
  socket_helpers::write_certs(cert, false);
  const auto info = tls_listener(cert, path_of("missing/ca.pem"), "peer");
  boost::asio::ssl::context context(boost::asio::ssl::context::tls_server);
  std::list<std::string> errors;
  info.ssl.configure_ssl_context(context, errors);
  EXPECT_TRUE(mentions(errors, "Failed to load CA " + path_of("missing/ca.pem")));
}

// A CA that is there is loaded whatever the verify mode, so a broken one is
// still reported rather than silently ignored.
TEST_F(WriteCertsFixture, ABrokenCaIsReportedEvenWithoutPeerVerification) {
  const std::string cert = path_of("certificate.pem");
  const std::string ca = path_of("ca.pem");
  socket_helpers::write_certs(cert, false);
  std::ofstream(ca.c_str()) << "not a certificate\n";
  const auto info = tls_listener(cert, ca, "none");
  boost::asio::ssl::context context(boost::asio::ssl::context::tls_server);
  std::list<std::string> errors;
  info.ssl.configure_ssl_context(context, errors);
  EXPECT_TRUE(mentions(errors, "Failed to load CA " + ca));
}

#ifndef WIN32
// "Not there" skips the CA; "could not look" does not. A CA in a folder this
// process cannot traverse is one that does not load, and that is reported.
TEST_F(WriteCertsFixture, AnUnreachableCaIsReportedEvenWithoutPeerVerification) {
  if (::geteuid() == 0) GTEST_SKIP() << "root traverses any folder";
  const std::string cert = path_of("certificate.pem");
  socket_helpers::write_certs(cert, false);
  const boost::filesystem::path locked = dir_ / "locked";
  boost::filesystem::create_directories(locked);
  const std::string ca = (locked / "ca.pem").string();
  std::ofstream(ca.c_str()) << "unreachable\n";
  ASSERT_EQ(::chmod(locked.string().c_str(), 0), 0);
  const auto info = tls_listener(cert, ca, "none");
  boost::asio::ssl::context context(boost::asio::ssl::context::tls_server);
  std::list<std::string> errors;
  info.ssl.configure_ssl_context(context, errors);
  ::chmod(locked.string().c_str(), 0700);
  EXPECT_TRUE(mentions(errors, "Failed to load CA " + ca)) << boost::algorithm::join(errors, "; ");
}
#endif

// A verify mode that does not parse gets the CA checked as before; the
// listener refuses the mode itself when it configures the context.
TEST_F(WriteCertsFixture, AnUnparsableVerifyModeStillChecksTheCa) {
  const std::string cert = path_of("certificate.pem");
  const std::string ca = path_of("ca.pem");
  socket_helpers::write_certs(cert, false);
  const auto info = tls_listener(cert, ca, "peer,typo");
  std::list<std::string> messages;
  ASSERT_NO_THROW(messages = info.validate_ssl());
  EXPECT_TRUE(mentions(messages, "CA not found: " + ca));
}

// A generated CA is handed over as its certificate only. Nothing in the server
// reads the CA private key - it mints client certificates that pass peer-cert
// verification, NRPE's only real authentication - so it stays root's, in a
// folder that stays root's, where the service can neither read nor replace it.
TEST_F(WriteCertsFixture, ValidateCertificateKeepsTheCaPrivateKeyFromTheService) {
  const std::string folder = path_of("pki");
  const std::string ca = folder + "/ca.pem";
  const std::string reference = path_of("state");
  boost::filesystem::create_directories(reference);
  uid_t uid = 0;
  gid_t gid = 0;
  const bool root = unprivileged_account(uid, gid);
  if (root) ASSERT_EQ(::chown(reference.c_str(), uid, gid), 0);

  std::list<std::string> messages;
  socket_helpers::validate_certificate(ca, messages, reference);

  ASSERT_TRUE(boost::filesystem::is_regular_file(ca));
  const std::string key = socket_helpers::ca_key_path(ca);
  ASSERT_TRUE(boost::filesystem::is_regular_file(key));
  const std::string joined = boost::algorithm::join(messages, "\n");
  EXPECT_EQ(joined.find("WARNING"), std::string::npos) << joined;
  EXPECT_EQ(joined.find("CA private key handed"), std::string::npos) << joined;
  EXPECT_EQ(owner_of(key), ::geteuid()) << "the CA private key must stay with whoever generated it";
  EXPECT_EQ(owner_of(folder), ::geteuid()) << "a folder created for a CA stays with whoever generated it";
  struct stat st = {};
  ASSERT_EQ(::stat(key.c_str(), &st), 0);
  EXPECT_EQ(st.st_mode & 0777, 0600u);
  if (root) {
    EXPECT_EQ(owner_of(ca), uid);
    EXPECT_NE(joined.find("CA certificate handed to the service account"), std::string::npos) << joined;
  } else {
    EXPECT_EQ(owner_of(ca), ::geteuid());
    EXPECT_EQ(joined.find("handed to"), std::string::npos) << joined;
  }
}

// With an operator-chosen name nothing is generated, so the folder that was
// created for it is not handed over either: the operator is about to put
// their own key there, and a service-owned folder is not where it belongs.
TEST_F(WriteCertsFixture, ValidateCertificateKeepsAFolderItCreatedForAnOperatorsCertificate) {
  const std::string folder = path_of("tls");
  const std::string reference = path_of("state");
  boost::filesystem::create_directories(reference);
  uid_t uid = 0;
  gid_t gid = 0;
  if (unprivileged_account(uid, gid)) ASSERT_EQ(::chown(reference.c_str(), uid, gid), 0);

  std::list<std::string> messages;
  socket_helpers::validate_certificate(folder + "/server.pem", messages, reference);

  ASSERT_TRUE(boost::filesystem::is_directory(folder));
  EXPECT_FALSE(boost::filesystem::exists(folder + "/server.pem"));
  EXPECT_EQ(owner_of(folder), ::geteuid());
  const std::string joined = boost::algorithm::join(messages, "\n");
  EXPECT_NE(joined.find("Certificate not found"), std::string::npos) << joined;
  EXPECT_EQ(joined.find("handed to"), std::string::npos) << joined;
}

// An existing certificate is never touched - it may be the operator's own,
// placed there with the ownership they chose.
TEST_F(WriteCertsFixture, ValidateCertificateDoesNotHandOverAnExistingCertificate) {
  const std::string cert = path_of("certificate.pem");
  ASSERT_NO_THROW(socket_helpers::write_certs(cert, false));
  const std::string reference = path_of("state");
  boost::filesystem::create_directories(reference);
  uid_t uid = 0;
  gid_t gid = 0;
  if (unprivileged_account(uid, gid)) ASSERT_EQ(::chown(reference.c_str(), uid, gid), 0);
  const uid_t before = owner_of(cert);

  std::list<std::string> messages;
  socket_helpers::validate_certificate(cert, messages, reference);

  EXPECT_TRUE(messages.empty()) << boost::algorithm::join(messages, "\n");
  EXPECT_EQ(owner_of(cert), before);
}

// A certificate folder that cannot be created is an ordinary outcome of
// `nscp web install` run from an unprivileged shell against a packaged layout
// (/usr/local/lib/nsclient). It is reported as a warning that says what to do;
// the filesystem_error used to escape into the command's catch-all, which
// printed it as "Invalid command line" followed by the whole option list.
// The parent is a regular file so the failure reproduces as root too (a
// chmod-based one would not: root ignores directory permissions).
TEST_F(WriteCertsFixture, ValidateCertificateReportsAFolderItCannotCreate) {
  const std::string blocker = path_of("blocker");
  {
    std::ofstream(blocker.c_str()) << "not a directory";
  }
  const std::string cert = blocker + "/security/certificate.pem";
  const std::string reference = path_of("state");
  boost::filesystem::create_directories(reference);

  std::list<std::string> messages;
  ASSERT_NO_THROW(socket_helpers::validate_certificate(cert, messages, reference));

  EXPECT_FALSE(boost::filesystem::exists(cert));
  const std::string joined = boost::algorithm::join(messages, "\n");
  EXPECT_NE(joined.find("WARNING: Could not create the certificate folder " + blocker + "/security"), std::string::npos) << joined;
  EXPECT_NE(joined.find("No certificate was generated"), std::string::npos) << joined;
  EXPECT_NE(joined.find("set the certificate path"), std::string::npos) << joined;
  // The validator also runs at module load, where there is no command to
  // re-run and no --certificate flag: the hint must read right there too.
  EXPECT_EQ(joined.find("--certificate"), std::string::npos) << joined;
  EXPECT_EQ(joined.find("re-run"), std::string::npos) << joined;
  // The folder was never made, so there is nothing to announce or to hand over.
  EXPECT_EQ(joined.find("Creating certificate folder"), std::string::npos) << joined;
  EXPECT_EQ(joined.find("generating a default certificate"), std::string::npos) << joined;
}

// A level created before a deeper one fails is removed again. Left behind, it
// would be a root-owned folder a later run finds "not ours" and never hands to
// the service account. A name longer than the filesystem allows fails the
// second level for root as well as for anyone else. It has to exceed NAME_MAX
// (255) without taking the whole path past PATH_MAX: macOS caps that at 1024,
// and a longer path fails the first probe instead of the second level.
TEST_F(WriteCertsFixture, ValidateCertificateRemovesTheLevelsItMadeWhenADeeperOneFails) {
  const std::string shallow = path_of("deep");
  const std::string cert = shallow + "/" + std::string(300, 'x') + "/certificate.pem";
  const std::string reference = path_of("state");
  boost::filesystem::create_directories(reference);

  std::list<std::string> messages;
  ASSERT_NO_THROW(socket_helpers::validate_certificate(cert, messages, reference));

  EXPECT_FALSE(boost::filesystem::exists(shallow)) << "the level made before the failure must be removed again";
  const std::string joined = boost::algorithm::join(messages, "\n");
  EXPECT_NE(joined.find("WARNING: Could not create the certificate folder"), std::string::npos) << joined;
  EXPECT_NE(joined.find("No certificate was generated"), std::string::npos) << joined;
  EXPECT_EQ(joined.find("Creating certificate folder"), std::string::npos) << joined;
}

// The common packaged case: `security/` exists (a root install made it) but
// the account running the command cannot write to it. The answer is the same
// guidance as for a folder that could not be created, not a bare "Failed to
// write". Root passes every mode bit, so the case only reproduces unprivileged.
TEST_F(WriteCertsFixture, ValidateCertificateReportsAnExistingFolderItCannotWriteTo) {
  if (::geteuid() == 0) GTEST_SKIP() << "root is not denied by directory permissions";
  const std::string folder = path_of("security");
  boost::filesystem::create_directories(folder);
  ASSERT_EQ(::chmod(folder.c_str(), S_IRUSR | S_IXUSR), 0);
  const std::string cert = folder + "/certificate.pem";

  std::list<std::string> messages;
  ASSERT_NO_THROW(socket_helpers::validate_certificate(cert, messages, path_of("state")));
  ::chmod(folder.c_str(), S_IRWXU);

  EXPECT_FALSE(boost::filesystem::exists(cert));
  const std::string joined = boost::algorithm::join(messages, "\n");
  EXPECT_NE(joined.find("WARNING: Cannot write to the certificate folder " + folder + ": Permission denied"), std::string::npos) << joined;
  EXPECT_NE(joined.find("No certificate was generated"), std::string::npos) << joined;
  EXPECT_EQ(joined.find("Failed to write"), std::string::npos) << joined;
}

// A certificate under a folder this process cannot even look into. The
// throwing is_regular_file() raised here with "boost::filesystem::status:
// Permission denied", past every message this function produces.
TEST_F(WriteCertsFixture, ValidateCertificateReportsAParentItCannotLookInto) {
  if (::geteuid() == 0) GTEST_SKIP() << "root is not denied by directory permissions";
  const std::string closed = path_of("closed");
  boost::filesystem::create_directories(closed);
  ASSERT_EQ(::chmod(closed.c_str(), 0), 0);
  const std::string cert = closed + "/security/certificate.pem";

  std::list<std::string> messages;
  ASSERT_NO_THROW(socket_helpers::validate_certificate(cert, messages, path_of("state")));
  ::chmod(closed.c_str(), S_IRWXU);

  const std::string joined = boost::algorithm::join(messages, "\n");
  EXPECT_NE(joined.find("WARNING: Could not check the certificate " + cert + ": Permission denied"), std::string::npos) << joined;
  EXPECT_NE(joined.find("No certificate was generated"), std::string::npos) << joined;
  // Write access on the folder would leave the lookup failing just the same:
  // what is missing is search (execute) access along the path.
  EXPECT_NE(joined.find("search (execute) access"), std::string::npos) << joined;
  EXPECT_EQ(joined.find("write access"), std::string::npos) << joined;
}

// An operator-named certificate that is absent from a folder this process
// cannot write is simply "not found": nothing would be generated there, so
// advice to grant write access would be wrong, and the NRPE client repeats it
// on every query.
TEST_F(WriteCertsFixture, ValidateCertificateReportsAMissingOperatorCertificateAsNotFound) {
  if (::geteuid() == 0) GTEST_SKIP() << "root is not denied by directory permissions";
  const std::string folder = path_of("security");
  boost::filesystem::create_directories(folder);
  ASSERT_EQ(::chmod(folder.c_str(), S_IRUSR | S_IXUSR), 0);
  const std::string cert = folder + "/server.pem";

  std::list<std::string> messages;
  ASSERT_NO_THROW(socket_helpers::validate_certificate(cert, messages, path_of("state")));
  ::chmod(folder.c_str(), S_IRWXU);

  const std::string joined = boost::algorithm::join(messages, "\n");
  EXPECT_EQ(joined, "Certificate not found: " + cert);
}
#endif

// A bare file name has no parent folder: it is looked up in the working
// directory, and its absence is "not found", not a warning about a folder
// named "".
TEST_F(WriteCertsFixture, ValidateCertificateReportsAMissingBareFileNameAsNotFound) {
  const std::string cert = "nscp-no-such-certificate-" + dir_.filename().string() + ".pem";
  ASSERT_FALSE(boost::filesystem::exists(cert));

  std::list<std::string> messages;
  ASSERT_NO_THROW(socket_helpers::validate_certificate(cert, messages, path_of("state")));

  const std::string joined = boost::algorithm::join(messages, "\n");
  EXPECT_EQ(joined, "Certificate not found: " + cert);
}

// =============================================================================
// is_valid_peer_principal
//
// The peer CN reaches permissions::make_subject as `NRPEServer:<cn>` and the
// log verbatim. It is a subject rather than a pattern, so it cannot inject a
// glob, and the issuing CA is operator-controlled - but a CN carrying a NUL,
// a newline, a ':' or a '=' would still split an INI-shaped key or forge a
// log line.
// =============================================================================

TEST(IsValidPeerPrincipal, OrdinaryCommonNamesAreAccepted) {
  EXPECT_TRUE(socket_helpers::is_valid_peer_principal("icinga-master"));
  EXPECT_TRUE(socket_helpers::is_valid_peer_principal("monitor.example.com"));
  EXPECT_TRUE(socket_helpers::is_valid_peer_principal("Acme Monitoring"));
  // A wildcard CN is a real certificate shape and is a literal in the
  // subject, so it must not be rejected.
  EXPECT_TRUE(socket_helpers::is_valid_peer_principal("*.example.com"));
  // UTF-8 is fine; it is neither a separator nor a control character.
  EXPECT_TRUE(socket_helpers::is_valid_peer_principal("överv\xc3\xa5kning"));
}

TEST(IsValidPeerPrincipal, SeparatorsAndControlCharactersAreRejected) {
  EXPECT_FALSE(socket_helpers::is_valid_peer_principal(""));
  EXPECT_FALSE(socket_helpers::is_valid_peer_principal("has:colon"));
  EXPECT_FALSE(socket_helpers::is_valid_peer_principal("has=equals"));
  EXPECT_FALSE(socket_helpers::is_valid_peer_principal(std::string("has\0nul", 7)));
  EXPECT_FALSE(socket_helpers::is_valid_peer_principal("has\nnewline"));
  EXPECT_FALSE(socket_helpers::is_valid_peer_principal("has\rcarriage"));
  EXPECT_FALSE(socket_helpers::is_valid_peer_principal("has\ttab"));
  EXPECT_FALSE(socket_helpers::is_valid_peer_principal(std::string("has\x7f") + "del"));
}

TEST(IsValidPeerPrincipal, OverlongCommonNamesAreRejected) {
  EXPECT_TRUE(socket_helpers::is_valid_peer_principal(std::string(socket_helpers::max_peer_principal_length, 'a')));
  EXPECT_FALSE(socket_helpers::is_valid_peer_principal(std::string(socket_helpers::max_peer_principal_length + 1, 'a')));
}

// =============================================================================
// get_tls_max_version — every documented `tls version` spelling
//
// Unlike its `min` counterpart, get_tls_max_version() never stripped the
// trailing '+'; it listed the '+' forms literally and the list left out
// tlsv1.0+/tls1.0+/1.0+ and tlsv1.3+/tls1.3+/1.3+. Those threw
// "Invalid tls version", which surfaces for NRPE as "listener failed to
// start". "any", which tls_method_parser accepts, failed the same way at
// get_tls_min_version().
// =============================================================================

TEST(SslOptsTlsVersion, EveryDocumentedPlusFormIsAccepted) {
  socket_helpers::connection_info::ssl_opts opts;
  for (const std::string& floor : {std::string("tlsv1.3"), std::string("tls1.3"), std::string("1.3"), std::string("tlsv1.2"), std::string("tls1.2"),
                                   std::string("1.2"), std::string("tlsv1.1"), std::string("tls1.1"), std::string("1.1"), std::string("tlsv1.0"),
                                   std::string("tls1.0"), std::string("1.0"), std::string("sslv3"), std::string("ssl3")}) {
    opts.tls_version = floor + "+";
    EXPECT_EQ(opts.get_tls_max_version(), TLS1_3_VERSION) << "for tls version = " << opts.tls_version;
    EXPECT_NO_THROW(opts.get_tls_min_version()) << "for tls version = " << opts.tls_version;
  }
}

TEST(SslOptsTlsVersion, PlusFormWithABogusVersionStillThrows) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "1.4+";
  EXPECT_THROW(opts.get_tls_max_version(), socket_helpers::socket_exception);
}

TEST(SslOptsTlsVersion, AnyMeansNoFloorAndNoCeiling) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.tls_version = "any";
  EXPECT_EQ(opts.get_tls_min_version(), 0);
  EXPECT_EQ(opts.get_tls_max_version(), TLS1_3_VERSION);
}

TEST(EscapeForLog, ControlCharactersBecomeHexEscapes) {
  EXPECT_EQ(socket_helpers::escape_for_log("icinga-master"), "icinga-master");
  EXPECT_EQ(socket_helpers::escape_for_log("has\nnewline"), "has\\x0anewline");
  EXPECT_EQ(socket_helpers::escape_for_log(std::string("has\0nul", 7)), "has\\x00nul");
  // ':' and '=' get a CN rejected but are harmless in a log line, so they
  // survive verbatim - the point is to show the operator what was refused.
  EXPECT_EQ(socket_helpers::escape_for_log("has:colon"), "has:colon");
}

TEST(EscapeForLog, OverlongValuesAreTruncated) {
  const std::string result = socket_helpers::escape_for_log(std::string(socket_helpers::max_peer_principal_length + 10, 'a'));
  EXPECT_EQ(result, std::string(socket_helpers::max_peer_principal_length, 'a') + "...");
}

// ---------------------------------------------------------------------------
// parse_pinned_certificate / certificate_spki_sha256
//
// A "pin" that only adds the PEM to the trust store and turns hostname
// verification off is a pin only when the PEM is the server's own leaf. Hand
// out a CA instead and the same code accepts anything that chains to it, for
// any name - weaker than ordinary verification, not stronger. These two
// helpers are what lets the client tell the cases apart and match a leaf by
// its key rather than by trusting its issuer.
// ---------------------------------------------------------------------------

namespace {
class PinnedCertificateFixture : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-pin-%%%%-%%%%");
    boost::filesystem::create_directories(dir_);
  }
  void TearDown() override {
    boost::system::error_code ignored;
    boost::filesystem::remove_all(dir_, ignored);
  }
  // write_certs is the only certificate generator this library has, so it is
  // what the fixture uses: `false` produces a leaf (key and certificate in one
  // file), `true` a CA certificate with basicConstraints CA:TRUE.
  std::string generate(const std::string &name, const bool ca) {
    const std::string path = (dir_ / name).string();
    socket_helpers::write_certs(path, ca);
    std::ifstream in(path.c_str(), std::ios::binary);
    const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // Keep only the certificate: a pinned PEM is a certificate, never a key.
    const std::string::size_type begin = content.find("-----BEGIN CERTIFICATE-----");
    if (begin == std::string::npos) return content;
    const std::string::size_type end = content.find("-----END CERTIFICATE-----", begin);
    if (end == std::string::npos) return content.substr(begin);
    return content.substr(begin, end - begin + std::string("-----END CERTIFICATE-----\n").size());
  }
  boost::filesystem::path dir_;
};
}  // namespace

TEST_F(PinnedCertificateFixture, ALeafCertificateParsesAndIsNotACa) {
  const socket_helpers::pinned_certificate pin = socket_helpers::parse_pinned_certificate(generate("leaf.pem", false));
  ASSERT_TRUE(pin.valid) << pin.error;
  EXPECT_FALSE(pin.is_ca) << "a leaf must not be treated as an issuer, or the pin degrades to trusting a CA";
  EXPECT_EQ(pin.spki_sha256.size(), 64u) << "SHA-256 as lower-case hex";
  EXPECT_EQ(pin.spki_sha256.find_first_not_of("0123456789abcdef"), std::string::npos);
}

TEST_F(PinnedCertificateFixture, ACaCertificateIsRecognised) {
  const socket_helpers::pinned_certificate pin = socket_helpers::parse_pinned_certificate(generate("ca.pem", true));
  ASSERT_TRUE(pin.valid) << pin.error;
  EXPECT_TRUE(pin.is_ca) << "a CA PEM cannot speak for identity, so hostname verification has to stay on";
}

TEST_F(PinnedCertificateFixture, DifferentCertificatesHaveDifferentDigests) {
  const socket_helpers::pinned_certificate one = socket_helpers::parse_pinned_certificate(generate("one.pem", false));
  const socket_helpers::pinned_certificate two = socket_helpers::parse_pinned_certificate(generate("two.pem", false));
  ASSERT_TRUE(one.valid && two.valid);
  EXPECT_NE(one.spki_sha256, two.spki_sha256);
}

TEST_F(PinnedCertificateFixture, TheDigestIsStableAcrossParses) {
  const std::string pem = generate("stable.pem", false);
  EXPECT_EQ(socket_helpers::parse_pinned_certificate(pem).spki_sha256, socket_helpers::parse_pinned_certificate(pem).spki_sha256);
}

TEST(PinnedCertificate, RubbishIsRefusedRatherThanTreatedAsAPin) {
  for (const std::string pem : {std::string(""), std::string("not a certificate"), std::string("-----BEGIN CERTIFICATE-----\nnope\n")}) {
    const socket_helpers::pinned_certificate pin = socket_helpers::parse_pinned_certificate(pem);
    EXPECT_FALSE(pin.valid) << "accepted '" << pem << "'";
    EXPECT_FALSE(pin.error.empty());
  }
}

TEST(PinnedCertificate, ANullCertificateHasNoDigest) { EXPECT_TRUE(socket_helpers::certificate_spki_sha256(nullptr).empty()); }
