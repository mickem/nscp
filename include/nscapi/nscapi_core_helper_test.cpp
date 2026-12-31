// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <algorithm>
#include <list>
#include <map>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_core_wrapper.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/registry.hpp>
#include <nscapi/protobuf/storage.hpp>
#include <string>
#include <utility>
#include <vector>

// Tests for the request-building helpers that nscapi::core_helper uses
// to stamp caller identity into outgoing QueryRequestMessages. The
// helpers are the trust source for the policy decision in plugin_manager
// (see extract_subject_from_header) - if these get the metadata layout
// wrong, every policy decision in the agent reads the wrong subject.

namespace {

struct ParsedMeta {
  std::string caller_plugin_id;  // empty if absent
  bool caller_plugin_id_present = false;
  std::string principal;
  bool principal_present = false;
};

ParsedMeta parse_meta(const std::string& buffer) {
  ParsedMeta m;
  PB::Commands::QueryRequestMessage msg;
  EXPECT_TRUE(msg.ParseFromString(buffer)) << "request should be a valid QueryRequestMessage";
  for (const auto& kv : msg.header().metadata()) {
    if (kv.key() == "nscp.caller_plugin_id") {
      m.caller_plugin_id = kv.value();
      m.caller_plugin_id_present = true;
    } else if (kv.key() == "nscp.principal") {
      m.principal = kv.value();
      m.principal_present = true;
    }
  }
  return m;
}

PB::Commands::QueryRequestMessage parse_request(const std::string& buffer) {
  PB::Commands::QueryRequestMessage msg;
  EXPECT_TRUE(msg.ParseFromString(buffer));
  return msg;
}

}  // namespace

// ===== build_simple_query_request =========================================

TEST(core_helper_request, simple_query_stamps_caller_plugin_id_unconditionally) {
  // simple_query (no _as) calls build_simple_query_request with an empty
  // principal. The caller_plugin_id MUST still be stamped - it's the key
  // input to the policy. Forgetting this is how legacy callers used to
  // disappear from the audit log.
  std::string buf;
  nscapi::request_builder::build_simple_query_request(42, "", "check_cpu", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_TRUE(m.caller_plugin_id_present);
  EXPECT_EQ("42", m.caller_plugin_id);
  EXPECT_FALSE(m.principal_present);  // empty principal MUST NOT be stamped
}

TEST(core_helper_request, simple_query_stamps_principal_when_supplied) {
  std::string buf;
  nscapi::request_builder::build_simple_query_request(42, "operator", "check_cpu", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_EQ("42", m.caller_plugin_id);
  EXPECT_TRUE(m.principal_present);
  EXPECT_EQ("operator", m.principal);
}

TEST(core_helper_request, simple_query_preserves_command_and_arguments_list) {
  std::list<std::string> args = {"warn=load>80", "crit=load>90"};
  std::string buf;
  nscapi::request_builder::build_simple_query_request(42, "", "check_cpu", args, buf);
  auto msg = parse_request(buf);
  ASSERT_EQ(1, msg.payload_size());
  EXPECT_EQ("check_cpu", msg.payload(0).command());
  ASSERT_EQ(2, msg.payload(0).arguments_size());
  EXPECT_EQ("warn=load>80", msg.payload(0).arguments(0));
  EXPECT_EQ("crit=load>90", msg.payload(0).arguments(1));
}

TEST(core_helper_request, simple_query_preserves_command_and_arguments_vector) {
  std::vector<std::string> args = {"a", "b", "c"};
  std::string buf;
  nscapi::request_builder::build_simple_query_request(7, "", "check_x", args, buf);
  auto msg = parse_request(buf);
  ASSERT_EQ(1, msg.payload_size());
  EXPECT_EQ("check_x", msg.payload(0).command());
  ASSERT_EQ(3, msg.payload(0).arguments_size());
  EXPECT_EQ("a", msg.payload(0).arguments(0));
  EXPECT_EQ("c", msg.payload(0).arguments(2));
}

TEST(core_helper_request, simple_query_does_not_stamp_principal_for_empty_string) {
  // Explicitly: an empty principal must NOT add a metadata entry. The
  // policy treats absent and empty differently downstream (a `:` in the
  // subject changes glob semantics) so the difference is observable.
  std::string buf;
  nscapi::request_builder::build_simple_query_request(1, "", "x", std::list<std::string>{}, buf);
  auto msg = parse_request(buf);
  for (const auto& kv : msg.header().metadata()) {
    EXPECT_NE("nscp.principal", kv.key()) << "empty principal must not produce a metadata entry";
  }
}

TEST(core_helper_request, simple_query_negative_plugin_id_is_stringified_verbatim) {
  // str::xtos passes signed ints through - negative is unusual but should
  // not crash; the policy will just fail to resolve and fall back to "*".
  std::string buf;
  nscapi::request_builder::build_simple_query_request(-1, "", "x", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_EQ("-1", m.caller_plugin_id);
}

// ===== build_query_request_on_behalf_of ===================================

TEST(core_helper_request, on_behalf_of_uses_verbatim_plugin_id_string) {
  // The proxy path (CheckHelpers) forwards the upstream's stringified id
  // without parsing it. Even non-numeric "ids" should pass through
  // verbatim - they will simply fail to resolve server-side, but that's
  // plugin_manager's problem, not the helper's.
  std::string buf;
  nscapi::request_builder::build_query_request_on_behalf_of("7", "operator", "check_cpu", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_EQ("7", m.caller_plugin_id);
  EXPECT_EQ("operator", m.principal);
}

TEST(core_helper_request, on_behalf_of_empty_plugin_id_omits_key) {
  // An empty caller_plugin_id_str must NOT result in
  // `nscp.caller_plugin_id = ""` - that would resolve to "" in the
  // policy, masking the "no identity present" signal. The key has to be
  // absent entirely so plugin_manager treats it as "no identity".
  std::string buf;
  nscapi::request_builder::build_query_request_on_behalf_of("", "operator", "check_cpu", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_FALSE(m.caller_plugin_id_present);
  EXPECT_EQ("operator", m.principal);
}

TEST(core_helper_request, on_behalf_of_empty_principal_omits_key) {
  std::string buf;
  nscapi::request_builder::build_query_request_on_behalf_of("7", "", "check_cpu", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_EQ("7", m.caller_plugin_id);
  EXPECT_FALSE(m.principal_present);
}

TEST(core_helper_request, on_behalf_of_both_empty_yields_no_identity_metadata) {
  // Degenerate case: caller passed neither. The simple_query_on_behalf_of
  // wrapper falls back to simple_query in this case, but the builder
  // itself just emits no identity keys.
  std::string buf;
  nscapi::request_builder::build_query_request_on_behalf_of("", "", "check_cpu", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_FALSE(m.caller_plugin_id_present);
  EXPECT_FALSE(m.principal_present);
}

TEST(core_helper_request, on_behalf_of_preserves_command_and_arguments) {
  std::list<std::string> args = {"warn=load>80"};
  std::string buf;
  nscapi::request_builder::build_query_request_on_behalf_of("7", "u", "check_cpu", args, buf);
  auto msg = parse_request(buf);
  ASSERT_EQ(1, msg.payload_size());
  EXPECT_EQ("check_cpu", msg.payload(0).command());
  ASSERT_EQ(1, msg.payload(0).arguments_size());
  EXPECT_EQ("warn=load>80", msg.payload(0).arguments(0));
}

TEST(core_helper_request, on_behalf_of_preserves_non_numeric_caller_id_verbatim) {
  // Defensive: if a buggy upstream stamps a non-numeric id, the proxy
  // forwards it as-is. plugin_manager's extract_subject_from_header
  // catches the parse failure and falls back to "*".
  std::string buf;
  nscapi::request_builder::build_query_request_on_behalf_of("not-a-number", "u", "x", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_EQ("not-a-number", m.caller_plugin_id);
}

// ===== Metadata invariants ================================================

// Count the number of metadata entries with a given key. The builders
// stamp at most one of each identity key; emitting two of the same key
// would let a malicious header inject a second value the policy might
// pick up (extract_subject_from_header reads the LAST one, since the
// loop overwrites).
namespace {
int count_meta(const std::string& buffer, const std::string& key) {
  PB::Commands::QueryRequestMessage msg;
  EXPECT_TRUE(msg.ParseFromString(buffer));
  int n = 0;
  for (const auto& kv : msg.header().metadata()) {
    if (kv.key() == key) ++n;
  }
  return n;
}
}  // namespace

TEST(core_helper_request, simple_query_emits_exactly_one_caller_plugin_id) {
  // No identity-key duplication. The builder must stamp the
  // caller_plugin_id exactly once, even if some future refactor adds a
  // second code path that also appends metadata.
  std::string buf;
  nscapi::request_builder::build_simple_query_request(42, "operator", "check_cpu", std::list<std::string>{}, buf);
  EXPECT_EQ(1, count_meta(buf, "nscp.caller_plugin_id"));
  EXPECT_EQ(1, count_meta(buf, "nscp.principal"));
}

TEST(core_helper_request, on_behalf_of_emits_at_most_one_of_each_identity_key) {
  std::string buf;
  nscapi::request_builder::build_query_request_on_behalf_of("7", "u", "check_cpu", std::list<std::string>{}, buf);
  EXPECT_EQ(1, count_meta(buf, "nscp.caller_plugin_id"));
  EXPECT_EQ(1, count_meta(buf, "nscp.principal"));
}

// ===== Principal shape ====================================================

// NRPEServer can now stamp a Subject DN (RFC 2253) as the principal.
// Those strings are user-influenced (cert CN can contain commas, equals
// signs, quotes, escaped backslashes) and are the most exotic principal
// the builder sees in practice. The builder must pass them through
// verbatim - protobuf's string field is binary-safe, so this is more an
// assertion about "we don't accidentally sanitise it" than about
// protobuf's correctness.
TEST(core_helper_request, principal_handles_dn_with_commas_and_equals) {
  const std::string dn = "CN=icinga-master,O=Acme,C=US";
  std::string buf;
  nscapi::request_builder::build_simple_query_request(42, dn, "check_cpu", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_EQ(dn, m.principal);
}

TEST(core_helper_request, principal_handles_dn_with_escaped_backslashes) {
  // RFC 2253 escapes specials with `\`; the literal escape sequence must
  // round-trip without further transformation.
  const std::string dn = "CN=name\\, with comma,O=Acme";
  std::string buf;
  nscapi::request_builder::build_simple_query_request(1, dn, "x", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_EQ(dn, m.principal);
}

TEST(core_helper_request, principal_handles_utf8) {
  // OpenSSL emits UTF-8 directly under XN_FLAG_RFC2253; the builder
  // must not re-encode it. Use a fixed UTF-8 byte sequence rather than
  // a string literal so the test does not depend on the source file
  // encoding.
  const std::string utf8_dn = std::string("CN=\xc3\xa9quipe,O=Acme");  // "équipe"
  std::string buf;
  nscapi::request_builder::build_simple_query_request(1, utf8_dn, "x", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_EQ(utf8_dn, m.principal);
}

// ===== Plugin id boundaries ===============================================

TEST(core_helper_request, simple_query_plugin_id_zero_is_stamped) {
  // Zero is a valid plugin id in practice (some boot paths use it as
  // the "system" id). Must be stamped, not omitted - empty plugin_id
  // metadata is semantically "no caller" and would mask the call.
  std::string buf;
  nscapi::request_builder::build_simple_query_request(0, "", "check_cpu", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_TRUE(m.caller_plugin_id_present);
  EXPECT_EQ("0", m.caller_plugin_id);
}

TEST(core_helper_request, simple_query_large_plugin_id_round_trips) {
  // INT_MAX is well above any realistic plugin count, but the stringifier
  // is signed-int based so it's worth sanity-checking the upper bound.
  std::string buf;
  nscapi::request_builder::build_simple_query_request(2147483647, "", "x", std::list<std::string>{}, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_EQ("2147483647", m.caller_plugin_id);
}

// ===== Argument handling ==================================================

TEST(core_helper_request, simple_query_no_arguments_yields_empty_argument_list) {
  // A command with zero args must still produce a valid payload with an
  // empty arguments repeated field, not a missing payload.
  std::string buf;
  nscapi::request_builder::build_simple_query_request(1, "", "check_uptime", std::list<std::string>{}, buf);
  auto msg = parse_request(buf);
  ASSERT_EQ(1, msg.payload_size());
  EXPECT_EQ("check_uptime", msg.payload(0).command());
  EXPECT_EQ(0, msg.payload(0).arguments_size());
}

TEST(core_helper_request, simple_query_preserves_empty_argument_strings) {
  // Empty strings in the argument list are distinct from "no arg" and
  // must round-trip. Some checks rely on positional empty args (e.g.
  // `cmd!!warn=80` to skip the first arg).
  std::list<std::string> args = {"", "warn=80", ""};
  std::string buf;
  nscapi::request_builder::build_simple_query_request(1, "", "x", args, buf);
  auto msg = parse_request(buf);
  ASSERT_EQ(3, msg.payload(0).arguments_size());
  EXPECT_EQ("", msg.payload(0).arguments(0));
  EXPECT_EQ("warn=80", msg.payload(0).arguments(1));
  EXPECT_EQ("", msg.payload(0).arguments(2));
}

TEST(core_helper_request, simple_query_preserves_argument_order_under_many_args) {
  // Repeated-field order under protobuf is guaranteed but worth pinning -
  // a refactor that switches to an unordered container would break
  // commands whose meaning is positional (range thresholds, ordered flags).
  std::list<std::string> args;
  for (int i = 0; i < 64; ++i) args.push_back("a" + std::to_string(i));
  std::string buf;
  nscapi::request_builder::build_simple_query_request(1, "", "x", args, buf);
  auto msg = parse_request(buf);
  ASSERT_EQ(64, msg.payload(0).arguments_size());
  for (int i = 0; i < 64; ++i) {
    EXPECT_EQ("a" + std::to_string(i), msg.payload(0).arguments(i)) << "drift at index " << i;
  }
}

TEST(core_helper_request, simple_query_argument_with_embedded_nul_round_trips) {
  // protobuf string fields are binary-safe. Some upstream check_nrpe
  // builds in the wild forward args with embedded NULs by accident and
  // we shouldn't silently truncate them.
  std::string arg("ab", 2);
  arg.push_back('\0');
  arg.append("cd", 2);
  std::list<std::string> args = {arg};
  std::string buf;
  nscapi::request_builder::build_simple_query_request(1, "", "x", args, buf);
  auto msg = parse_request(buf);
  ASSERT_EQ(1, msg.payload(0).arguments_size());
  EXPECT_EQ(arg, msg.payload(0).arguments(0));
  EXPECT_EQ(5u, msg.payload(0).arguments(0).size());
}

TEST(core_helper_request, on_behalf_of_preserves_multiple_arguments_in_order) {
  // The existing on_behalf_of test only covered one argument. Multiple
  // ordered args is the more realistic shape for a proxy-wrapped check.
  std::list<std::string> args = {"warn=load>80", "crit=load>90", "show-all"};
  std::string buf;
  nscapi::request_builder::build_query_request_on_behalf_of("7", "u", "check_load", args, buf);
  auto msg = parse_request(buf);
  ASSERT_EQ(1, msg.payload_size());
  ASSERT_EQ(3, msg.payload(0).arguments_size());
  EXPECT_EQ("warn=load>80", msg.payload(0).arguments(0));
  EXPECT_EQ("crit=load>90", msg.payload(0).arguments(1));
  EXPECT_EQ("show-all", msg.payload(0).arguments(2));
}

// ===== Command field ======================================================

TEST(core_helper_request, simple_query_empty_command_is_passed_through) {
  // Builder doesn't validate command emptiness - that's the policy /
  // command registry's job. An empty command should still produce a
  // valid message that downstream can reject cleanly.
  std::string buf;
  nscapi::request_builder::build_simple_query_request(1, "", "", std::list<std::string>{}, buf);
  auto msg = parse_request(buf);
  ASSERT_EQ(1, msg.payload_size());
  EXPECT_EQ("", msg.payload(0).command());
}

TEST(core_helper_request, simple_query_command_with_dot_preserved_verbatim) {
  // Object form `module.command` is the canonical "qualified" command
  // shape. The builder must not split or rewrite it.
  std::string buf;
  nscapi::request_builder::build_simple_query_request(1, "", "CheckSystem.check_cpu", std::list<std::string>{}, buf);
  auto msg = parse_request(buf);
  EXPECT_EQ("CheckSystem.check_cpu", msg.payload(0).command());
}

// ===== Vector overload parity =============================================

// The list-of-string and vector-of-string overloads share an
// implementation today (build_simple_query_request_impl), but they are
// separate exported entry points and someone could refactor one without
// the other. Pin parity so the two overloads stay observationally
// equivalent for typical inputs.
TEST(core_helper_request, simple_query_list_and_vector_overloads_produce_equivalent_output) {
  std::list<std::string> list_args = {"a", "b", "c"};
  std::vector<std::string> vec_args = {"a", "b", "c"};
  std::string list_buf, vec_buf;
  nscapi::request_builder::build_simple_query_request(42, "op", "check_cpu", list_args, list_buf);
  nscapi::request_builder::build_simple_query_request(42, "op", "check_cpu", vec_args, vec_buf);
  // Byte-for-byte equality would be too strict (protobuf does not
  // promise stable serialisation across calls in principle), so compare
  // the parsed messages instead.
  auto list_msg = parse_request(list_buf);
  auto vec_msg = parse_request(vec_buf);
  EXPECT_EQ(list_msg.SerializeAsString().size(), vec_msg.SerializeAsString().size());
  ASSERT_EQ(list_msg.payload_size(), vec_msg.payload_size());
  ASSERT_EQ(list_msg.payload(0).arguments_size(), vec_msg.payload(0).arguments_size());
  for (int i = 0; i < list_msg.payload(0).arguments_size(); ++i) {
    EXPECT_EQ(list_msg.payload(0).arguments(i), vec_msg.payload(0).arguments(i));
  }
  EXPECT_EQ(list_msg.payload(0).command(), vec_msg.payload(0).command());
}

TEST(core_helper_request, simple_query_vector_overload_stamps_identity_like_list) {
  // The vector overload calls the same template as list, but it's
  // exported as a separate symbol. Make sure both code paths actually
  // stamp the identity metadata.
  std::vector<std::string> args = {"warn=80"};
  std::string buf;
  nscapi::request_builder::build_simple_query_request(42, "operator", "check_cpu", args, buf);
  ParsedMeta m = parse_meta(buf);
  EXPECT_EQ("42", m.caller_plugin_id);
  EXPECT_EQ("operator", m.principal);
}

// ===== Idempotency of the buffer ==========================================

TEST(core_helper_request, builder_overwrites_output_buffer) {
  // The builders take `std::string &out_buffer` by reference. Make sure
  // they reset it rather than appending - otherwise calling the builder
  // twice with the same buffer would yield a corrupted (concatenated)
  // wire format.
  std::string buf = "previous garbage that must not survive";
  nscapi::request_builder::build_simple_query_request(1, "", "check_cpu", std::list<std::string>{}, buf);
  auto msg = parse_request(buf);
  EXPECT_EQ("check_cpu", msg.payload(0).command());
  EXPECT_EQ(1, msg.payload_size());
}

// ===== core_helper against a scripted core =================================
//
// Everything above builds messages; these drive the calls themselves. The core
// entry points are plain function pointers with no user data, so what the core
// saw and how it answers is process-wide - each test starts from a new one.

namespace {

struct scripted_core {
  bool succeed = true;  // what the entry point returns
  std::string answer;   // the bytes it answers with
  std::string request;  // the bytes it was given last
  std::string target;   // exec target / submit channel
  std::vector<std::string> log;
};
scripted_core *the_core = nullptr;

NSCAPI::errorReturn answer_with(const char *request, const unsigned int request_len, char **response, unsigned int *response_len) {
  the_core->request.assign(request, request_len);
  *response = new char[the_core->answer.size() + 1];
  std::copy(the_core->answer.begin(), the_core->answer.end(), *response);
  *response_len = static_cast<unsigned int>(the_core->answer.size());
  return the_core->succeed ? NSCAPI::api_return_codes::isSuccess : NSCAPI::api_return_codes::hasFailed;
}
NSCAPI::errorReturn answer_to_target(const char *target, const char *request, const unsigned int request_len, char **response, unsigned int *response_len) {
  the_core->target = target;
  return answer_with(request, request_len, response, response_len);
}
NSCAPI::errorReturn take_event(const char *request, const unsigned int request_len) {
  the_core->request.assign(request, request_len);
  return the_core->succeed ? NSCAPI::api_return_codes::isSuccess : NSCAPI::api_return_codes::hasFailed;
}
void take_log(const char *, const int, const char *, const int, const char *message) { the_core->log.push_back(message); }
void free_answer(char **buffer) {
  delete[] *buffer;
  *buffer = nullptr;
}
nscapi::core_api::FUNPTR find_entry_point(const char *name) {
  const std::string n(name);
  if (n == "NSAPIInject" || n == "NSAPIRegistryQuery" || n == "NSAPIStorageQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&answer_with);
  if (n == "NSAPIExecCommand" || n == "NSAPINotify") return reinterpret_cast<nscapi::core_api::FUNPTR>(&answer_to_target);
  if (n == "NSCAPIEmitEvent") return reinterpret_cast<nscapi::core_api::FUNPTR>(&take_event);
  if (n == "NSAPISimpleMessage") return reinterpret_cast<nscapi::core_api::FUNPTR>(&take_log);
  if (n == "NSAPIDestroyBuffer") return reinterpret_cast<nscapi::core_api::FUNPTR>(&free_answer);
  return nullptr;
}

class core_helper_call : public ::testing::Test {
 protected:
  core_helper_call() {
    the_core = &core;
    wrapper.load_endpoints(&find_entry_point);
  }
  ~core_helper_call() override { the_core = nullptr; }

  template <class Message>
  Message sent() const {
    Message m;
    EXPECT_TRUE(m.ParseFromString(core.request));
    return m;
  }
  bool logged(const std::string &needle) const {
    return std::any_of(core.log.begin(), core.log.end(), [&](const std::string &line) { return line.find(needle) != std::string::npos; });
  }
  // The core answers a query with this status, text and perfdata.
  void answer_query(PB::Common::ResultCode code, const std::string &text) {
    PB::Commands::QueryResponseMessage m;
    auto *payload = m.add_payload();
    payload->set_result(code);
    payload->add_lines()->set_message(text);
    core.answer = m.SerializeAsString();
  }
  template <class Message>
  void answer_result(bool ok, const std::string &text = "") {
    Message m;
    auto *result = m.add_payload()->mutable_result();
    result->set_code(ok ? PB::Common::Result::STATUS_OK : PB::Common::Result::STATUS_ERROR);
    result->set_message(text);
    core.answer = m.SerializeAsString();
  }

  scripted_core core;
  nscapi::core_wrapper wrapper;
  nscapi::core_helper helper{&wrapper, 42};
  std::string msg, perf;
};

const std::size_t no_limit = static_cast<std::size_t>(-1);
const std::list<std::string> two_arguments = {"warn=load>80", "crit=load>90"};

typedef PB::Registry::RegistryRequestMessage registry_request;
typedef PB::Registry::RegistryResponseMessage registry_response;
typedef PB::Storage::StorageResponseMessage storage_response;

}  // namespace

TEST_F(core_helper_call, simple_query_returns_the_status_and_text) {
  answer_query(PB::Common::ResultCode::WARNING, "load is high");
  EXPECT_EQ(NSCAPI::query_return_codes::returnWARN, helper.simple_query("check_cpu", two_arguments, msg, perf, no_limit));
  EXPECT_EQ("load is high", msg);
  EXPECT_EQ("42", parse_meta(core.request).caller_plugin_id);
  EXPECT_EQ(2, parse_request(core.request).payload(0).arguments_size());
}

TEST_F(core_helper_call, a_query_the_core_does_not_answer_is_unknown) {
  // Never OK: this is what a command that does not exist looks like.
  core.succeed = false;
  EXPECT_EQ(NSCAPI::query_return_codes::returnUNKNOWN, helper.simple_query("nope", two_arguments, msg, perf, no_limit));
  EXPECT_EQ(NSCAPI::query_return_codes::returnUNKNOWN, helper.simple_query_as("operator", "nope", two_arguments, msg, perf, no_limit));
  EXPECT_EQ(NSCAPI::query_return_codes::returnUNKNOWN, helper.simple_query_on_behalf_of("7", "operator", "nope", two_arguments, msg, perf, no_limit));
  EXPECT_EQ(NSCAPI::query_return_codes::returnUNKNOWN, helper.simple_query_from_nrpe("nope", "a!b", msg, perf, no_limit));
  std::string raw;
  EXPECT_FALSE(helper.simple_query("nope", two_arguments, raw));
  EXPECT_FALSE(helper.simple_query("nope", std::vector<std::string>{"a"}, raw));
  EXPECT_FALSE(helper.simple_query_as("operator", "nope", two_arguments, raw));
  EXPECT_FALSE(helper.simple_query_on_behalf_of("7", "operator", "nope", two_arguments, raw));
}

TEST_F(core_helper_call, simple_query_as_names_the_principal) {
  answer_query(PB::Common::ResultCode::CRITICAL, "down");
  EXPECT_EQ(NSCAPI::query_return_codes::returnCRIT, helper.simple_query_as("operator", "check_cpu", two_arguments, msg, perf, no_limit));
  EXPECT_EQ("down", msg);
  const ParsedMeta m = parse_meta(core.request);
  EXPECT_EQ("42", m.caller_plugin_id) << "a principal does not replace the module's own identity";
  EXPECT_EQ("operator", m.principal);
}

TEST_F(core_helper_call, on_behalf_of_forwards_the_upstream_identity) {
  answer_query(PB::Common::ResultCode::OK, "fine");
  EXPECT_EQ(NSCAPI::query_return_codes::returnOK, helper.simple_query_on_behalf_of("7", "operator", "check_cpu", two_arguments, msg, perf, no_limit));
  EXPECT_EQ("7", parse_meta(core.request).caller_plugin_id);
  EXPECT_EQ("operator", parse_meta(core.request).principal);
}

TEST_F(core_helper_call, on_behalf_of_nobody_falls_back_to_the_module_itself) {
  // An unidentified upstream must not become an unidentified request: the
  // policy would then have no module to decide on.
  answer_query(PB::Common::ResultCode::OK, "fine");
  std::string raw;
  EXPECT_TRUE(helper.simple_query_on_behalf_of("", "", "check_cpu", two_arguments, raw));
  EXPECT_EQ("42", parse_meta(core.request).caller_plugin_id);
  helper.simple_query_on_behalf_of("", "operator", "check_cpu", two_arguments, msg, perf, no_limit);
  EXPECT_EQ("42", parse_meta(core.request).caller_plugin_id);
  EXPECT_EQ("operator", parse_meta(core.request).principal);
}

TEST_F(core_helper_call, nrpe_payloads_are_split_the_same_with_and_without_a_principal) {
  answer_query(PB::Common::ResultCode::OK, "fine");
  for (const bool with_principal : {false, true}) {
    if (with_principal)
      helper.simple_query_from_nrpe_as("CN=monitor", "check_cpu", "warn=80!crit=90", msg, perf, no_limit);
    else
      helper.simple_query_from_nrpe("check_cpu", "warn=80!crit=90", msg, perf, no_limit);
    const auto request = parse_request(core.request);
    ASSERT_EQ(2, request.payload(0).arguments_size());
    EXPECT_EQ("warn=80", request.payload(0).arguments(0));
    EXPECT_EQ("crit=90", request.payload(0).arguments(1));
    EXPECT_EQ(with_principal ? "CN=monitor" : "", parse_meta(core.request).principal);
  }
}

TEST_F(core_helper_call, exec_returns_every_payload_and_the_worst_status) {
  PB::Commands::ExecuteResponseMessage answer;
  for (const auto &p : {std::make_pair(PB::Common::ResultCode::OK, "one"), std::make_pair(PB::Common::ResultCode::CRITICAL, "two")}) {
    auto *payload = answer.add_payload();
    payload->set_result(p.first);
    payload->set_message(p.second);
  }
  core.answer = answer.SerializeAsString();
  std::list<std::string> result;
  EXPECT_EQ(NSCAPI::query_return_codes::returnCRIT, helper.exec_simple_command("web", "password", two_arguments, result));
  EXPECT_EQ(std::list<std::string>({"one", "two"}), result);
  EXPECT_EQ("web", core.target);
}

TEST_F(core_helper_call, loading_a_module_reports_whether_the_core_did) {
  answer_result<registry_response>(true);
  EXPECT_TRUE(helper.load_module("CheckSystem", "sys"));
  const auto control = sent<registry_request>().payload(0).control();
  EXPECT_EQ(PB::Registry::Command::LOAD, control.command());
  EXPECT_EQ("CheckSystem", control.name());
  EXPECT_EQ("sys", control.alias());

  answer_result<registry_response>(false, "no such file");
  EXPECT_FALSE(helper.load_module("Missing"));
  EXPECT_TRUE(logged("Failed to load Missing: no such file"));

  core.answer.clear();
  EXPECT_FALSE(helper.load_module("Silent")) << "no answer is not a loaded module";
}

TEST_F(core_helper_call, unloading_a_module_reports_whether_the_core_did) {
  answer_result<registry_response>(true);
  EXPECT_TRUE(helper.unload_module("CheckSystem"));
  EXPECT_EQ(PB::Registry::Command::UNLOAD, sent<registry_request>().payload(0).control().command());
  answer_result<registry_response>(false, "not loaded");
  EXPECT_FALSE(helper.unload_module("Missing"));
  EXPECT_TRUE(logged("Failed to unload Missing: not loaded"));
  core.answer.clear();
  EXPECT_FALSE(helper.unload_module("Silent"));
}

TEST_F(core_helper_call, registrations_carry_their_type_and_the_module) {
  answer_result<registry_response>(true);
  const auto last = [this] { return sent<registry_request>().payload(0).registration(); };

  helper.register_command("check_x", "Check x", {"x", "check-x"});
  EXPECT_EQ(PB::Registry::ItemType::QUERY, last().type());
  EXPECT_EQ("check_x", last().name());
  EXPECT_EQ("Check x", last().info().description());
  EXPECT_EQ(42, last().plugin_id());
  EXPECT_EQ(2, last().alias_size());
  EXPECT_FALSE(last().unregister());

  helper.register_exec_command("add-user", "Add a web user");
  EXPECT_EQ(PB::Registry::ItemType::EXEC, last().type());
  EXPECT_EQ("add-user", last().name());
  EXPECT_EQ("Add a web user", last().info().description());
  EXPECT_EQ(42, last().plugin_id());

  helper.register_alias("alias_x", "An alias", {"ax"});
  EXPECT_EQ(PB::Registry::ItemType::QUERY_ALIAS, last().type());
  EXPECT_EQ(1, last().alias_size());

  helper.register_channel("NSCA");
  EXPECT_EQ(PB::Registry::ItemType::HANDLER, last().type());
  helper.register_event("eventlog");
  EXPECT_EQ(PB::Registry::ItemType::EVENT, last().type());

  helper.unregister_command("check_x");
  EXPECT_EQ(PB::Registry::ItemType::QUERY, last().type());
  EXPECT_TRUE(last().unregister());
  helper.unregister_alias("alias_x");
  EXPECT_EQ(PB::Registry::ItemType::QUERY_ALIAS, last().type());
  EXPECT_TRUE(last().unregister());
  helper.unregister_channel("NSCA");
  EXPECT_EQ(PB::Registry::ItemType::HANDLER, last().type());
  EXPECT_TRUE(last().unregister());
  EXPECT_TRUE(core.log.empty());
}

TEST_F(core_helper_call, a_refused_registration_is_logged_with_its_name) {
  // The calls return nothing, so the log line is all that says a command is
  // not going to be there.
  answer_result<registry_response>(false, "already taken");
  helper.register_command("command", "");
  helper.register_exec_command("verb", "");
  helper.register_alias("alias", "");
  helper.register_channel("channel");
  helper.register_event("event");
  for (const char *name : {"command", "verb", "alias", "channel", "event"}) {
    EXPECT_TRUE(logged(std::string("Failed to register ") + name + ": already taken")) << name;
  }
  helper.unregister_command("command");
  helper.unregister_alias("alias");
  helper.unregister_channel("channel");
  for (const char *name : {"command", "alias", "channel"}) {
    EXPECT_TRUE(logged(std::string("Failed to unregister ") + name + ": already taken")) << name;
  }
}

TEST_F(core_helper_call, reading_storage_tells_empty_from_unreadable) {
  nscapi::core_helper::storage_map entries;

  storage_response empty;
  empty.add_payload()->mutable_result()->set_code(PB::Common::Result::STATUS_OK);
  core.answer = empty.SerializeAsString();
  EXPECT_TRUE(helper.read_storage("ctx", entries));
  EXPECT_TRUE(entries.empty());
  EXPECT_TRUE(core.log.empty());

  core.answer.clear();
  EXPECT_FALSE(helper.read_storage("ctx", entries));
  EXPECT_TRUE(logged("Failed to read stored data ctx: the core did not answer the request"));

  answer_result<storage_response>(false, "disk full");
  EXPECT_FALSE(helper.read_storage("ctx", entries));
  EXPECT_TRUE(logged("Failed to read stored data ctx: disk full"));

  core.succeed = false;
  EXPECT_FALSE(helper.read_storage("ctx", entries));
  EXPECT_TRUE(logged("Failed to read stored data ctx: the core refused the request"));
}

TEST_F(core_helper_call, reading_one_key_ignores_the_rest_of_the_context) {
  // A core older than per-key reads answers with the whole context.
  storage_response answer;
  auto *payload = answer.add_payload();
  payload->mutable_result()->set_code(PB::Common::Result::STATUS_OK);
  for (const char *key : {"wanted", "other"}) {
    auto *entry = payload->mutable_get()->add_entry();
    entry->set_key(key);
    entry->set_value(std::string("value of ") + key);
  }
  core.answer = answer.SerializeAsString();
  nscapi::core_helper::storage_map entries;
  EXPECT_TRUE(helper.read_storage("ctx", entries, false, "wanted"));
  EXPECT_EQ(nscapi::core_helper::storage_map({{"wanted", "value of wanted"}}), entries);
  EXPECT_EQ(2u, helper.get_storage_strings("ctx").size());
}

TEST_F(core_helper_call, storing_is_only_true_when_the_core_said_so) {
  typedef nscapi::core_helper::storage_lifetime lifetime;
  const auto put = [this](lifetime l = lifetime::persistent()) { return helper.put_storage("ctx", "key", "value", true, false, true, l); };
  const auto entry = [this] { return sent<PB::Storage::StorageRequestMessage>().payload(0).put().entry(); };

  answer_result<storage_response>(true);
  EXPECT_TRUE(put());
  EXPECT_NE(PB::Storage::Storage::Entry::TRANSIENT, entry().lifetime());
  EXPECT_TRUE(entry().private_data());

  EXPECT_TRUE(put(lifetime::transient(60)));
  EXPECT_EQ(PB::Storage::Storage::Entry::TRANSIENT, entry().lifetime());
  EXPECT_EQ(60, entry().ttl_seconds());
  EXPECT_TRUE(put(lifetime::transient(-5)));
  EXPECT_EQ(0, entry().ttl_seconds()) << "a negative lifetime means the core's default";

  answer_result<storage_response>(false, "disk full");
  EXPECT_FALSE(put());
  EXPECT_TRUE(logged("Failed to store data ctx: disk full"));
  core.answer.clear();
  EXPECT_FALSE(put());
  EXPECT_TRUE(logged("Failed to store data ctx: the core did not answer the request"));
  core.succeed = false;
  EXPECT_FALSE(put());
  EXPECT_TRUE(logged("Failed to store data ctx: the core refused the request"));
}

TEST_F(core_helper_call, a_submission_or_event_the_core_refuses_is_reported) {
  core.succeed = false;
  std::string response, error;
  EXPECT_FALSE(helper.submit_simple_message("NSCA", "me", "them", "cpu", NSCAPI::query_return_codes::returnOK, "fine", "", response));
  EXPECT_EQ("Failed to submit message: NSCA", response);
  EXPECT_FALSE(helper.emit_event("CheckEventLog", "login", std::map<std::string, std::string>{{"user", "x"}}, error));
  EXPECT_EQ("Failed to emit event: login", error);
  error.clear();
  EXPECT_FALSE(helper.emit_event("CheckEventLog", "logout", std::list<std::map<std::string, std::string>>{{{"user", "x"}}}, error));
  EXPECT_EQ("Failed to emit event: logout", error);
}

TEST_F(core_helper_call, an_event_carries_one_payload_per_record) {
  std::string error;
  EXPECT_TRUE(helper.emit_event("CheckEventLog", "login", std::list<std::map<std::string, std::string>>{{{"user", "x"}}, {{"user", "y"}, {"id", "1"}}}, error));
  const auto message = sent<PB::Commands::EventMessage>();
  ASSERT_EQ(2, message.payload_size());
  EXPECT_EQ("CheckEventLog:login", message.payload(0).event());
  EXPECT_EQ(1, message.payload(0).data_size());
  EXPECT_EQ(2, message.payload(1).data_size());
}
