// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "ncpa_protocol.hpp"

#include <Request.h>
#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <nscp/password_hash.hpp>
#include <string>
#include <vector>

namespace json = boost::json;

typedef std::vector<std::string> strings;

// ---- Path ------------------------------------------------------------------

TEST(NcpaPath, EmptyPathIsTheRoot) {
  EXPECT_EQ(ncpa::split_path(""), strings());
  EXPECT_EQ(ncpa::split_path("/"), strings());
}

TEST(NcpaPath, SplitsOnSlashAndDropsEmptySegments) {
  // check_ncpa always puts a '/' after the metric, even with no arguments.
  EXPECT_EQ(ncpa::split_path("plugins/check_cpu/"), (strings{"plugins", "check_cpu"}));
  EXPECT_EQ(ncpa::split_path("plugins//check_cpu"), (strings{"plugins", "check_cpu"}));
  EXPECT_EQ(ncpa::split_path("cpu/percent"), (strings{"cpu", "percent"}));
}

TEST(NcpaPath, DecodesEachSegmentAfterSplitting) {
  // check_ncpa quotes every -a token with safe='' - an escaped slash inside an
  // argument must stay inside that argument.
  EXPECT_EQ(ncpa::split_path("plugins/check_files/path%3D%2Ftmp/warning%3Dcount%3E5"), (strings{"plugins", "check_files", "path=/tmp", "warning=count>5"}));
}

TEST(NcpaPath, KeepsAPlusInAPathSegment) { EXPECT_EQ(ncpa::split_path("plugins/a+b"), (strings{"plugins", "a+b"})); }

TEST(NcpaPath, SpacesAndMountEncoding) {
  EXPECT_EQ(ncpa::split_path("plugins/check_cpu/warning%3Dload%20%3E%2080"), (strings{"plugins", "check_cpu", "warning=load > 80"}));
  // NCPA writes mount points with '|' for the separator, quoted as %7C.
  EXPECT_EQ(ncpa::split_path("disk/logical/C%3A%7C"), (strings{"disk", "logical", "C:|"}));
}

// ---- Form ------------------------------------------------------------------

TEST(NcpaForm, ParsesWhatCheckNcpaSends) {
  // urlencode() of check_ncpa's argument dict; None values are left out.
  const ncpa::form_vector f = Mongoose::Request::parseVariables("token=s3cr%26t&warning=80&critical=90&delta=False&check=1");
  EXPECT_EQ(ncpa::form_value(f, "token"), "s3cr&t");
  EXPECT_EQ(ncpa::form_value(f, "check"), "1");
  EXPECT_EQ(ncpa::form_value(f, "delta"), "False");
  EXPECT_EQ(ncpa::form_value(f, "units", "none"), "none");
  EXPECT_TRUE(ncpa::form_has(f, "warning"));
  EXPECT_FALSE(ncpa::form_has(f, "units"));
}

TEST(NcpaForm, FirstValueWinsAndAllValuesAreKept) {
  const ncpa::form_vector f = Mongoose::Request::parseVariables("args=-w+10&args=-c%2020&flag&token=");
  EXPECT_EQ(ncpa::form_value(f, "args"), "-w 10");
  EXPECT_EQ(ncpa::form_values(f, "args"), (strings{"-w 10", "-c 20"}));
  EXPECT_TRUE(ncpa::form_has(f, "flag"));
  EXPECT_TRUE(ncpa::form_has(f, "token"));
  EXPECT_EQ(ncpa::form_value(f, "token", "fallback"), "");
}

TEST(NcpaForm, Truthiness) {
  EXPECT_TRUE(ncpa::is_truthy("1"));
  EXPECT_TRUE(ncpa::is_truthy("true"));
  EXPECT_TRUE(ncpa::is_truthy("yes"));
  // check_ncpa sends delta=False literally when -d is not given.
  EXPECT_FALSE(ncpa::is_truthy("False"));
  EXPECT_FALSE(ncpa::is_truthy("0"));
  EXPECT_FALSE(ncpa::is_truthy(""));
  EXPECT_FALSE(ncpa::is_truthy(" off "));
}

// ---- Arguments -------------------------------------------------------------

TEST(NcpaArgs, SplitsOnWhitespace) {
  EXPECT_EQ(ncpa::split_args("-w 10 -c 20"), (strings{"-w", "10", "-c", "20"}));
  EXPECT_EQ(ncpa::split_args("  spaced   out  "), (strings{"spaced", "out"}));
  EXPECT_EQ(ncpa::split_args(""), strings());
}

TEST(NcpaArgs, RemovesTheQuotesCheckNcpaLeavesAroundAToken) {
  // check_ncpa.py's non-POSIX shlex keeps them: -a '"warning=load > 80" ...'.
  EXPECT_EQ(ncpa::split_args("\"warning=load > 80\" \"critical=load > 90\""), (strings{"warning=load > 80", "critical=load > 90"}));
  EXPECT_EQ(ncpa::split_args("'top-syntax=${list}'"), (strings{"top-syntax=${list}"}));
  // A double quote travels inside single quotes; empty tokens are dropped.
  EXPECT_EQ(ncpa::split_args("'say \"hi\"'"), (strings{"say \"hi\""}));
  EXPECT_EQ(ncpa::split_args("''"), strings());
}

TEST(NcpaArgs, KeepsBackslashes) {
  // NCPA on Windows splits with posix=False, which keeps them; so must we.
  EXPECT_EQ(ncpa::split_args("path=C:\\Windows\\Temp"), (strings{"path=C:\\Windows\\Temp"}));
  EXPECT_EQ(ncpa::split_args("\"path=\\\\server\\share\\x y\""), (strings{"path=\\\\server\\share\\x y"}));
  EXPECT_EQ(ncpa::split_args("path='C:\\Program Files\\app'"), (strings{"path=C:\\Program Files\\app"}));
  // A trailing backslash does not escape the closing quote.
  EXPECT_EQ(ncpa::split_args("\"path=C:\\Temp\\\" \"pattern=*.log\""), (strings{"path=C:\\Temp\\", "pattern=*.log"}));
}

TEST(NcpaArgs, KeepsAFiltersOwnQuotes) {
  // The filter language quotes its strings; only a quote that opens a whole
  // argument or a whole value groups.
  EXPECT_EQ(ncpa::split_args("filter=core='total'"), (strings{"filter=core='total'"}));
  EXPECT_EQ(ncpa::split_args("\"filter=name = 'my svc'\""), (strings{"filter=name = 'my svc'"}));
  EXPECT_EQ(ncpa::split_args("filter='core = total'"), (strings{"filter=core = total"}));
  EXPECT_EQ(ncpa::split_args("it's"), (strings{"it's"}));
}

TEST(NcpaArgs, UnterminatedQuoteKeepsWhatItCollected) { EXPECT_EQ(ncpa::split_args("\"open quote"), (strings{"open quote"})); }

// ---- Token -----------------------------------------------------------------

TEST(NcpaToken, NothingIsAcceptedWithoutAConfiguredToken) {
  EXPECT_EQ(ncpa::check_token("", "", ""), ncpa::token_result::not_configured);
  EXPECT_EQ(ncpa::check_token("mytoken", "", "mytoken"), ncpa::token_result::not_configured);
}

TEST(NcpaToken, PrimaryAndBackup) {
  EXPECT_EQ(ncpa::check_token("one", "one", ""), ncpa::token_result::accepted);
  EXPECT_EQ(ncpa::check_token("two", "one", "two"), ncpa::token_result::accepted);
  EXPECT_EQ(ncpa::check_token("three", "one", "two"), ncpa::token_result::rejected);
  EXPECT_EQ(ncpa::check_token("two", "one", ""), ncpa::token_result::rejected);
}

TEST(NcpaToken, AnEmptyTokenNeverMatchesAnEmptyBackup) {
  EXPECT_EQ(ncpa::check_token("", "one", ""), ncpa::token_result::rejected);
  EXPECT_EQ(ncpa::check_token("", "one", "two"), ncpa::token_result::rejected);
}

// The token is stored hashed by `nscp ncpa token --set`; the check takes the
// hash and the clear text alike, in either slot.
TEST(NcpaToken, AHashedTokenVerifiesTheClearTextItWasMadeFrom) {
  const std::string primary = password_hash::hash_password("one");
  const std::string backup = password_hash::hash_password("two");
  ASSERT_TRUE(password_hash::is_hashed(primary));
  EXPECT_EQ(ncpa::check_token("one", primary, ""), ncpa::token_result::accepted);
  EXPECT_EQ(ncpa::check_token("two", primary, backup), ncpa::token_result::accepted);
  EXPECT_EQ(ncpa::check_token("three", primary, backup), ncpa::token_result::rejected);
  // Mixed: a hashed primary and a clear-text backup, and the other way round.
  EXPECT_EQ(ncpa::check_token("two", primary, "two"), ncpa::token_result::accepted);
  EXPECT_EQ(ncpa::check_token("two", "one", backup), ncpa::token_result::accepted);
}

// A poller's second request with the token that was accepted the first time
// is matched from the digest cache, without another PBKDF2 derivation.
TEST(NcpaToken, AnAcceptedTokenIsRememberedByDigest) {
  ncpa::accepted_tokens accepted;
  EXPECT_FALSE(accepted.contains("one"));
  accepted.remember("one");
  EXPECT_TRUE(accepted.contains("one"));
  EXPECT_FALSE(accepted.contains("two"));
  EXPECT_FALSE(accepted.contains("on"));
  EXPECT_FALSE(accepted.contains("one "));
  accepted.remember("two");
  EXPECT_TRUE(accepted.contains("two"));
  EXPECT_EQ(accepted.size(), 2u);
}

TEST(NcpaToken, TheDigestCacheNeverAcceptsAnEmptyToken) {
  ncpa::accepted_tokens accepted;
  accepted.remember("");
  EXPECT_EQ(accepted.size(), 0u);
  EXPECT_FALSE(accepted.contains(""));
  accepted.remember("one");
  EXPECT_FALSE(accepted.contains(""));
}

TEST(NcpaToken, TheDigestCacheHoldsAtMostTheTwoConfiguredTokens) {
  ncpa::accepted_tokens accepted;
  accepted.remember("one");
  accepted.remember("one");
  EXPECT_EQ(accepted.size(), 1u);
  accepted.remember("two");
  accepted.remember("three");
  EXPECT_EQ(accepted.size(), 2u);
  EXPECT_FALSE(accepted.contains("three"));
}

TEST(NcpaToken, TheStoredHashIsNotItselfAToken) {
  const std::string primary = password_hash::hash_password("one");
  EXPECT_EQ(ncpa::check_token(primary, primary, ""), ncpa::token_result::rejected);
  EXPECT_EQ(ncpa::check_token("", primary, ""), ncpa::token_result::rejected);
}

TEST(NcpaToken, ADamagedHashMatchesNothing) {
  // Carries the prefix but does not parse: a broken hash, not a clear-text
  // token that happens to start with it, so it must not fall through to the
  // constant-time compare.
  const std::string damaged = "pbkdf2-sha256$100000$zz$zz";
  EXPECT_EQ(ncpa::check_token(damaged, damaged, ""), ncpa::token_result::rejected);
  EXPECT_EQ(ncpa::check_token("one", damaged, ""), ncpa::token_result::rejected);
}

// ---- Plugin policy ---------------------------------------------------------

TEST(NcpaPolicy, Any) {
  ncpa::plugin_policy p;
  std::string error;
  ASSERT_TRUE(ncpa::plugin_policy::parse(" ANY ", p, error));
  EXPECT_TRUE(p.allows("check_cpu", "CheckSystem"));
  EXPECT_TRUE(p.allows("my_script", "CheckExternalScripts"));
  EXPECT_EQ(p.to_string(), "any");
}

TEST(NcpaPolicy, ScriptsOnly) {
  ncpa::plugin_policy p;
  std::string error;
  ASSERT_TRUE(ncpa::plugin_policy::parse("scripts", p, error));
  EXPECT_TRUE(p.allows("my_script", "CheckExternalScripts"));
  EXPECT_TRUE(p.allows("my_script", "checkexternalscripts"));
  // The module name, not the alias it was loaded under (ncpa_sources resolves it).
  EXPECT_FALSE(p.allows("my_script", "scripts"));
  EXPECT_FALSE(p.allows("check_cpu", "CheckSystem"));
  EXPECT_FALSE(p.allows("check_cpu", ""));
}

TEST(NcpaPolicy, ListIsCaseInsensitiveAndTrimmed) {
  ncpa::plugin_policy p;
  std::string error;
  ASSERT_TRUE(ncpa::plugin_policy::parse("check_cpu, Check_Memory ,,", p, error));
  EXPECT_TRUE(p.allows("check_cpu", "CheckSystem"));
  EXPECT_TRUE(p.allows("CHECK_MEMORY", "CheckSystem"));
  EXPECT_FALSE(p.allows("check_uptime", "CheckSystem"));
  EXPECT_EQ(p.to_string(), "check_cpu,check_memory");
}

TEST(NcpaPolicy, AnEmptyListIsRefused) {
  ncpa::plugin_policy p;
  std::string error;
  EXPECT_FALSE(ncpa::plugin_policy::parse("", p, error));
  EXPECT_FALSE(error.empty());
  EXPECT_FALSE(ncpa::plugin_policy::parse(" , ", p, error));
}

// ---- Output ----------------------------------------------------------------

TEST(NcpaOutput, MessageAndPerfdata) {
  EXPECT_EQ(ncpa::nagios_output("OK: fine", ""), "OK: fine");
  EXPECT_EQ(ncpa::nagios_output("OK: fine", "'load'=3%;80;90"), "OK: fine|'load'=3%;80;90");
  EXPECT_EQ(ncpa::nagios_output("line one\r\nline two\r\n", ""), "line one\nline two");
}

TEST(NcpaBody, Error) {
  const json::value v = json::parse(ncpa::error_body("Incorrect credentials given."));
  EXPECT_EQ(v.at("error").as_string(), "Incorrect credentials given.");
  EXPECT_EQ(v.as_object().size(), 1u);
}

TEST(NcpaBody, Check) {
  const json::value v = json::parse(ncpa::check_body(1, "WARNING: \"quoted\" | 'x'=1"));
  EXPECT_EQ(v.at("returncode").as_int64(), 1);
  EXPECT_EQ(v.at("stdout").as_string(), "WARNING: \"quoted\" | 'x'=1");
}

TEST(NcpaBody, List) {
  const json::value v = json::parse(ncpa::list_body("plugins", {"check_cpu", "check_uptime"}));
  const json::array &a = v.at("plugins").as_array();
  ASSERT_EQ(a.size(), 2u);
  EXPECT_EQ(a[0].as_string(), "check_cpu");
  EXPECT_EQ(a[1].as_string(), "check_uptime");
  EXPECT_EQ(json::parse(ncpa::list_body("plugins", {})).at("plugins").as_array().size(), 0u);
}

TEST(NcpaBody, MissingNodeMatchesNcpa) {
  const json::value v = json::parse(ncpa::missing_node_body("/api/plugins/nope", "plugin", "nope"));
  const json::object &e = v.at("error").as_object();
  EXPECT_EQ(e.at("path").as_string(), "/api/plugins/nope");
  EXPECT_EQ(e.at("code").as_int64(), 100);
  EXPECT_EQ(e.at("message").as_string(), "The plugin requested does not exist.");
  EXPECT_EQ(e.at("plugin").as_string(), "nope");
}

TEST(NcpaBody, MissingNodeInCheckModeIsUnknown) {
  const json::value v = json::parse(ncpa::missing_node_check_body("node", "a|b"));
  EXPECT_EQ(v.at("returncode").as_int64(), 3);
  // A '|' would start the perfdata on the Nagios side.
  EXPECT_EQ(v.at("stdout").as_string(), "UNKNOWN: The node (a/b) requested does not exist.");
}

TEST(NcpaBody, MissingNodeHintMatchesNcpa) {
  // The last name passed that holds the failed one or is held by it.
  EXPECT_EQ(ncpa::missing_node_hint("|nosuch", {"disk", "logical", "|", "|boot", "|home"}), "You may be trying to access the '|' node.");
  EXPECT_EQ(ncpa::missing_node_hint("cpus", {"cpu", "memory", "disk"}), "You may be trying to access the 'cpu' node.");
  EXPECT_EQ(ncpa::missing_node_hint("e", {"eth0", "lo", "veth1"}), "You may be trying to access the 'veth1' node.");
  EXPECT_EQ(ncpa::missing_node_hint("nosuch", {"interface", "eth0", "lo"}), "");
  EXPECT_EQ(ncpa::missing_node_hint("nosuch", {}), "");
  // The check answer turns the '|' into '/', hint and all; a walk keeps it.
  EXPECT_EQ(json::parse(ncpa::missing_node_check_body("node", "|nosuch", "You may be trying to access the '|' node.")).at("stdout").as_string(),
            "UNKNOWN: The node (/nosuch) requested does not exist. You may be trying to access the '/' node.");
  EXPECT_EQ(json::parse(ncpa::missing_node_body("/api/disk/logical/|nosuch", "node", "|nosuch", "You may be trying to access the '|' node."))
                .at("error")
                .at("message")
                .as_string(),
            "The node requested does not exist. You may be trying to access the '|' node.");
}
