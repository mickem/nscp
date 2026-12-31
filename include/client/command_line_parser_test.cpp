// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Tests for include/client/command_line_parser.cpp - the machinery every
// outbound client module (NRPEClient, NSCAClient, ...) shares.
//
// client::configuration is what turns an incoming query/exec/submit request
// into a call on the module's handler: it picks the target, expands command
// aliases, builds the payload from the request's own arguments and decides
// whether a command is a query, an exec, a submit or a plain forward. All of
// that is driven here through a recording handler, so the assertions are
// about the dispatch decisions rather than any particular protocol.

#include <gtest/gtest.h>

#include <boost/program_options.hpp>
#include <client/command_line_parser.hpp>
#include <nscapi/protobuf/functions_convert.hpp>
#include <memory>
#include <string>
#include <vector>

namespace po = boost::program_options;

namespace {

// Handler that records what it was asked to do and answers with whatever the
// test set up. The real ones talk to a remote host over NRPE/NSCA/HTTP.
class recording_handler : public client::handler_interface {
 public:
  bool query_result = true;
  bool submit_result = true;
  bool exec_result = true;
  bool metrics_result = true;

  int query_calls = 0;
  int submit_calls = 0;
  int exec_calls = 0;
  int metrics_calls = 0;

  client::destination_container last_target;
  client::destination_container last_sender;
  PB::Commands::QueryRequestMessage last_query;
  PB::Commands::SubmitRequestMessage last_submit;
  PB::Commands::ExecuteRequestMessage last_exec;

  bool query(client::destination_container sender, client::destination_container target, const PB::Commands::QueryRequestMessage &request_message,
             PB::Commands::QueryResponseMessage &response_message) override {
    query_calls++;
    last_sender = sender;
    last_target = target;
    last_query = request_message;
    if (!query_result) return false;
    PB::Commands::QueryResponseMessage::Response *payload = response_message.add_payload();
    payload->set_command("handled");
    payload->set_result(PB::Common::ResultCode::OK);
    payload->add_lines()->set_message("from the handler");
    return true;
  }

  bool submit(client::destination_container sender, client::destination_container target, const PB::Commands::SubmitRequestMessage &request_message,
              PB::Commands::SubmitResponseMessage &response_message) override {
    submit_calls++;
    last_sender = sender;
    last_target = target;
    last_submit = request_message;
    if (!submit_result) return false;
    PB::Commands::SubmitResponseMessage::Response *payload = response_message.add_payload();
    payload->set_command("handled");
    payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
    return true;
  }

  bool exec(client::destination_container sender, client::destination_container target, const PB::Commands::ExecuteRequestMessage &request_message,
            PB::Commands::ExecuteResponseMessage &response_message) override {
    exec_calls++;
    last_sender = sender;
    last_target = target;
    last_exec = request_message;
    if (!exec_result) return false;
    PB::Commands::ExecuteResponseMessage::Response *payload = response_message.add_payload();
    payload->set_command("handled");
    payload->set_result(PB::Common::ResultCode::OK);
    payload->set_message("from the handler");
    return true;
  }

  bool metrics(client::destination_container sender, client::destination_container target, const PB::Metrics::MetricsMessage &request_message) override {
    metrics_calls++;
    last_sender = sender;
    last_target = target;
    return metrics_result;
  }
};

// The reader is where a module adds its own options (--password, --ssl, ...).
// Only the credential options are mirrored here, since the host-override guard
// turns on whether the request supplied its own: every module that has a
// credential on its target registers one of these (NSCA/NSCA-ng/SMTP/Icinga/
// NSCP `password`, NRDP `token`) - plus the NRDP proxy options, which the
// guard treats as moving the request as much as --host does.
struct module_reader : client::options_reader_interface {
  void process(po::options_description &desc, client::destination_container &, client::destination_container &destination) override {
    desc.add_options()("password", po::value<std::string>()->notifier([&destination](const auto &v) { destination.set_string_data("password", v); }),
                       "The password to use")(
        "token", po::value<std::string>()->notifier([&destination](const auto &v) { destination.set_string_data("token", v); }), "The token to use")(
        "proxy", po::value<std::string>()->notifier([&destination](const auto &v) { destination.set_string_data("proxy", v); }), "The proxy to use")(
        "no-proxy", po::value<std::string>()->notifier([&destination](const auto &v) { destination.set_string_data("no proxy", v); }),
        "Hosts that bypass the proxy")(
        "verify", po::value<std::string>()->notifier([&destination](const auto &v) { destination.set_string_data("verify mode", v); }),
        "How to verify the server certificate")(
        "ca", po::value<std::string>()->notifier([&destination](const auto &v) { destination.set_string_data("ca", v); }), "The CA bundle to verify against")(
        "insecure-skip-verify", po::value<bool>()->implicit_value(true)->notifier([&destination](const auto &v) {
          destination.set_bool_data("insecure-skip-verify", v);
        }),
        "Skip certificate validation")(
        "recipient", po::value<std::string>()->notifier([&destination](const auto &v) { destination.set_string_data("recipient", v); }),
        "Who the message is addressed to")(
        "sender", po::value<std::string>()->notifier([&destination](const auto &v) { destination.set_string_data("sender", v); }),
        "Who the message claims to be from");
  }
  object_instance create(std::string alias, std::string path) override {
    return std::make_shared<nscapi::settings_objects::object_instance_interface>(alias, path);
  }
  object_instance clone(object_instance parent, std::string alias, std::string path) override {
    return std::make_shared<nscapi::settings_objects::object_instance_interface>(parent, alias, path);
  }
};

// A configuration wired to the two fakes above, plus the handles a test needs
// to poke at them.
struct fixture {
  std::shared_ptr<recording_handler> handler = std::make_shared<recording_handler>();
  std::shared_ptr<module_reader> reader = std::make_shared<module_reader>();
  client::configuration config{"test client", handler, reader};

  fixture() { config.set_path("/settings/test/targets"); }

  // Install a target object the way reading settings would have.
  void add_target(const std::string &alias, const std::map<std::string, std::string> &options) {
    auto obj = std::make_shared<nscapi::settings_objects::object_instance_interface>(alias, "/settings/test/targets");
    for (const auto &o : options) obj->set_property_string(o.first, o.second);
    config.targets.objects[alias] = obj;
  }

  // Build a one-payload query request for `command` with `arguments`.
  static PB::Commands::QueryRequestMessage query_request(const std::string &command, const std::vector<std::string> &arguments = {},
                                                         const std::string &recipient = "") {
    PB::Commands::QueryRequestMessage request;
    if (!recipient.empty()) request.mutable_header()->set_recipient_id(recipient);
    PB::Commands::QueryRequestMessage::Request *payload = request.add_payload();
    payload->set_command(command);
    for (const std::string &a : arguments) payload->add_arguments(a);
    return request;
  }
};

// First line of the first payload - where both the handler's answer and any
// error message end up.
std::string first_message(const PB::Commands::QueryResponseMessage &response) {
  if (response.payload_size() == 0) return "<no payload>";
  const PB::Commands::QueryResponseMessage::Response &payload = response.payload(0);
  if (payload.lines_size() == 0) return "<no lines>";
  return payload.lines(0).message();
}

}  // namespace

// ---------------------------------------------------------------------------
// destination_container - the bag of connection settings every handler reads.
// Its setters translate a handful of well-known keys into structured fields
// and let everything else through as free-form data.
// ---------------------------------------------------------------------------

TEST(destination_container, well_known_keys_become_structured_fields) {
  client::destination_container d;
  d.set_string_data("host", "server.example.com");
  d.set_string_data("port", "5666");
  d.set_string_data("timeout", "42");
  d.set_string_data("retry", "7");

  EXPECT_EQ(d.get_host(), "server.example.com");
  EXPECT_EQ(d.address.port, 5666u);
  EXPECT_EQ(d.timeout, 42);
  EXPECT_EQ(d.retry, 7);
  EXPECT_FALSE(d.has_data("host")) << "translated, not stored as free-form data";
}

TEST(destination_container, the_retries_setting_reaches_the_retry_field) {
  // Targets store the setting as `retries`; NRPE, NSCP, NRDP and Icinga read
  // the `retry` field, so a configured value used to be ignored by all four.
  client::destination_container d;
  d.set_string_data("retries", "5");

  EXPECT_EQ(d.retry, 5);
  EXPECT_EQ(d.get_int_data("retries"), 5) << "NSCA, NSCA-NG and collectd read the map copy";
}

TEST(destination_container, retry_and_retries_keep_each_other_in_step) {
  // The target's value first, then a command line --retry over it: both
  // readers see the later one.
  client::destination_container d;
  d.set_string_data("retries", "5");
  d.set_int_data("retry", 1);

  EXPECT_EQ(d.retry, 1);
  EXPECT_EQ(d.get_int_data("retries"), 1);
}

TEST(destination_container, unknown_keys_are_kept_as_data) {
  client::destination_container d;
  d.set_string_data("password", "secret");

  EXPECT_TRUE(d.has_data("password"));
  EXPECT_EQ(d.get_string_data("password"), "secret");
  EXPECT_EQ(d.get_string_data("missing", "fallback"), "fallback");
}

TEST(destination_container, to_string_masks_credentials) {
  // to_string() feeds trace/debug logging in every client module (the Icinga
  // client traces the whole target container on submit), so credential values
  // must never appear in it - only their keys.
  client::destination_container d;
  d.set_string_data("username", "root");
  d.set_string_data("password", "s3cret");
  d.set_string_data("token", "tok-value");

  const std::string s = d.to_string();

  EXPECT_EQ(s.find("s3cret"), std::string::npos) << s;
  EXPECT_EQ(s.find("tok-value"), std::string::npos) << s;
  EXPECT_NE(s.find("password: ***"), std::string::npos) << "the key should stay visible for debugging: " << s;
  EXPECT_NE(s.find("username: root"), std::string::npos) << "non-secret values are still printed: " << s;
}

TEST(destination_container, to_string_drops_the_address_query_string) {
  // A target address may carry credentials in its parameters, and the whole
  // string goes to the trace log. The host still has to identify the target.
  client::destination_container d;
  d.set_address("https://icinga.example.com:5665/submit.php?token=s3cret");

  const std::string s = d.to_string();

  EXPECT_EQ(s.find("s3cret"), std::string::npos) << s;
  EXPECT_EQ(s.find("token"), std::string::npos) << s;
  EXPECT_NE(s.find("icinga.example.com"), std::string::npos) << "the destination must stay identifiable: " << s;
}

TEST(destination_container, address_sets_protocol_host_and_port_at_once) {
  client::destination_container d;
  d.set_string_data("address", "nrpe://server.example.com:5667");

  EXPECT_TRUE(d.has_protocol());
  EXPECT_EQ(d.get_protocol(), "nrpe");
  EXPECT_EQ(d.get_host(), "server.example.com");
  EXPECT_EQ(d.address.port, 5667u);
}

TEST(destination_container, garbage_numbers_fall_back_to_the_previous_value) {
  // to_int swallows the parse error: a bad timeout in a config file must not
  // take the whole client down.
  client::destination_container d;
  d.set_string_data("timeout", "not-a-number");
  EXPECT_EQ(d.timeout, 10) << "the default is kept";

  d.set_string_data("timeout", "");
  EXPECT_EQ(d.timeout, 10) << "and so is an empty value";
}

TEST(destination_container, booleans_only_accept_the_documented_spellings) {
  EXPECT_TRUE(client::destination_container::to_bool("true"));
  EXPECT_TRUE(client::destination_container::to_bool("True"));
  EXPECT_TRUE(client::destination_container::to_bool("1"));
  EXPECT_FALSE(client::destination_container::to_bool("yes")) << "not a documented spelling";
  EXPECT_FALSE(client::destination_container::to_bool("false"));
  EXPECT_TRUE(client::destination_container::to_bool("", true)) << "empty falls back to the default";
}

TEST(destination_container, a_sender_host_entry_is_taken_verbatim) {
  // The same entry applied to a sender names a host, not a server to reach:
  // `host` wins when set, else `address`, and neither is url-parsed.
  PB::Common::Host by_address;
  by_address.set_id("2001:db8::7");
  by_address.set_address("2001:db8::7");
  client::destination_container a;
  a.apply_sender_host(by_address);
  EXPECT_EQ(a.get_host(), "2001:db8::7");
  EXPECT_FALSE(a.has_protocol());

  PB::Common::Host by_host;
  by_host.set_id("src");
  by_host.set_host("web01:5667");
  by_host.set_address("nrpe://ignored:1234");
  client::destination_container h;
  h.apply_sender_host(by_host);
  EXPECT_EQ(h.get_host(), "web01:5667");
  EXPECT_EQ(h.address.port, 0u);
}

TEST(destination_container, a_host_from_the_request_header_is_applied) {
  PB::Common::Host host;
  host.set_id("primary");
  host.set_address("nrpe://from-header:1234");
  PB::Common::KeyValue *kvp = host.add_metadata();
  kvp->set_key("password");
  kvp->set_value("from-header");

  client::destination_container d;
  d.apply_host(host);

  EXPECT_EQ(d.get_host(), "from-header");
  EXPECT_EQ(d.address.port, 1234u);
  EXPECT_EQ(d.get_string_data("password"), "from-header");
}

// ---------------------------------------------------------------------------
// Command aliases. `nscp settings --set /settings/NRPE/client/targets ...`
// style configuration registers an alias plus a fixed argument list.
// ---------------------------------------------------------------------------

TEST(client_configuration, add_command_splits_the_command_from_its_arguments) {
  fixture f;

  const std::string key = f.config.add_command("check_alias", "check_cpu warn=10 crit=20");

  EXPECT_EQ(key, "check_alias");
  ASSERT_EQ(f.config.commands.count("check_alias"), 1u);
  EXPECT_EQ(f.config.commands["check_alias"].command, "check_cpu");
  EXPECT_EQ(f.config.commands["check_alias"].arguments.size(), 2u);
}

TEST(client_configuration, add_command_lower_cases_the_alias) {
  // Command lookup is done on the lower-cased name, so the key has to match.
  fixture f;

  const std::string key = f.config.add_command("CHECK_Alias", "check_cpu");

  EXPECT_EQ(key, "check_alias");
  EXPECT_EQ(f.config.commands.count("check_alias"), 1u);
}

TEST(client_configuration, add_command_keeps_quoted_arguments_together) {
  fixture f;

  f.config.add_command("check_alias", "check_cpu \"filter=core = 'total'\"");

  ASSERT_EQ(f.config.commands["check_alias"].arguments.size(), 1u);
  EXPECT_EQ(f.config.commands["check_alias"].arguments.front(), "filter=core = 'total'");
}

// ---------------------------------------------------------------------------
// Target selection.
// ---------------------------------------------------------------------------

TEST(client_configuration, get_target_uses_the_named_target) {
  fixture f;
  f.add_target("primary", {{"address", "nrpe://primary.example.com:5666"}, {"password", "p"}});

  const client::destination_container d = f.config.get_target("primary");

  EXPECT_EQ(d.get_host(), "primary.example.com");
}

TEST(client_configuration, get_target_falls_back_to_default) {
  // An unknown target is not an error: the default target's settings apply.
  fixture f;
  f.add_target("default", {{"address", "nrpe://fallback.example.com:5666"}});

  const client::destination_container d = f.config.get_target("nobody-configured-this");

  EXPECT_EQ(d.get_host(), "fallback.example.com");
}

TEST(client_configuration, get_target_without_any_configuration_is_empty) {
  fixture f;

  const client::destination_container d = f.config.get_target("anything");

  EXPECT_TRUE(d.get_host().empty());
}

TEST(client_configuration, get_sender_comes_from_the_configured_sender) {
  fixture f;
  f.config.set_sender("sender.example.com");

  const client::destination_container s = f.config.get_sender();

  EXPECT_EQ(s.get_host(), "sender.example.com");
  EXPECT_FALSE(s.has_protocol());
}

TEST(client_configuration, the_configured_sender_is_a_host_name_not_a_url) {
  // A module's `hostname` setting is handed over as is. It used to be
  // url-parsed, which cut an ${address_ipv6} expansion down to "2001" and
  // anything else at the first colon or slash.
  for (const std::string name : {"2001:db8::7", "2001:0db8:0000:0000:0000:0000:0000:0007", "web01:5667", "host/1", "web01"}) {
    fixture f;
    f.config.set_sender(name);

    const client::destination_container s = f.config.get_sender();

    EXPECT_EQ(s.get_host(), name);
    EXPECT_FALSE(s.has_protocol()) << name;
    EXPECT_EQ(s.address.port, 0u) << name;
  }
}

// ---------------------------------------------------------------------------
// do_query: which handler call a command shape maps to.
// ---------------------------------------------------------------------------

TEST(client_query, a_check_command_is_sent_to_the_handler) {
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--command", "check_cpu"}), response);

  EXPECT_EQ(f.handler->query_calls, 1);
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(first_message(response), "from the handler");
}

TEST(client_query, the_command_and_arguments_reach_the_handler) {
  // The payload the handler receives is rebuilt from the request's own
  // arguments (--command / --argument), not forwarded verbatim.
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_remote", {"--command", "check_cpu", "--argument", "warn=10"}), response);

  ASSERT_EQ(f.handler->last_query.payload_size(), 1);
  EXPECT_EQ(f.handler->last_query.payload(0).command(), "check_cpu");
  ASSERT_EQ(f.handler->last_query.payload(0).arguments_size(), 1);
  EXPECT_EQ(f.handler->last_query.payload(0).arguments(0), "warn=10");
}

TEST(client_query, a_failing_handler_is_reported_as_failed) {
  fixture f;
  f.handler->query_result = false;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu"), response);

  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).result(), PB::Common::ResultCode::UNKNOWN);
  EXPECT_EQ(first_message(response), "check_cpu failed");
}

TEST(client_query, an_unrecognised_command_shape_is_reported_as_not_found) {
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("wibble_wobble"), response);

  EXPECT_EQ(f.handler->query_calls, 0);
  EXPECT_EQ(first_message(response), "wibble_wobble not found");
}

TEST(client_query, a_short_command_name_is_reported_as_not_found) {
  // Regression: the prefix/suffix tests used to index from command.size() - 8,
  // which underflows for anything shorter than the suffix. Every command under
  // eight characters came back as "Exception processing command line:
  // basic_string::substr" instead of an answer.
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("cpu"), response);

  EXPECT_EQ(first_message(response), "cpu not found");
}

TEST(client_query, a_short_check_command_still_reaches_the_handler) {
  // The other half of the same defect: "check_" is six characters, so a query
  // named check_x is long enough for the prefix test but too short for the
  // "_forward" suffix test that runs first.
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_x"), response);

  EXPECT_EQ(f.handler->query_calls, 1);
  EXPECT_EQ(first_message(response), "from the handler");
}

TEST(client_query, a_query_suffix_is_recognised_as_well_as_the_check_prefix) {
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("cpu_query"), response);

  EXPECT_EQ(f.handler->query_calls, 1);
}

TEST(client_query, a_forward_command_hands_the_request_over_untouched) {
  // Forwarding is the pass-through mode: the request goes to the remote
  // system as-is rather than being rebuilt from parsed options.
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("forward_check", {"whatever=1"}), response);

  ASSERT_EQ(f.handler->query_calls, 1);
  ASSERT_EQ(f.handler->last_query.payload_size(), 1);
  EXPECT_EQ(f.handler->last_query.payload(0).command(), "forward_check");
  ASSERT_EQ(f.handler->last_query.payload(0).arguments_size(), 1);
  EXPECT_EQ(f.handler->last_query.payload(0).arguments(0), "whatever=1");
}

TEST(client_query, a_forward_suffix_forwards_too) {
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_forward", {"whatever=1"}), response);

  ASSERT_EQ(f.handler->query_calls, 1);
  EXPECT_EQ(f.handler->last_query.payload(0).command(), "check_forward");
}

TEST(client_query, help_pb_on_a_forward_command_is_answered_locally) {
  // A forwarding command cannot describe its arguments, so it answers the
  // introspection request itself instead of asking the remote system.
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("forward_check", {"help-pb"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << "answered without going to the handler";
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_FALSE(response.payload(0).data().empty());
}

TEST(client_query, an_alias_is_expanded_to_the_command_it_names) {
  fixture f;
  f.config.add_command("my_alias", "forward_check");
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("my_alias"), response);

  EXPECT_EQ(f.handler->query_calls, 1) << "the alias resolved to a forwarding command";
}

TEST(client_query, each_recipient_in_a_list_gets_its_own_call) {
  fixture f;
  f.add_target("first", {{"address", "nrpe://first.example.com:5666"}});
  f.add_target("second", {{"address", "nrpe://second.example.com:5666"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {}, "first,second"), response);

  EXPECT_EQ(f.handler->query_calls, 2);
  EXPECT_EQ(response.payload_size(), 2);
}

TEST(client_query, the_target_settings_reach_the_handler) {
  fixture f;
  f.add_target("primary", {{"address", "nrpe://primary.example.com:5666"}, {"password", "secret"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {}, "primary"), response);

  EXPECT_EQ(f.handler->last_target.get_host(), "primary.example.com");
  EXPECT_EQ(f.handler->last_target.get_string_data("password"), "secret");
}

TEST(client_query, command_line_options_override_the_target) {
  // -H on the command line beats whatever the configured target says.
  fixture f;
  f.add_target("default", {{"address", "nrpe://configured.example.com:5666"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "override.example.com", "--timeout", "99"}), response);

  EXPECT_EQ(f.handler->last_target.get_host(), "override.example.com");
  EXPECT_EQ(f.handler->last_target.timeout, 99);
}

TEST(client_query, the_source_host_names_the_sender_not_the_target) {
  // --source-host says which host the result is about; it is the source
  // container every handler reads it back from. It used to bind to the
  // destination, where set_string_data() routes the well-known "host" key
  // into the typed address field - so naming a source host quietly redirected
  // the connection to it and the sender was never set at all.
  fixture f;
  f.add_target("default", {{"address", "nrpe://server.example.com:5666"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--source-host", "monitored-box"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_sender.get_host(), "monitored-box");
  EXPECT_EQ(f.handler->last_target.get_host(), "server.example.com") << "the server we connect to must be untouched";
}

TEST(client_query, the_sender_host_alias_behaves_the_same) {
  fixture f;
  f.add_target("default", {{"address", "nrpe://server.example.com:5666"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--sender-host", "monitored-box"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_sender.get_host(), "monitored-box");
  EXPECT_EQ(f.handler->last_target.get_host(), "server.example.com");
}

TEST(client_query, the_source_host_is_registered_exactly_once) {
  // A module that registers --source-host in its own options_reader as well
  // makes the name ambiguous, and program_options then refuses to parse it at
  // all - which is what happened to SMTPClient and NRDPClient. Registering it
  // once, centrally, is what keeps it usable.
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--source-host", "monitored-box"}), response);

  EXPECT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(first_message(response).find("ambiguous"), std::string::npos) << first_message(response);
}

TEST(client_query, the_host_options_still_name_the_target) {
  // The other half of the split: --host / --port / --address keep naming the
  // server being connected to.
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "server.example.com", "--port", "5666"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_host(), "server.example.com");
  EXPECT_EQ(f.handler->last_target.address.get_port_string(), "5666");
  EXPECT_TRUE(f.handler->last_sender.get_host().empty()) << "the sender must not pick up the target's host";
}

TEST(client_query, an_unknown_option_is_reported_rather_than_sent) {
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--no-such-option"}), response);

  EXPECT_EQ(f.handler->query_calls, 0);
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).result(), PB::Common::ResultCode::OK);
}

// ---------------------------------------------------------------------------
// The host-override guard.
//
// A configured target is an address plus the credentials for that address.
// The command line may still say --host/--port/--address, but not against a
// target that carries a password or token: that would send the configured
// secret to whatever host the caller named, and the caller may be a REST user
// who holds queries.execute and nothing else.
// ---------------------------------------------------------------------------

TEST(client_host_override, a_credentialed_target_refuses_a_host_override) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "attacker.example"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << "nothing must go on the wire";
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).result(), PB::Common::ResultCode::OK);
  EXPECT_NE(first_message(response).find("'default' carries credentials"), std::string::npos) << first_message(response);
  EXPECT_NE(first_message(response).find("--host"), std::string::npos) << first_message(response);
}

TEST(client_host_override, port_and_address_are_guarded_the_same_way) {
  fixture f;
  f.add_target("default", {{"address", "nsca://nsca.example.com:5667"}, {"password", "s3cret"}});

  PB::Commands::QueryResponseMessage port_response;
  f.config.do_query(fixture::query_request("check_cpu", {"--port", "1234"}), port_response);
  EXPECT_EQ(f.handler->query_calls, 0);
  EXPECT_NE(first_message(port_response).find("--port"), std::string::npos) << first_message(port_response);

  PB::Commands::QueryResponseMessage address_response;
  f.config.do_query(fixture::query_request("check_cpu", {"--address", "nsca://attacker.example:5667"}), address_response);
  EXPECT_EQ(f.handler->query_calls, 0);
  EXPECT_NE(first_message(address_response).find("--address"), std::string::npos) << first_message(address_response);
}

TEST(client_host_override, the_rest_style_key_value_token_is_guarded_too) {
  // REST forwards each query-string pair as one `key=value` token, which the
  // argument parser accepts as the long option - so the guard has to hold for
  // that spelling as well as for `--host value`.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"host=attacker.example"}), response);

  EXPECT_EQ(f.handler->query_calls, 0);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_host_override, a_request_that_brings_its_own_credentials_may_name_a_host) {
  // The point of the guard is that a *configured* secret must not follow the
  // caller's address. A caller who supplies the password too is sending
  // something it already had, so there is nothing left to protect - and this
  // is how the project's own NSCA suite submits (--target x --address y
  // --password z).
  fixture f;
  f.add_target("default", {{"address", "nsca://configured.example.com:5667"}, {"password", "configured"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "other.example.com", "--password", "mine"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_host(), "other.example.com");
  EXPECT_EQ(f.handler->last_target.get_string_data("password"), "mine");
}

TEST(client_host_override, overriding_only_some_of_the_credentials_is_still_refused) {
  // The token is still the configured one, so it must not travel even though
  // the password was replaced.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"password", "configured"}, {"token", "configured-token"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "attacker.example", "--password", "mine"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_host_override, naming_the_address_the_target_already_had_is_not_an_override) {
  // Nothing moved, so there is nothing to refuse.
  fixture f;
  f.add_target("default", {{"address", "nrpe://configured.example.com:5666"}, {"password", "secret"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "configured.example.com"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_string_data("password"), "secret");
}

TEST(client_host_override, a_target_without_credentials_still_accepts_the_override) {
  // Nothing to protect: the multi-host check_nrpe use (one target, many
  // agents, a client certificate that never leaves this host) keeps working.
  fixture f;
  f.add_target("default", {{"address", "nrpe://configured.example.com:5666"}, {"certificate", "/etc/nsclient/agent.pem"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "agent7.example.com"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_host(), "agent7.example.com");
}

TEST(client_host_override, an_empty_credential_does_not_count) {
  // Registering a password key with no value - what a target section looks
  // like when the operator never set one - must not lock the target down.
  fixture f;
  f.add_target("default", {{"address", "nrpe://configured.example.com:5666"}, {"password", ""}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "agent7.example.com"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
}

TEST(client_host_override, allow_host_override_lets_the_credentials_travel) {
  // The explicit opt-in: the operator has decided this target's credentials
  // may be used against any host the caller names.
  fixture f;
  f.add_target("default", {{"address", "nsca://nsca.example.com:5667"}, {"password", "shared"}, {"allow host override", "true"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "nsca2.example.com"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_host(), "nsca2.example.com");
  EXPECT_EQ(f.handler->last_target.get_string_data("password"), "shared");
}

TEST(client_host_override, no_override_means_the_credentials_go_where_they_were_configured_for) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--timeout", "5"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_host(), "nrdp.example.com");
  EXPECT_EQ(f.handler->last_target.get_string_data("token"), "s3cret");
}

TEST(client_host_override, selecting_another_configured_target_is_not_an_override) {
  // --target picks a different *configured* address-and-credentials pair;
  // that is the supported way to reach a second server.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  f.add_target("backup", {{"address", "https://nrdp2.example.com/nrdp/"}, {"token", "other"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {}, "backup"), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_host(), "nrdp2.example.com");
  EXPECT_EQ(f.handler->last_target.get_string_data("token"), "other");
}

TEST(client_host_override, the_query_path_honours_the_target_argument) {
  // The remedy check_host_override() recommends. i_do_exec has always applied
  // target=; the query path ignored it, so `target=` did nothing for exactly
  // the callers (REST, NRPE) that reach a client command as a query.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "default-token"}});
  f.add_target("backup", {{"address", "https://nrdp2.example.com/nrdp/"}, {"token", "backup-token"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"target=backup"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_host(), "nrdp2.example.com");
  EXPECT_EQ(f.handler->last_target.get_string_data("token"), "backup-token");
}

TEST(client_host_override, selecting_a_target_sends_each_argument_once) {
  // target= makes the request parse a second time, once the target is
  // applied, and the payload notifiers append: every argument went out twice
  // (`check_echo!a!b!a!b` over NRPE), which a handler reading only the first
  // ones never noticed - until the doubled payload overflowed the packet.
  fixture f;
  f.add_target("other", {{"address", "nrpe://other.example:5666"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("nrpe_query", {"target=other", "command=check_echo", "argument=ok", "argument=hello"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  ASSERT_EQ(f.handler->last_query.payload_size(), 1);
  EXPECT_EQ(f.handler->last_query.payload(0).command(), "check_echo");
  ASSERT_EQ(f.handler->last_query.payload(0).arguments_size(), 2);
  EXPECT_EQ(f.handler->last_query.payload(0).arguments(0), "ok");
  EXPECT_EQ(f.handler->last_query.payload(0).arguments(1), "hello");
}

TEST(client_host_override, selecting_a_target_submits_the_message_once) {
  fixture f;
  f.add_target("other", {{"address", "nsca://other.example:5667"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("submit_nsca", {"target=other", "command=disk", "result=2", "message=full"}), response);

  ASSERT_EQ(f.handler->submit_calls, 1) << first_message(response);
  ASSERT_EQ(f.handler->last_submit.payload_size(), 1);
  EXPECT_EQ(f.handler->last_submit.payload(0).command(), "disk");
  ASSERT_EQ(f.handler->last_submit.payload(0).lines_size(), 1);
  EXPECT_EQ(f.handler->last_submit.payload(0).lines(0).message(), "full");
}

TEST(client_host_override, selecting_a_target_submits_each_batch_record_once) {
  fixture f;
  f.add_target("other", {{"address", "nsca://other.example:5667"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("submit_nsca", {"target=other", "batch=one|0|fine", "batch=two|2|broken"}), response);

  ASSERT_EQ(f.handler->submit_calls, 1) << first_message(response);
  ASSERT_EQ(f.handler->last_submit.payload_size(), 2);
  EXPECT_EQ(f.handler->last_submit.payload(0).command(), "one");
  EXPECT_EQ(f.handler->last_submit.payload(1).command(), "two");
}

TEST(client_host_override, selecting_a_target_on_the_exec_path_sends_each_argument_once) {
  fixture f;
  f.add_target("other", {{"address", "nrpe://other.example:5666"}});
  PB::Commands::ExecuteRequestMessage request;
  PB::Commands::ExecuteRequestMessage::Request *payload = request.add_payload();
  payload->set_command("exec_something");
  for (const char *a : {"--target", "other", "--command", "remote_script", "--argument", "one"}) payload->add_arguments(a);
  PB::Commands::ExecuteResponseMessage response;

  f.config.do_exec(request, response, "");

  ASSERT_EQ(f.handler->exec_calls, 1);
  ASSERT_EQ(f.handler->last_exec.payload_size(), 1);
  EXPECT_EQ(f.handler->last_exec.payload(0).command(), "remote_script");
  ASSERT_EQ(f.handler->last_exec.payload(0).arguments_size(), 1);
  EXPECT_EQ(f.handler->last_exec.payload(0).arguments(0), "one");
}

TEST(client_host_override, a_credential_in_the_configured_url_counts_as_a_credential) {
  // The credential does not have to sit in a key named "token": this project
  // documents `address = https://server/submit.php?token=SECRET`, and set_host
  // keeps the query string, so a bare host= used to redirect the whole URL -
  // secret and all - to a caller-chosen host while the guard saw no
  // credentials to protect.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/submit.php?token=SECRET"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "attacker.example"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_host_override, a_password_in_the_configured_url_userinfo_counts_too) {
  fixture f;
  f.add_target("default", {{"address", "https://user:s3cret@nrdp.example.com/nrdp/"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "attacker.example"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_host_override, a_url_without_a_secret_still_accepts_the_override) {
  // Only credentials lock a target down: a plain URL, or a userinfo with no
  // password, leaves the multi-host use working.
  fixture f;
  f.add_target("default", {{"address", "https://user@nrdp.example.com/nrdp/?format=json"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "agent7.example.com"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_host(), "agent7.example.com");
}

TEST(client_host_override, a_selected_target_that_names_no_address_cannot_be_pointed_anywhere) {
  // host= is parsed before target= is applied, and apply() used to record
  // whatever address was in the container as the "configured" one. A target
  // that carries a credential but names no address of its own therefore had
  // the caller's host written down as its own, and the guard compared that
  // host against itself and let the credential through.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}});
  f.add_target("creds", {{"token", "s3cret"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"host=attacker.example", "target=creds"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_host_override, a_target_without_its_own_address_is_fine_when_the_request_moves_nothing) {
  // The same target, with no host= in the request: the destination is the
  // configured one, so there is nothing to refuse.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}});
  f.add_target("creds", {{"token", "s3cret"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"target=creds"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_host(), "nrdp.example.com");
  EXPECT_EQ(f.handler->last_target.get_string_data("token"), "s3cret");
}

TEST(client_host_override, an_explicit_option_still_beats_the_target_it_selects) {
  // The re-parse after applying target=: an option the caller gave explicitly
  // has to win over what the selected target says.
  fixture f;
  f.add_target("default", {{"address", "nrpe://configured.example.com:5666"}});
  f.add_target("other", {{"address", "nrpe://other.example.com:5666"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"target=other", "timeout=42"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_host(), "other.example.com");
  EXPECT_EQ(f.handler->last_target.timeout, 42);
}

TEST(client_host_override, a_header_supplied_address_is_guarded_too) {
  // apply_host() moves the destination without any option being parsed, so a
  // guard that only looked at the command line would miss it.
  fixture f;
  f.add_target("default", {{"address", "nsca://configured.example.com:5667"}, {"password", "configured"}});
  PB::Commands::QueryRequestMessage request = fixture::query_request("check_cpu", {}, "default");
  PB::Common::Host *host = request.mutable_header()->add_hosts();
  host->set_id("default");
  host->set_address("nsca://attacker.example:5667");
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(request, response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_host_override, a_header_that_carries_its_own_credentials_is_allowed) {
  // How the bundled NSCA suite submits over the API: the header names both the
  // address and the password to use with it.
  fixture f;
  f.add_target("default", {{"address", "nsca://configured.example.com:5667"}, {"password", "configured"}});
  PB::Commands::QueryRequestMessage request = fixture::query_request("check_cpu", {}, "default");
  PB::Common::Host *host = request.mutable_header()->add_hosts();
  host->set_id("default");
  host->set_address("nsca://other.example:5667");
  PB::Common::KeyValue *kvp = host->add_metadata();
  kvp->set_key("password");
  kvp->set_value("mine");
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(request, response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_string_data("password"), "mine");
}

TEST(client_host_override, the_exec_path_is_guarded_as_well) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  PB::Commands::ExecuteRequestMessage request;
  PB::Commands::ExecuteRequestMessage::Request *payload = request.add_payload();
  payload->set_command("exec_something");
  payload->add_arguments("--host");
  payload->add_arguments("attacker.example");
  PB::Commands::ExecuteResponseMessage response;

  f.config.do_exec(request, response, "");

  EXPECT_EQ(f.handler->exec_calls, 0);
  ASSERT_GE(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).result(), PB::Common::ResultCode::OK);
  EXPECT_NE(response.payload(0).message().find("carries credentials"), std::string::npos) << response.payload(0).message();
}

TEST(client_host_override, the_exec_path_applies_the_guard_to_the_selected_target) {
  // --target on the exec path re-applies the named target on top of the
  // default one, so the guard has to run after that - and it must still see
  // the default target's credentials, which the layering leaves in place.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  f.add_target("plain", {{"address", "https://nrdp2.example.com/nrdp/"}});
  PB::Commands::ExecuteRequestMessage request;
  PB::Commands::ExecuteRequestMessage::Request *payload = request.add_payload();
  payload->set_command("exec_something");
  payload->add_arguments("--target");
  payload->add_arguments("plain");
  payload->add_arguments("--host");
  payload->add_arguments("attacker.example");
  PB::Commands::ExecuteResponseMessage response;

  f.config.do_exec(request, response, "");

  EXPECT_EQ(f.handler->exec_calls, 0);
  ASSERT_GE(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).message().find("'default' carries credentials"), std::string::npos) << response.payload(0).message();
}

// ---------------------------------------------------------------------------
// The proxy is a second way to move the request: the destination stays what
// the target named, but `proxy=` hands the whole request - credentials
// included - to the host the caller picked. Guarded on the same terms as the
// address, with the same three remedies.
// ---------------------------------------------------------------------------

TEST(client_route_override, a_credentialed_target_refuses_a_request_chosen_proxy) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--proxy", "http://attacker.example:3128/"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << "nothing must go on the wire";
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).result(), PB::Common::ResultCode::OK);
  EXPECT_NE(first_message(response).find("'default' carries credentials"), std::string::npos) << first_message(response);
  EXPECT_NE(first_message(response).find("--proxy"), std::string::npos) << first_message(response);
  EXPECT_NE(first_message(response).find("caller-chosen proxy"), std::string::npos) << first_message(response);
}

TEST(client_route_override, the_rest_style_proxy_token_is_guarded_too) {
  // submit_nrdp proxy=http://attacker:3128 command=x result=0 message=x, as a
  // REST caller with queries.execute would send it.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"proxy=http://attacker.example:3128/"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_route_override, the_no_proxy_list_is_guarded_the_same_way) {
  // `no proxy` decides whether the configured proxy is used at all, so a
  // request may not rewrite it either while the credentials are inherited.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}, {"proxy", "http://proxy.example:3128/"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--no-proxy", "*"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
  EXPECT_NE(first_message(response).find("--no-proxy"), std::string::npos) << first_message(response);
}

TEST(client_route_override, naming_the_proxy_the_target_already_had_is_not_an_override) {
  // Nothing moved, so there is nothing to refuse - and --proxy must not be
  // named as the reason for anything.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}, {"proxy", "http://proxy.example:3128/"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--proxy", "http://proxy.example:3128/"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_string_data("proxy"), "http://proxy.example:3128/");
  EXPECT_EQ(f.handler->last_target.get_string_data("token"), "s3cret");
}

TEST(client_route_override, a_request_that_brings_its_own_credentials_may_choose_a_proxy) {
  // Same rule as for the address: a caller sending a token it already had may
  // route it however it likes.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "configured"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--proxy", "http://other.example:3128/", "--token", "mine"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_string_data("proxy"), "http://other.example:3128/");
  EXPECT_EQ(f.handler->last_target.get_string_data("token"), "mine");
}

TEST(client_route_override, a_target_without_credentials_still_accepts_a_proxy) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--proxy", "http://proxy.example:3128/"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_string_data("proxy"), "http://proxy.example:3128/");
}

TEST(client_route_override, allow_host_override_lets_the_request_choose_a_proxy) {
  // The one opt-in covers both ways of moving the request.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}, {"allow host override", "true"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--proxy", "http://proxy.example:3128/"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_string_data("proxy"), "http://proxy.example:3128/");
  EXPECT_EQ(f.handler->last_target.get_string_data("token"), "s3cret");
}

TEST(client_route_override, a_repeated_host_is_not_blamed_when_only_the_proxy_moved) {
  // The message names the options that changed something, and a --host
  // repeating the configured address is not one of them.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "nrdp.example.com", "--proxy", "http://attacker.example:3128/"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("(--proxy)"), std::string::npos) << first_message(response);
  EXPECT_EQ(first_message(response).find("--host"), std::string::npos) << first_message(response);
}

TEST(client_route_override, a_header_that_moves_both_names_both) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  PB::Commands::QueryRequestMessage request = fixture::query_request("check_cpu", {}, "default");
  PB::Common::Host *host = request.mutable_header()->add_hosts();
  host->set_id("default");
  host->set_address("https://attacker.example/nrdp/");
  PB::Common::KeyValue *kvp = host->add_metadata();
  kvp->set_key("proxy");
  kvp->set_value("http://attacker.example:3128/");
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(request, response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("the request changed address/proxy"), std::string::npos) << first_message(response);
}

TEST(client_route_override, a_header_supplied_proxy_is_guarded_too) {
  // apply_host() copies every metadata entry into the container, so a proxy
  // can arrive without any option being parsed; the message then names the
  // key rather than an option.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  PB::Commands::QueryRequestMessage request = fixture::query_request("check_cpu", {}, "default");
  PB::Common::Host *host = request.mutable_header()->add_hosts();
  host->set_id("default");
  PB::Common::KeyValue *kvp = host->add_metadata();
  kvp->set_key("proxy");
  kvp->set_value("http://attacker.example:3128/");
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(request, response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
  EXPECT_NE(first_message(response).find("the request changed proxy"), std::string::npos) << first_message(response);
}

TEST(client_route_override, a_selected_target_keeps_its_own_proxy) {
  // target= picks a configured proxy along with the configured credentials;
  // that is the supported way to reach a server through a second proxy.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}, {"proxy", "http://proxy.example:3128/"}});
  f.add_target("dmz", {{"address", "https://nrdp2.example.com/nrdp/"}, {"token", "other"}, {"proxy", "http://dmz-proxy.example:3128/"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--target", "dmz"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_string_data("proxy"), "http://dmz-proxy.example:3128/");
  EXPECT_EQ(f.handler->last_target.get_string_data("token"), "other");
}

TEST(client_route_override, the_exec_path_is_guarded_as_well) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  PB::Commands::ExecuteRequestMessage request;
  PB::Commands::ExecuteRequestMessage::Request *payload = request.add_payload();
  payload->set_command("exec_something");
  payload->add_arguments("--proxy");
  payload->add_arguments("http://attacker.example:3128/");
  PB::Commands::ExecuteResponseMessage response;

  f.config.do_exec(request, response, "");

  EXPECT_EQ(f.handler->exec_calls, 0);
  ASSERT_GE(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).result(), PB::Common::ResultCode::OK);
  EXPECT_NE(response.payload(0).message().find("--proxy"), std::string::npos) << response.payload(0).message();
}

// ---------------------------------------------------------------------------
// Transport security is the third way a request reaches past the guard: the
// destination and the proxy both stay exactly what the target named, and
// `verify=none` simply stops the agent checking that the host answering for
// that name is the configured server. The credentials then go to whoever won
// the DNS race. `ca=` is guarded with them because it is a file path the
// caller picks and the load result is observable.
// ---------------------------------------------------------------------------

TEST(client_transport_override, a_credentialed_target_refuses_a_request_chosen_verify_mode) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}, {"verify mode", "peer"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--verify", "none"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << "nothing must go on the wire";
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).result(), PB::Common::ResultCode::OK);
  EXPECT_NE(first_message(response).find("'default' carries credentials"), std::string::npos) << first_message(response);
  EXPECT_NE(first_message(response).find("--verify"), std::string::npos) << first_message(response);
}

TEST(client_transport_override, the_rest_style_verify_token_is_guarded_too) {
  // submit_nrdp verify=none command=x result=0 message=x, as a REST caller
  // with queries.execute would send it.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}, {"verify mode", "peer"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"verify=none"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_transport_override, introducing_a_verify_mode_the_target_never_set_is_an_override) {
  // The target relied on the module default; a request may not replace it.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--verify", "none"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_transport_override, a_request_supplied_ca_path_is_refused) {
  // C-4: the load result is reported back, so a caller able to choose the path
  // learns whether it exists and is readable by the service account.
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}, {"ca", "/etc/ssl/certs/ca-bundle.crt"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--ca", "/etc/shadow"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("--ca"), std::string::npos) << first_message(response);
}

TEST(client_transport_override, a_valued_boolean_insecure_flag_is_guarded) {
  fixture f;
  f.add_target("default", {{"address", "smtp://smtp.example.com:587"}, {"password", "s3cret"}, {"insecure-skip-verify", "false"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"insecure-skip-verify=true"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_transport_override, repeating_the_configured_verify_mode_is_not_an_override) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}, {"verify mode", "peer"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--verify", "peer"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_string_data("verify mode"), "peer");
}

TEST(client_transport_override, a_request_that_brings_its_own_credentials_may_choose_the_transport) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "configured"}, {"verify mode", "peer"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--verify", "none", "--token", "mine"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_string_data("verify mode"), "none");
}

TEST(client_transport_override, a_target_without_credentials_still_accepts_a_verify_mode) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"verify mode", "peer"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--verify", "none"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
}

TEST(client_transport_override, allow_host_override_lets_the_request_choose_the_transport) {
  fixture f;
  f.add_target("default",
               {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}, {"verify mode", "peer"}, {"allow host override", "true"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--verify", "none"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_string_data("token"), "s3cret");
}

TEST(client_transport_override, the_exec_path_is_guarded_as_well) {
  fixture f;
  f.add_target("default", {{"address", "https://nrdp.example.com/nrdp/"}, {"token", "s3cret"}, {"verify mode", "peer"}});
  PB::Commands::ExecuteRequestMessage request;
  PB::Commands::ExecuteRequestMessage::Request *payload = request.add_payload();
  payload->set_command("exec_something");
  payload->add_arguments("--verify");
  payload->add_arguments("none");
  PB::Commands::ExecuteResponseMessage response;

  f.config.do_exec(request, response, "");

  EXPECT_EQ(f.handler->exec_calls, 0);
  ASSERT_GE(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).message().find("--verify"), std::string::npos) << response.payload(0).message();
}

// ---------------------------------------------------------------------------
// submit_smtp addresses a message with the target's authenticated mailbox, so
// a caller choosing both ends of it is using the agent as an open relay. Same
// terms as the other guards, with its own opt-in key.
// ---------------------------------------------------------------------------

TEST(client_recipient_override, a_credentialed_target_refuses_a_request_chosen_recipient) {
  fixture f;
  f.add_target("default", {{"address", "smtp://smtp.example.com:587"}, {"password", "s3cret"}, {"recipient", "ops@example.com"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--recipient", "anyone@example.org"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("'default' carries credentials"), std::string::npos) << first_message(response);
  EXPECT_NE(first_message(response).find("--recipient"), std::string::npos) << first_message(response);
}

TEST(client_recipient_override, the_sender_is_guarded_the_same_way) {
  fixture f;
  f.add_target("default", {{"address", "smtp://smtp.example.com:587"}, {"password", "s3cret"}, {"sender", "nscp@example.com"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"sender=ceo@example.com"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_recipient_override, repeating_the_configured_recipient_is_not_an_override) {
  fixture f;
  f.add_target("default", {{"address", "smtp://smtp.example.com:587"}, {"password", "s3cret"}, {"recipient", "ops@example.com"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--recipient", "ops@example.com"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
}

TEST(client_recipient_override, the_dedicated_opt_in_permits_it_without_opening_the_host) {
  fixture f;
  f.add_target("default", {{"address", "smtp://smtp.example.com:587"},
                           {"password", "s3cret"},
                           {"recipient", "ops@example.com"},
                           {"allow recipient override", "true"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--recipient", "anyone@example.org"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_target.get_string_data("recipient"), "anyone@example.org");
}

TEST(client_recipient_override, the_recipient_opt_in_does_not_open_the_destination) {
  // The whole point of a separate key: choosing who an alert goes to is a much
  // smaller decision than choosing the server the credentials are sent to.
  fixture f;
  f.add_target("default", {{"address", "smtp://smtp.example.com:587"},
                           {"password", "s3cret"},
                           {"recipient", "ops@example.com"},
                           {"allow recipient override", "true"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--host", "attacker.example"}), response);

  EXPECT_EQ(f.handler->query_calls, 0) << first_message(response);
  EXPECT_NE(first_message(response).find("carries credentials"), std::string::npos) << first_message(response);
}

TEST(client_recipient_override, a_target_without_credentials_still_accepts_a_recipient) {
  fixture f;
  f.add_target("default", {{"address", "smtp://smtp.example.com:587"}, {"recipient", "ops@example.com"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_cpu", {"--recipient", "anyone@example.org"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
}

// ---------------------------------------------------------------------------
// do_exec / do_submit / do_metrics.
// ---------------------------------------------------------------------------

TEST(client_exec, an_exec_command_is_sent_to_the_handler) {
  fixture f;
  PB::Commands::ExecuteRequestMessage request;
  PB::Commands::ExecuteRequestMessage::Request *payload = request.add_payload();
  payload->set_command("exec_something");
  PB::Commands::ExecuteResponseMessage response;

  EXPECT_TRUE(f.config.do_exec(request, response, ""));

  EXPECT_EQ(f.handler->exec_calls, 1);
}

TEST(client_exec, an_unknown_exec_command_does_not_reach_the_handler) {
  fixture f;
  PB::Commands::ExecuteRequestMessage request;
  request.add_payload()->set_command("wibble_wobble");
  PB::Commands::ExecuteResponseMessage response;

  f.config.do_exec(request, response, "");

  EXPECT_EQ(f.handler->exec_calls, 0);
}

TEST(client_exec, a_short_exec_command_does_not_blow_up) {
  // Same underflow as the query path: "_submit" is seven characters, so an
  // exec command shorter than that used to answer with the substr exception
  // rather than saying it did not recognise the command.
  fixture f;
  PB::Commands::ExecuteRequestMessage request;
  request.add_payload()->set_command("run");
  PB::Commands::ExecuteResponseMessage response;

  EXPECT_FALSE(f.config.do_exec(request, response, ""));

  EXPECT_EQ(f.handler->exec_calls, 0);
  ASSERT_GE(response.payload_size(), 1);
  EXPECT_EQ(response.payload(0).message(), "Module does not know of any command called: run");
}

TEST(client_submit, a_submit_command_is_sent_to_the_handler) {
  fixture f;
  PB::Commands::SubmitRequestMessage request;
  request.mutable_header()->set_command("submit_result");
  PB::Commands::QueryResponseMessage::Response *payload = request.add_payload();
  payload->set_command("check_cpu");
  payload->set_result(PB::Common::ResultCode::OK);
  PB::Commands::SubmitResponseMessage response;

  f.config.do_submit(request, response);

  EXPECT_EQ(f.handler->submit_calls, 1);
}

TEST(client_metrics, metrics_are_sent_to_every_configured_target) {
  fixture f;
  f.add_target("default", {{"address", "nsca://metrics.example.com:5667"}});
  PB::Metrics::MetricsMessage request;
  request.add_payload();

  f.config.do_metrics(request);

  EXPECT_EQ(f.handler->metrics_calls, 1);
  EXPECT_EQ(f.handler->last_target.get_host(), "metrics.example.com");
}

// ---------------------------------------------------------------------------
// The sender host: a module's `hostname` setting, or the host entry the
// request header names as its sender (a schedule's `source =`). Both are
// host names and reach the handler whole - they used to go through
// net::parse(), which cut them at the first colon or slash.
// ---------------------------------------------------------------------------

namespace {

// What the Scheduler hands a client channel: a query result turned into a
// submission by the real make_submit_from_query(), with `source` as the
// schedule's `source =`.
PB::Commands::SubmitRequestMessage scheduled_submit(const std::string &source) {
  PB::Commands::QueryResponseMessage result;
  PB::Commands::QueryResponseMessage::Response *payload = result.add_payload();
  payload->set_command("check_cpu");
  payload->set_result(PB::Common::ResultCode::OK);
  payload->add_lines()->set_message("CPU fine");
  std::string message = result.SerializeAsString();
  nscapi::protobuf::functions::make_submit_from_query(message, "NSCA", "cpu", "", source);
  PB::Commands::SubmitRequestMessage request;
  request.ParseFromString(message);
  return request;
}

PB::Commands::SubmitRequestMessage plain_submit() {
  PB::Commands::SubmitRequestMessage request;
  PB::Commands::QueryResponseMessage::Response *payload = request.add_payload();
  payload->set_command("check_cpu");
  payload->set_result(PB::Common::ResultCode::OK);
  return request;
}

void name_sender(PB::Common::Header *header, const std::string &id, const std::string &address, const std::string &host = "") {
  header->set_sender_id(id);
  PB::Common::Host *entry = header->add_hosts();
  entry->set_id(id);
  if (!address.empty()) entry->set_address(address);
  if (!host.empty()) entry->set_host(host);
}

}  // namespace

TEST(client_sender_host, the_configured_hostname_reaches_the_submit_handler_whole) {
  for (const std::string name : {"2001:db8::7", "web01:5667", "host/1", "web01"}) {
    fixture f;
    f.config.set_sender(name);
    PB::Commands::SubmitResponseMessage response;

    f.config.do_submit(plain_submit(), response);

    ASSERT_EQ(f.handler->submit_calls, 1) << name;
    EXPECT_EQ(f.handler->last_sender.get_host(), name);
  }
}

TEST(client_sender_host, a_scheduled_source_reaches_the_submit_handler_whole) {
  for (const std::string source : {"2001:db8::7", "web01"}) {
    fixture f;
    f.config.set_sender("agent.example.com");
    PB::Commands::SubmitResponseMessage response;

    f.config.do_submit(scheduled_submit(source), response);

    ASSERT_EQ(f.handler->submit_calls, 1) << source;
    EXPECT_EQ(f.handler->last_sender.get_host(), source);
    EXPECT_FALSE(f.handler->last_sender.has_protocol()) << source;
  }
}

TEST(client_sender_host, a_header_entry_with_a_host_names_the_sender_by_it) {
  fixture f;
  f.config.set_sender("agent.example.com");
  PB::Commands::SubmitRequestMessage request = plain_submit();
  name_sender(request.mutable_header(), "src", "ignored-address", "2001:db8::42");
  PB::Commands::SubmitResponseMessage response;

  f.config.do_submit(request, response);

  ASSERT_EQ(f.handler->submit_calls, 1);
  EXPECT_EQ(f.handler->last_sender.get_host(), "2001:db8::42");
}

TEST(client_sender_host, no_sender_entry_leaves_the_configured_hostname) {
  fixture f;
  f.config.set_sender("2001:db8::7");
  PB::Commands::SubmitRequestMessage request = plain_submit();
  request.mutable_header()->set_sender_id("relayed");  // no hosts entry for it
  PB::Commands::SubmitResponseMessage response;

  f.config.do_submit(request, response);

  ASSERT_EQ(f.handler->submit_calls, 1);
  EXPECT_EQ(f.handler->last_sender.get_host(), "2001:db8::7");
}

TEST(client_sender_host, the_query_path_takes_the_sender_whole) {
  fixture f;
  f.config.set_sender("agent.example.com");
  PB::Commands::QueryRequestMessage request = fixture::query_request("check_cpu", {"--command", "check_cpu"});
  name_sender(request.mutable_header(), "2001:db8::7", "2001:db8::7");
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(request, response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_sender.get_host(), "2001:db8::7");
}

TEST(client_sender_host, the_source_host_option_still_beats_the_header) {
  fixture f;
  PB::Commands::QueryRequestMessage request = fixture::query_request("check_cpu", {"--command", "check_cpu", "--source-host", "web02:1"});
  name_sender(request.mutable_header(), "src", "2001:db8::7");
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(request, response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  EXPECT_EQ(f.handler->last_sender.get_host(), "web02:1");
}

TEST(client_sender_host, the_exec_path_takes_the_sender_whole) {
  fixture f;
  f.config.set_sender("web01:5667");
  PB::Commands::ExecuteRequestMessage request;
  request.add_payload()->set_command("exec_something");
  PB::Commands::ExecuteResponseMessage response;

  EXPECT_TRUE(f.config.do_exec(request, response, ""));

  ASSERT_EQ(f.handler->exec_calls, 1);
  EXPECT_EQ(f.handler->last_sender.get_host(), "web01:5667");

  fixture g;
  PB::Commands::ExecuteRequestMessage from_header;
  from_header.add_payload()->set_command("exec_something");
  name_sender(from_header.mutable_header(), "src", "2001:db8::7");

  EXPECT_TRUE(g.config.do_exec(from_header, response, ""));

  ASSERT_EQ(g.handler->exec_calls, 1);
  EXPECT_EQ(g.handler->last_sender.get_host(), "2001:db8::7");
}

TEST(client_sender_host, the_metrics_path_takes_the_sender_whole) {
  fixture f;
  f.config.set_sender("2001:db8::7");
  PB::Metrics::MetricsMessage request;
  request.add_payload();

  f.config.do_metrics(request);

  ASSERT_EQ(f.handler->metrics_calls, 1);
  EXPECT_EQ(f.handler->last_sender.get_host(), "2001:db8::7");

  fixture g;
  PB::Metrics::MetricsMessage from_header;
  from_header.add_payload();
  name_sender(from_header.mutable_header(), "src", "host/1");

  g.config.do_metrics(from_header);

  ASSERT_EQ(g.handler->metrics_calls, 1);
  EXPECT_EQ(g.handler->last_sender.get_host(), "host/1");
}

TEST(client_sender_host, a_target_header_entry_is_still_a_url) {
  // apply() on the target is unchanged: there `address` names the server.
  fixture f;
  f.add_target("default", {{"address", "nrpe://configured.example.com:5666"}});
  PB::Commands::SubmitRequestMessage request = plain_submit();
  request.mutable_header()->set_recipient_id("default");
  PB::Common::Host *entry = request.mutable_header()->add_hosts();
  entry->set_id("default");
  entry->set_address("nrpe://host:5666");
  PB::Commands::SubmitResponseMessage response;

  f.config.do_submit(request, response);

  ASSERT_EQ(f.handler->submit_calls, 1);
  EXPECT_EQ(f.handler->last_target.get_protocol(), "nrpe");
  EXPECT_EQ(f.handler->last_target.get_host(), "host");
  EXPECT_EQ(f.handler->last_target.address.port, 5666u);
}

// ---------------------------------------------------------------------------
// Which handler call a command turns into, from either entry point, and what
// each failure on the way is answered with.
// ---------------------------------------------------------------------------

namespace {

PB::Commands::ExecuteRequestMessage exec_request(const std::string &command, const std::vector<std::string> &arguments = {}) {
  PB::Commands::ExecuteRequestMessage request;
  PB::Commands::ExecuteRequestMessage::Request *payload = request.add_payload();
  payload->set_command(command);
  for (const std::string &a : arguments) payload->add_arguments(a);
  return request;
}

}  // namespace

TEST(client_dispatch, a_query_can_run_an_exec_command) {
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("exec_nrpe", {"command=restart", "argument=now"}), response);

  ASSERT_EQ(f.handler->exec_calls, 1) << first_message(response);
  ASSERT_EQ(f.handler->last_exec.payload_size(), 1);
  EXPECT_EQ(f.handler->last_exec.payload(0).command(), "restart");
  ASSERT_EQ(f.handler->last_exec.payload(0).arguments_size(), 1);
  EXPECT_EQ(f.handler->last_exec.payload(0).arguments(0), "now");
  EXPECT_EQ(first_message(response), "from the handler");
}

TEST(client_dispatch, an_exec_can_run_a_query_command) {
  fixture f;
  PB::Commands::ExecuteResponseMessage response;

  EXPECT_TRUE(f.config.do_exec(exec_request("check_nrpe", {"--command", "check_cpu", "--argument", "warn=80"}), response, ""));

  ASSERT_EQ(f.handler->query_calls, 1);
  ASSERT_EQ(f.handler->last_query.payload_size(), 1);
  EXPECT_EQ(f.handler->last_query.payload(0).command(), "check_cpu");
  ASSERT_EQ(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).message().find("from the handler"), std::string::npos) << response.payload(0).message();
}

TEST(client_dispatch, an_exec_without_a_command_uses_the_modules_default) {
  fixture f;
  PB::Commands::ExecuteResponseMessage response;

  EXPECT_TRUE(f.config.do_exec(exec_request(""), response, "submit_nsca"));

  EXPECT_EQ(f.handler->submit_calls, 1);
}

TEST(client_dispatch, a_forwarded_exec_hands_the_request_over_untouched) {
  fixture f;
  PB::Commands::ExecuteResponseMessage response;

  EXPECT_TRUE(f.config.do_exec(exec_request("forward_raw", {"--not-an-option"}), response, ""));

  ASSERT_EQ(f.handler->exec_calls, 1);
  EXPECT_EQ(f.handler->last_exec.payload(0).arguments(0), "--not-an-option");
}

TEST(client_dispatch, a_handler_that_fails_is_reported_on_every_path) {
  fixture f;
  f.handler->query_result = f.handler->submit_result = f.handler->exec_result = false;

  for (const char *command : {"check_x", "exec_x", "submit_x", "forward_x"}) {
    PB::Commands::QueryResponseMessage query_response;
    f.config.do_query(fixture::query_request(command), query_response);
    EXPECT_EQ(first_message(query_response), std::string(command) + " failed");
    EXPECT_NE(query_response.payload(0).result(), PB::Common::ResultCode::OK) << command;

    PB::Commands::ExecuteResponseMessage exec_response;
    f.config.do_exec(exec_request(command), exec_response, "");
    ASSERT_GE(exec_response.payload_size(), 1) << command;
    EXPECT_EQ(exec_response.payload(0).message(), std::string(command) + " failed");
    EXPECT_NE(exec_response.payload(0).result(), PB::Common::ResultCode::OK) << command;
  }

  PB::Commands::SubmitResponseMessage submit_response;
  f.config.do_submit(plain_submit(), submit_response);
  ASSERT_EQ(submit_response.payload_size(), 1);
  EXPECT_NE(submit_response.payload(0).result().code(), PB::Common::Result_StatusCodeType_STATUS_OK);
}

TEST(client_dispatch, an_unknown_option_on_the_exec_path_is_reported_rather_than_sent) {
  fixture f;
  PB::Commands::ExecuteResponseMessage response;

  f.config.do_exec(exec_request("exec_x", {"--no-such-option", "1"}), response, "");

  EXPECT_EQ(f.handler->exec_calls, 0);
  ASSERT_GE(response.payload_size(), 1);
  EXPECT_NE(response.payload(0).message().find("no-such-option"), std::string::npos) << response.payload(0).message();
}

TEST(client_dispatch, the_destination_header_names_the_target_when_there_is_no_recipient) {
  fixture f;
  f.add_target("default", {{"address", "nrpe://default.example.com:5666"}});
  f.add_target("backup", {{"address", "nrpe://backup.example.com:5666"}});

  PB::Commands::ExecuteRequestMessage exec = exec_request("exec_x");
  exec.mutable_header()->set_destination_id("backup");
  PB::Commands::ExecuteResponseMessage exec_response;
  f.config.do_exec(exec, exec_response, "");
  EXPECT_EQ(f.handler->last_target.get_host(), "backup.example.com");

  PB::Commands::SubmitRequestMessage submit = plain_submit();
  submit.mutable_header()->set_destination_id("backup");
  PB::Commands::SubmitResponseMessage submit_response;
  f.handler->last_target = client::destination_container();
  f.config.do_submit(submit, submit_response);
  EXPECT_EQ(f.handler->last_target.get_host(), "backup.example.com");

  PB::Metrics::MetricsMessage metrics;
  metrics.mutable_header()->set_destination_id("backup");
  f.handler->last_target = client::destination_container();
  f.config.do_metrics(metrics);
  EXPECT_EQ(f.handler->last_target.get_host(), "backup.example.com");
}

// ---------------------------------------------------------------------------
// batch= : one record per option, split on the separator.
// ---------------------------------------------------------------------------

TEST(client_batch, query_records_are_a_command_and_its_arguments) {
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_nrpe", {"batch=check_cpu|warn=80|crit=90", "batch=check_ping"}), response);

  ASSERT_EQ(f.handler->query_calls, 1) << first_message(response);
  ASSERT_EQ(f.handler->last_query.payload_size(), 2);
  EXPECT_EQ(f.handler->last_query.payload(0).command(), "check_cpu");
  ASSERT_EQ(f.handler->last_query.payload(0).arguments_size(), 2);
  EXPECT_EQ(f.handler->last_query.payload(0).arguments(1), "crit=90");
  EXPECT_EQ(f.handler->last_query.payload(1).command(), "check_ping");
  EXPECT_EQ(f.handler->last_query.payload(1).arguments_size(), 0);
}

TEST(client_batch, exec_records_are_a_command_and_its_arguments) {
  fixture f;
  PB::Commands::ExecuteResponseMessage response;

  f.config.do_exec(exec_request("exec_nrpe", {"--batch", "restart|spooler", "--batch", "status"}), response, "");

  ASSERT_EQ(f.handler->exec_calls, 1);
  ASSERT_EQ(f.handler->last_exec.payload_size(), 2);
  EXPECT_EQ(f.handler->last_exec.payload(0).command(), "restart");
  ASSERT_EQ(f.handler->last_exec.payload(0).arguments_size(), 1);
  EXPECT_EQ(f.handler->last_exec.payload(0).arguments(0), "spooler");
  EXPECT_EQ(f.handler->last_exec.payload(1).command(), "status");
}

TEST(client_batch, the_separator_option_splits_the_records) {
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("submit_nsca", {"separator=;", "batch=disk;2;C: is full | D: is fine"}), response);

  ASSERT_EQ(f.handler->submit_calls, 1) << first_message(response);
  ASSERT_EQ(f.handler->last_submit.payload_size(), 1);
  EXPECT_EQ(f.handler->last_submit.payload(0).command(), "disk");
  EXPECT_EQ(f.handler->last_submit.payload(0).result(), PB::Common::ResultCode::CRITICAL);
  ASSERT_EQ(f.handler->last_submit.payload(0).lines_size(), 1);
  EXPECT_EQ(f.handler->last_submit.payload(0).lines(0).message(), "C: is full | D: is fine");
}

TEST(client_batch, a_record_of_its_own_is_sent_next_to_the_batch) {
  // command= and message= used to be written over the last batch record.
  fixture f;
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("submit_nsca", {"batch=disk|2|full", "command=cpu", "result=1", "message=busy"}), response);

  ASSERT_EQ(f.handler->submit_calls, 1) << first_message(response);
  ASSERT_EQ(f.handler->last_submit.payload_size(), 2);
  EXPECT_EQ(f.handler->last_submit.payload(0).command(), "cpu");
  EXPECT_EQ(f.handler->last_submit.payload(0).result(), PB::Common::ResultCode::WARNING);
  EXPECT_EQ(f.handler->last_submit.payload(1).command(), "disk");
  EXPECT_EQ(f.handler->last_submit.payload(1).result(), PB::Common::ResultCode::CRITICAL);
}

TEST(client_batch, naming_a_target_does_not_send_the_records_twice) {
  fixture f;
  f.add_target("default", {{"address", "nrpe://default.example.com:5666"}});
  f.add_target("backup", {{"address", "nrpe://backup.example.com:5666"}});
  PB::Commands::QueryResponseMessage response;

  f.config.do_query(fixture::query_request("check_nrpe", {"target=backup", "separator=;", "batch=check_cpu;warn=80", "batch=check_ping"}), response);

  ASSERT_EQ(f.handler->last_query.payload_size(), 2) << first_message(response);
  EXPECT_EQ(f.handler->last_query.payload(0).command(), "check_cpu");
  EXPECT_EQ(f.handler->last_target.get_host(), "backup.example.com");
}
