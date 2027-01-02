// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// Tests for the SMTP client's connection settings.
//
// smtp.cpp (the protocol itself) has its own suite; this covers the settings
// that decide who the agent talks to and how: the submission port, the
// security mode, the credentials, and the name it announces in EHLO. The
// message templates live here too, since a target that renders an empty
// subject is a target whose mail gets filed as spam.

#include "smtp_client.hpp"

#include <gtest/gtest.h>

#include <boost/filesystem.hpp>
#include <client/command_line_parser.hpp>
#include <fstream>
#include <map>
#include <memory>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <string>
#include <vector>

#include "smtp_handler.hpp"

nscapi::helper_singleton *nscapi::plugin_singleton = new nscapi::helper_singleton();

namespace {

client::destination_container target_with(const std::map<std::string, std::string> &options) {
  client::destination_container d;
  for (const auto &o : options) d.set_string_data(o.first, o.second);
  return d;
}

smtp_client::connection_data connection_for(const std::map<std::string, std::string> &options,
                                            const client::destination_container &sender = client::destination_container()) {
  return smtp_client::connection_data(target_with(options), sender);
}

}  // namespace

TEST(SmtpConnectionData, DefaultsToTheSubmissionPort) {
  // 587 (submission), not 25 (relay): the agent authenticates and submits.
  EXPECT_EQ(connection_for({{"address", "mail.example.com"}}).get_port(), "587");
}

TEST(SmtpConnectionData, AnExplicitPortWins) { EXPECT_EQ(connection_for({{"address", "mail.example.com:2525"}}).get_port(), "2525"); }

TEST(SmtpConnectionData, DefaultsToStarttls) {
  // Silently sending mail in clear because the target did not name a mode
  // would be the wrong default.
  EXPECT_EQ(connection_for({{"address", "h"}}).security, "starttls");
}

TEST(SmtpConnectionData, AnExplicitSecurityModeIsKept) {
  EXPECT_EQ(connection_for({{"address", "h"}, {"security", "none"}}).security, "none");
  EXPECT_EQ(connection_for({{"address", "h"}, {"security", "ssl"}}).security, "ssl");
}

TEST(SmtpConnectionData, CertificateVerificationIsOnUnlessWaived) {
  EXPECT_FALSE(connection_for({{"address", "h"}}).insecure_skip_verify);
  EXPECT_TRUE(connection_for({{"address", "h"}, {"insecure-skip-verify", "true"}}).insecure_skip_verify);
}

TEST(SmtpConnectionData, CarriesTheConfiguredCaBundle) {
  // The target's `ca` (defaulting to ${ca-path}, already expanded by the
  // settings layer) is what verification runs against. Without it the client
  // fell back to OpenSSL's default verify paths, which on Windows do not
  // include the system certificate store - so verification failed against
  // every public provider and insecure-skip-verify was the only way out.
  EXPECT_EQ(connection_for({{"address", "h"}, {"ca", "/etc/ssl/certs/ca-certificates.crt"}}).ca_path, "/etc/ssl/certs/ca-certificates.crt");
}

TEST(SmtpConnectionData, AnUnsetCaMeansTheOpenSslDefaults) { EXPECT_EQ(connection_for({{"address", "h"}}).ca_path, ""); }

TEST(SmtpConnectionData, CarriesTheCredentialsAndEnvelope) {
  const smtp_client::connection_data con = connection_for({{"address", "h"},
                                                           {"username", "agent"},
                                                           {"password", "s3cret"},
                                                           {"sender", "nscp@example.com"},
                                                           {"recipient", "ops@example.com"},
                                                           {"subject", "%status%: %alias%"},
                                                           {"template", "%message%"}});

  EXPECT_EQ(con.username, "agent");
  EXPECT_EQ(con.password, "s3cret");
  EXPECT_EQ(con.sender, "nscp@example.com");
  EXPECT_EQ(con.recipient_str, "ops@example.com");
  EXPECT_EQ(con.subject_template, "%status%: %alias%");
  EXPECT_EQ(con.template_string, "%message%");
}

TEST(SmtpConnectionData, TheEhloNameComesFromTheSenderWhenNotConfigured) {
  // Regression: the sender's host name was read from the free-form data map,
  // where destination_container never puts it, so this stayed empty and the
  // EHLO fell back to "localhost" - which some servers reject outright.
  client::destination_container sender;
  sender.set_host("agent-host");

  const smtp_client::connection_data con = connection_for({{"address", "h"}}, sender);

  EXPECT_EQ(con.sender_hostname, "agent-host");
}

TEST(SmtpConnectionData, AnExplicitEhloHostnameWins) {
  client::destination_container sender;
  sender.set_host("agent-host");

  const smtp_client::connection_data con = connection_for({{"address", "h"}, {"ehlo-hostname", "mail-gw.example.com"}}, sender);

  EXPECT_EQ(con.canonical_name, "mail-gw.example.com");
  EXPECT_EQ(con.sender_hostname, "agent-host") << "the sender is still recorded";
}

TEST(SmtpConnectionData, WithoutASenderHostTheAgentHostnameIsUsed) {
  // A result from a schedule without `source =`, or from a script's
  // simple_submit, carries no host. ${host} and the EHLO name were empty
  // (EHLO then said "localhost"); the module's `hostname` setting fills both.
  smtp_client::connection_data con = connection_for({{"address", "h"}});
  ASSERT_EQ(con.sender_hostname, "");
  EXPECT_EQ(con.ehlo_name(), "");

  con.use_agent_hostname("agent-host");

  EXPECT_EQ(con.sender_hostname, "agent-host");
  EXPECT_EQ(con.ehlo_name(), "agent-host");
}

TEST(SmtpConnectionData, ASenderHostWinsOverTheAgentHostname) {
  // The schedule's `source`, or `source-host=` on submit_smtp, names the
  // machine the result is about.
  client::destination_container sender;
  sender.set_host("web01");
  smtp_client::connection_data con = connection_for({{"address", "h"}}, sender);

  con.use_agent_hostname("agent-host");

  EXPECT_EQ(con.sender_hostname, "web01");
  EXPECT_EQ(con.ehlo_name(), "web01");
}

TEST(SmtpConnectionData, AnExplicitEhloHostnameWinsOverTheAgentHostname) {
  smtp_client::connection_data con = connection_for({{"address", "h"}, {"ehlo-hostname", "mail-gw.example.com"}});

  con.use_agent_hostname("agent-host");

  EXPECT_EQ(con.ehlo_name(), "mail-gw.example.com");
  EXPECT_EQ(con.sender_hostname, "agent-host");
}

TEST(SmtpConnectionData, AnIpv6AgentHostnameIsKeptWhole) {
  // The setting documents ${address_ipv6}; it must not be cut at the first
  // colon the way a value run through net::parse() is.
  smtp_client::connection_data con = connection_for({{"address", "h"}});
  con.use_agent_hostname("2001:db8::7");
  EXPECT_EQ(con.sender_hostname, "2001:db8::7");
}

TEST(SmtpConnectionData, DescribesItselfWithoutLeakingThePassword) {
  // to_string() is emitted on every operation at trace level.
  const std::string described = connection_for({{"address", "mail.example.com"}, {"username", "agent"}, {"password", "s3cret"}}).to_string();

  EXPECT_NE(described.find("mail.example.com"), std::string::npos) << described;
  EXPECT_EQ(described.find("s3cret"), std::string::npos) << "the password must never reach a log: " << described;
}

TEST(SmtpConnectionData, DoesNotClaimToHonourRetry) {
  // smtp::send() makes one attempt per submission. The setting used to be read
  // into the inherited retry field, where nothing consumed it, so the target
  // looked configured for retries it never performed. The inherited default
  // stands, untouched by the target's own `retry`.
  const smtp_client::connection_data con = connection_for({{"address", "h"}, {"retry", "7"}});

  EXPECT_NE(con.retry, 7) << "retry is not honoured, so it must not be read in as though it were";
}

TEST(SmtpConnectionData, AConfiguredTimeoutReachesTheConnection) {
  // destination_container routes "timeout" into its typed field, not the data
  // map; connection_data used to read the map and always got 30.
  EXPECT_EQ(connection_for({{"address", "h"}, {"timeout", "5"}}).timeout, 5u);
}

TEST(SmtpConnectionData, TheTargetDefaultTimeoutReachesTheConnection) {
  // Every settings-loaded target, the implicit "default" one included,
  // notifies the documented 30.
  client::destination_container d;
  d.apply(std::make_shared<smtp_handler::smtp_target_object>("default", "/settings/smtp/client/targets/default"));
  d.set_string_data("address", "h");

  EXPECT_EQ(smtp_client::connection_data(d, client::destination_container()).timeout, 30u);
}

TEST(SmtpConnectionData, ANonPositiveTimeoutKeepsTheDefault) {
  // 0 would spend the whole submission budget before the connect started.
  EXPECT_EQ(connection_for({{"address", "h"}, {"timeout", "0"}}).timeout, 30u);
  EXPECT_EQ(connection_for({{"address", "h"}, {"timeout", "-5"}}).timeout, 30u);
}

// =============================================================================
// Command line / REST argument handling
// =============================================================================

namespace {

// Parse `args` through the module's own option descriptor, over a destination
// container that already carries the target's settings, and return it. This is
// the shape the real path has: the target is loaded first, then the command
// line is parsed on top of it.
client::destination_container parse_over_target(const std::map<std::string, std::string> &target_options, const std::vector<std::string> &args) {
  client::destination_container data = target_with(target_options);
  client::destination_container source;

  smtp_handler::options_reader_impl reader;
  boost::program_options::options_description desc("test");
  reader.process(desc, source, data);

  boost::program_options::variables_map vm;
  boost::program_options::store(boost::program_options::command_line_parser(args).options(desc).run(), vm);
  boost::program_options::notify(vm);
  return data;
}

}  // namespace

TEST(SmtpOptions, AcceptsAValuedBooleanAsRestPassesIt) {
  // REST hands the whole "key=value" over as one token. bool_switch rejects
  // that with "does not take any arguments" - and only over REST, so it would
  // have looked fine from the command line.
  client::destination_container data = parse_over_target({{"address", "h"}}, {"--insecure-skip-verify=true"});

  EXPECT_TRUE(data.get_bool_data("insecure-skip-verify"));
}

TEST(SmtpOptions, AcceptsABareBooleanFlagFromTheCommandLine) {
  client::destination_container data = parse_over_target({{"address", "h"}}, {"--insecure-skip-verify"});

  EXPECT_TRUE(data.get_bool_data("insecure-skip-verify"));
}

TEST(SmtpOptions, AValuedFalseTurnsTheFlagOff) {
  client::destination_container data = parse_over_target({{"address", "h"}, {"insecure-skip-verify", "true"}}, {"--insecure-skip-verify=false"});

  EXPECT_FALSE(data.get_bool_data("insecure-skip-verify"));
}

TEST(SmtpOptions, AnAbsentFlagLeavesTheTargetSettingAlone) {
  // The option carries no default: `data` arrives already populated from the
  // target, so a default would fire the notifier with false on every
  // submission and quietly undo the target's own insecure-skip-verify.
  client::destination_container data = parse_over_target({{"address", "h"}, {"insecure-skip-verify", "true"}}, {});

  EXPECT_TRUE(data.get_bool_data("insecure-skip-verify")) << "the command line did not mention the option, so the target's value must stand";
}

// =============================================================================
// The trusted CA bundle the submission verifies against
// =============================================================================

namespace {

// The ca the handler would hand smtp::send() for this target, given a module
// whose ${ca-path} resolved to `default_ca`.
std::string effective_ca(const std::map<std::string, std::string> &target_options, const std::string &default_ca) {
  smtp_client::connection_data con(target_with(target_options), client::destination_container());
  if (con.ca_path.empty()) con.ca_path = default_ca;
  return con.ca_path;
}

}  // namespace

TEST(SmtpCaBundle, ATargetWithoutItsOwnCaUsesTheAgentBundle) {
  // The `ca` setting defaults to ${ca-path}, but only for a target whose
  // settings were read. A command-line submission, or a default target built
  // from the target object's constructor properties, arrives with `ca` unset -
  // and used to fall back to OpenSSL's built-in verify paths, which on Windows
  // do not include the certificate store. That is the hole `ca` exists to
  // close, so the module-level bundle has to cover these paths too.
  EXPECT_EQ(effective_ca({{"address", "h"}}, "/etc/ssl/certs/ca-certificates.crt"), "/etc/ssl/certs/ca-certificates.crt");
}

TEST(SmtpCaBundle, ATargetsOwnCaWins) {
  EXPECT_EQ(effective_ca({{"address", "h"}, {"ca", "/etc/pki/private-relay.pem"}}, "/etc/ssl/certs/ca-certificates.crt"), "/etc/pki/private-relay.pem");
}

TEST(SmtpCaBundle, AnExplicitNoneIsNotOverriddenByTheAgentBundle) {
  // `none` is how an operator asks for OpenSSL's own defaults; the fallback
  // must not quietly put the agent bundle back.
  EXPECT_EQ(effective_ca({{"address", "h"}, {"ca", "none"}}, "/etc/ssl/certs/ca-certificates.crt"), "none");
}

// =============================================================================
// Target settings: what a [/settings/SMTP/client/targets/<name>] section sets
// =============================================================================

namespace {

// An in-memory settings store, the same shape as the one in
// nscapi_targets_test.cpp: enough for the object handler to load a target
// (and its parent) from sections the way the module does at start-up.
class fake_settings : public nscapi::settings_helper::settings_impl_interface {
 public:
  std::map<std::string, std::map<std::string, std::string>> values;
  std::vector<std::string> registered_keys;

  void set(const std::string &path, const std::map<std::string, std::string> &kv) {
    for (const auto &e : kv) values[path][e.first] = e.second;
  }
  bool has_registered(const std::string &key) const {
    for (const auto &k : registered_keys)
      if (k == key) return true;
    return false;
  }

  void register_path(std::string, std::string, std::string, bool, bool) override {}
  void register_key(std::string, std::string key, std::string, std::string, std::string, std::string, bool, bool, bool) override {
    registered_keys.push_back(key);
  }
  void register_subkey(std::string, std::string, std::string, bool, bool) override {}
  void register_tpl(std::string, std::string, std::string, std::string, std::string) override {}
  std::string get_string(std::string path, std::string key, std::string def) override {
    const auto pit = values.find(path);
    if (pit == values.end()) return def;
    const auto kit = pit->second.find(key);
    return kit == pit->second.end() ? def : kit->second;
  }
  void set_string(std::string path, std::string key, std::string value) override { values[path][key] = value; }
  string_list get_sections(std::string) override { return {}; }
  string_list get_keys(std::string path) override {
    string_list ret;
    const auto pit = values.find(path);
    if (pit != values.end())
      for (const auto &e : pit->second) ret.push_back(e.first);
    return ret;
  }
  std::string expand_path(std::string key) override { return key; }
  void remove_key(std::string, std::string) override {}
  void remove_path(std::string) override {}
  void err(const char *, int, std::string) override {}
  void warn(const char *, int, std::string) override {}
  void info(const char *, int, std::string) override {}
  void debug(const char *, int, std::string) override {}
};

const std::string kSmtpTargets = "/settings/SMTP/client/targets";

class SmtpTargetSettings : public ::testing::Test {
 protected:
  std::shared_ptr<fake_settings> settings_ = std::make_shared<fake_settings>();
  nscapi::settings_objects::object_handler<smtp_handler::smtp_target_object> targets_;

  void SetUp() override { targets_.set_path(kSmtpTargets); }
  void set(const std::string &name, const std::map<std::string, std::string> &kv) { settings_->set(kSmtpTargets + "/" + name, kv); }
  std::shared_ptr<smtp_handler::smtp_target_object> load(const std::string &name) {
    targets_.add(settings_, name, "");
    return targets_.find_object(name);
  }
  // What the submit path builds from the target: the target's options are
  // applied to a destination container, which connection_data then reads.
  static smtp_client::connection_data connection_of(const std::shared_ptr<smtp_handler::smtp_target_object> &target) {
    client::destination_container d;
    d.apply(target);
    return smtp_client::connection_data(d, client::destination_container());
  }
};

}  // namespace

TEST_F(SmtpTargetSettings, ConfiguredKeysReachTheTarget) {
  // Regression: read() declared these keys but never registered or notified
  // them, so the core reported each as "not used by any loaded module" and
  // the target kept its constructor defaults - mail went to nscp@localhost
  // from nscp@localhost, whatever the section said.
  set("ops", {{"address", "smtp://mail.example.com:465"},
              {"sender", "alerts@example.com"},
              {"recipient", "oncall@example.com"},
              {"subject", "%status%: %alias%"},
              {"template", "Check %alias% says %message%"},
              {"security", "tls"},
              {"username", "alerts@example.com"},
              {"password", "s3cret"},
              {"ehlo-hostname", "agent.example.com"},
              {"insecure-skip-verify", "true"},
              {"allow recipient override", "true"}});

  const auto t = load("ops");
  ASSERT_TRUE(t);

  EXPECT_EQ(t->get_property_string("sender"), "alerts@example.com");
  EXPECT_EQ(t->get_property_string("recipient"), "oncall@example.com");
  EXPECT_EQ(t->get_property_string("subject"), "%status%: %alias%");
  EXPECT_EQ(t->get_property_string("template"), "Check %alias% says %message%");
  EXPECT_EQ(t->get_property_string("security"), "tls");
  EXPECT_EQ(t->get_property_string("username"), "alerts@example.com");
  EXPECT_EQ(t->get_property_string("password"), "s3cret");
  EXPECT_EQ(t->get_property_string("ehlo-hostname"), "agent.example.com");
  EXPECT_TRUE(t->get_property_bool("insecure-skip-verify", false));
  EXPECT_TRUE(t->get_property_bool("allow recipient override", false));

  EXPECT_TRUE(settings_->has_registered("sender")) << "the SMTP keys must be registered, or the core reports them as unused";
  EXPECT_TRUE(settings_->has_registered("allow recipient override"));
}

TEST_F(SmtpTargetSettings, ConfiguredKeysReachTheConnection) {
  set("ops", {{"address", "smtp://mail.example.com:465"},
              {"sender", "alerts@example.com"},
              {"recipient", "oncall@example.com"},
              {"subject", "%status%: %alias%"},
              {"template", "%message%"},
              {"security", "tls"},
              {"username", "alerts@example.com"},
              {"password", "s3cret"},
              {"insecure-skip-verify", "true"}});

  const smtp_client::connection_data con = connection_of(load("ops"));

  EXPECT_EQ(con.sender, "alerts@example.com");
  EXPECT_EQ(con.recipient_str, "oncall@example.com");
  EXPECT_EQ(con.subject_template, "%status%: %alias%");
  EXPECT_EQ(con.template_string, "%message%");
  EXPECT_EQ(con.security, "tls");
  EXPECT_EQ(con.username, "alerts@example.com");
  EXPECT_EQ(con.password, "s3cret");
  EXPECT_TRUE(con.insecure_skip_verify);
}

TEST_F(SmtpTargetSettings, AnEmptySectionKeepsTheDocumentedDefaults) {
  const auto t = load("default");
  ASSERT_TRUE(t);

  EXPECT_EQ(t->get_property_string("sender"), "nscp@localhost");
  EXPECT_EQ(t->get_property_string("recipient"), "nscp@localhost");
  EXPECT_EQ(t->get_property_string("security"), "starttls");
  // kind_title is NSClient++ for every result of a target that sends them
  // all, so the subject is what it was before targets could send changes.
  EXPECT_EQ(t->get_property_string("subject"), "[${kind_title}] ${alias} on ${host} is ${status}");
  // No template of its own: the built-in mail.
  EXPECT_EQ(t->get_property_string("template"), "");
  EXPECT_EQ(t->get_property_string("format", "html"), "html");
  EXPECT_FALSE(t->get_property_bool("insecure-skip-verify", true));
  EXPECT_FALSE(t->get_property_bool("allow recipient override", true));
  // Every result is sent, as it arrives.
  EXPECT_EQ(t->get_property_string("notify"), "all");
  EXPECT_EQ(t->get_property_string("confirm"), "1");
  EXPECT_EQ(t->get_property_string("remind every"), "0");
  EXPECT_EQ(t->get_property_string("minimum status"), "warning");
  EXPECT_EQ(t->get_property_string("heartbeat"), "0") << "no heartbeat";
  EXPECT_EQ(t->get_property_string("heartbeat subject"), "[${kind_title}] NSClient++ on ${host}: ${summary}");
  EXPECT_EQ(t->get_property_string("heartbeat template file"), "") << "the built-in heartbeat mail";
  EXPECT_EQ(t->get_property_string("heartbeat text template file"), "");
  // Nothing about the machine leaves it with a mail unless it is asked for.
  EXPECT_EQ(t->get_property_string("include context"), "none");
  EXPECT_TRUE(settings_->has_registered("include context"));
}

TEST_F(SmtpTargetSettings, TheNotificationPolicyIsReadAndInherited) {
  set("default", {{"notify", "changes"}, {"remind every", "4h"}, {"heartbeat", "24h"}});
  set("db-team", {{"recipient", "db@example.com"}, {"confirm", "2"}, {"minimum status", "critical"}});

  const auto t = load("db-team");
  ASSERT_TRUE(t);
  EXPECT_EQ(t->get_property_string("notify"), "changes");
  EXPECT_EQ(t->get_property_string("confirm"), "2");
  EXPECT_EQ(t->get_property_string("remind every"), "4h");
  EXPECT_EQ(t->get_property_string("minimum status"), "critical");
  EXPECT_EQ(t->get_property_string("heartbeat"), "24h");
}

TEST_F(SmtpTargetSettings, ATargetInheritsWhatItLeavesOutFromItsParent) {
  // `default` carries the account; a target that only names a recipient must
  // keep the account rather than be reset to the built-in defaults.
  set("default", {{"sender", "alerts@example.com"}, {"username", "alerts@example.com"}, {"security", "tls"}});
  set("db-team", {{"recipient", "db@example.com"}});

  const auto t = load("db-team");
  ASSERT_TRUE(t);

  EXPECT_EQ(t->get_property_string("recipient"), "db@example.com");
  EXPECT_EQ(t->get_property_string("sender"), "alerts@example.com");
  EXPECT_EQ(t->get_property_string("username"), "alerts@example.com");
  EXPECT_EQ(t->get_property_string("security"), "tls");
}

// --- The message built for a result ------------------------------------------

namespace {

PB::Commands::QueryResponseMessage::Response disk_result(const std::string &message = "C: 37.4GB/39.3GB used") {
  PB::Commands::QueryResponseMessage::Response r;
  r.set_command("check_drivesize");
  r.set_alias("disk_c");
  r.set_result(PB::Common::ResultCode::CRITICAL);
  auto *line = r.add_lines();
  line->set_message(message);
  auto *perf = line->add_perf();
  perf->set_alias("C: used");
  perf->mutable_float_value()->set_value(37.4);
  perf->mutable_float_value()->set_unit("GB");
  return r;
}

// Built the way the submit path builds it: the options are those of a
// configured target, applied to the container. `template file` reaches the
// connection only that way.
client::destination_container configured_target(const std::map<std::string, std::string> &options) {
  const auto target = std::make_shared<smtp_handler::smtp_target_object>("ops", "/settings/SMTP/client/targets/ops");
  for (const auto &o : options) target->set_property_string(o.first, o.second);
  client::destination_container d;
  d.apply(target);
  return d;
}

smtp::message message_for(std::map<std::string, std::string> options, const PB::Commands::QueryResponseMessage::Response &result = disk_result()) {
  options["address"] = "h";
  client::destination_container sender;
  sender.set_host("web01");
  return smtp_client::build_message(smtp_client::connection_data(configured_target(options), sender), result, "2026-12-15 10:00:00");
}

// A template file that removes itself, so a failed assertion leaves nothing
// behind in the temp directory.
struct temp_template {
  boost::filesystem::path path;
  explicit temp_template(const std::string &text, const std::string &extension = ".txt")
      : path(boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("nscp-smtp-%%%%-%%%%" + extension)) {
    std::ofstream file(path.string(), std::ios::binary);
    file << text;
  }
  ~temp_template() {
    boost::system::error_code ignored;
    boost::filesystem::remove(path, ignored);
  }
};

}  // namespace

TEST(SmtpMessage, TheOlderPlaceholdersStillWork) {
  // The documented defaults, and what every template written before the
  // document existed uses.
  const smtp::message msg = message_for({{"subject", "[NSClient++] %source%"}, {"template", "Hello, this is %source% reporting %message%!"}});
  EXPECT_EQ(msg.subject, "[NSClient++] disk_c");
  EXPECT_EQ(msg.body, "Hello, this is disk_c reporting C: 37.4GB/39.3GB used|'C: used'=37.4GB!");
}

TEST(SmtpMessage, TheSubjectAndBodySeeTheWholeResult) {
  const smtp::message msg = message_for({{"subject", "${alias} on ${host} is ${status}"}, {"template", "%(time): ${output}"}});
  EXPECT_EQ(msg.subject, "disk_c on web01 is CRITICAL");
  EXPECT_EQ(msg.body, "2026-12-15 10:00:00: C: 37.4GB/39.3GB used");
}

TEST(SmtpMessage, AResultWithoutAHostGetsTheAgentHostname) {
  // The reported bug: ${host} rendered empty for a result put on the channel
  // without a source host.
  smtp_client::connection_data con(configured_target({{"address", "h"}, {"subject", "${alias} on ${host}"}}), client::destination_container());
  EXPECT_EQ(smtp_client::build_message(con, disk_result(), "2026-12-15 10:00:00").subject, "disk_c on ");

  con.use_agent_hostname("agent-host");
  EXPECT_EQ(smtp_client::build_message(con, disk_result(), "2026-12-15 10:00:00").subject, "disk_c on agent-host");
}

TEST(SmtpMessage, TheEnvelopeComesFromTheTarget) {
  const smtp::message msg = message_for({{"sender", "alerts@example.com"}, {"recipient", "ops@example.com"}});
  EXPECT_EQ(msg.from, "alerts@example.com");
  EXPECT_EQ(msg.to, (std::vector<std::string>{"ops@example.com"}));
}

TEST(SmtpMessage, ABodyTemplateCanBreakLines) {
  const smtp::message msg = message_for({{"template", "${alias} is ${status}\\n\\n${output}"}});
  EXPECT_EQ(msg.body, "disk_c is CRITICAL\n\nC: 37.4GB/39.3GB used");
}

TEST(SmtpMessage, CheckOutputCannotAddAHeaderThroughTheSubject) {
  const smtp::message msg = message_for({{"subject", "${alias}: ${output}"}}, disk_result("disk full\r\nBcc: attacker@example.com"));
  EXPECT_EQ(msg.subject.find('\r'), std::string::npos);
  EXPECT_EQ(msg.subject.find('\n'), std::string::npos);
  EXPECT_EQ(msg.subject, "disk_c: disk full  Bcc: attacker@example.com");
}

TEST(SmtpMessage, CheckOutputIsNotExpandedAsATemplate) {
  const smtp::message msg = message_for({{"subject", "%message%"}, {"template", "%message% from %source%"}}, disk_result("%source% ${host}"));
  EXPECT_EQ(msg.body, "%source% ${host}|'C: used'=37.4GB from disk_c");
}

TEST(SmtpMessage, ATemplateFileIsAMustacheBody) {
  const temp_template file(
      "{{alias}} on {{host}} is {{status}}\n"
      "\n"
      "{{output}}\n"
      "{{#has_perf}}\n"
      "{{#lines}}\n"
      "{{#perf}}\n"
      "  {{alias}} = {{value}}{{unit}}\n"
      "{{/perf}}\n"
      "{{/lines}}\n"
      "{{/has_perf}}\n");
  const smtp::message msg = message_for({{"template", "ignored"}, {"template file", file.path.string()}});
  EXPECT_EQ(msg.body,
            "disk_c on web01 is CRITICAL\n"
            "\n"
            "C: 37.4GB/39.3GB used\n"
            "  C: used = 37.4GB\n");
}

TEST(SmtpMessage, ATemplateFileBodyIsPlainTextSoNothingIsEscaped) {
  const temp_template file("{{output}}");
  const smtp::message msg = message_for({{"template file", file.path.string()}}, disk_result("used > 85% & \"rising\""));
  EXPECT_EQ(msg.body, "used > 85% & \"rising\"");
}

TEST(SmtpMessage, AMissingTemplateFileIsAnErrorThatKeepsThePathForTheLog) {
  try {
    message_for({{"template file", "/nonexistent/nscp/alert.txt"}});
    FAIL() << "expected template_exception";
  } catch (const smtp_client::template_exception &e) {
    EXPECT_STREQ(e.what(), "cannot read the template file");
    EXPECT_NE(e.detail().find("/nonexistent/nscp/alert.txt"), std::string::npos) << e.detail();
  }
}

TEST(SmtpMessage, AnInvalidTemplateFileNamesTheLine) {
  const temp_template file("ok\n{{#lines}}\nnever closed\n");
  try {
    message_for({{"template file", file.path.string()}});
    FAIL() << "expected template_exception";
  } catch (const smtp_client::template_exception &e) {
    EXPECT_STREQ(e.what(), "the template file is not valid: line 2: section 'lines' is never closed");
  }
}

TEST(SmtpMessage, AnOversizedTemplateFileIsRefused) {
  const temp_template file(std::string(1024 * 1024 + 1, 'x'));
  try {
    message_for({{"template file", file.path.string()}});
    FAIL() << "expected template_exception";
  } catch (const smtp_client::template_exception &e) {
    EXPECT_STREQ(e.what(), "the template file is too large");
  }
}

TEST(SmtpMessage, ATemplateFileOfExactlyTheLimitIsRead) {
  const temp_template file(std::string(1024 * 1024, 'x'));
  EXPECT_EQ(message_for({{"template file", file.path.string()}}).body.size(), 1024u * 1024u);
}

TEST(SmtpMessage, ADirectoryIsNotATemplate) {
  // It opens as a stream on unix and reads as nothing: that used to be a
  // mail with an empty body, reported as sent.
  try {
    message_for({{"template file", boost::filesystem::temp_directory_path().string()}});
    FAIL() << "expected template_exception";
  } catch (const smtp_client::template_exception &e) {
    EXPECT_STREQ(e.what(), "cannot read the template file");
  }
}

TEST(SmtpMessage, AnEmptyTemplateFileIsRefusedRatherThanSentAsAnEmptyMail) {
  const temp_template file("");
  try {
    message_for({{"template file", file.path.string()}});
    FAIL() << "expected template_exception";
  } catch (const smtp_client::template_exception &e) {
    EXPECT_STREQ(e.what(), "the template file is empty");
  }
}

#ifndef WIN32
TEST(SmtpMessage, ADeviceIsNotATemplate) {
  // No size, no end: the limit has to hold without asking for either.
  EXPECT_THROW(message_for({{"template file", "/dev/zero"}}), smtp_client::template_exception);
}
#endif

// --- Who may name the template file ------------------------------------------

TEST(SmtpTemplateFile, ARequestCannotSetItThroughTheDataMap) {
  // Everything a request can write lands in the container through
  // set_string_data(): a declared option, a bare key=value token.
  client::destination_container d = configured_target({{"address", "h"}});
  d.set_string_data("template file", "/etc/shadow");
  EXPECT_EQ(smtp_client::connection_data(d, client::destination_container()).template_file, "");
}

TEST(SmtpTemplateFile, ARequestHeaderCannotSetIt) {
  // apply_host() copies the metadata of a header host entry into the
  // container without any option being parsed, so "no option is declared
  // for it" does not keep a key out.
  client::destination_container d = configured_target({{"address", "h"}});
  PB::Common::Host host;
  host.set_id("ops");
  PB::Common::KeyValue *kvp = host.add_metadata();
  kvp->set_key("template file");
  kvp->set_value("/etc/shadow");
  d.apply_host(host);
  EXPECT_EQ(smtp_client::connection_data(d, client::destination_container()).template_file, "");
}

TEST(SmtpTemplateFile, ARequestCannotReplaceTheConfiguredOne) {
  client::destination_container d = configured_target({{"address", "h"}, {"template file", "/etc/nscp/alert.txt"}});
  PB::Common::Host host;
  PB::Common::KeyValue *kvp = host.add_metadata();
  kvp->set_key("template file");
  kvp->set_value("/etc/shadow");
  d.apply_host(host);
  d.set_string_data("template file", "/etc/shadow");
  EXPECT_EQ(smtp_client::connection_data(d, client::destination_container()).template_file, "/etc/nscp/alert.txt");
}

TEST(SmtpTemplateFile, ASelectedTargetBringsItsOwn) {
  // target= layers a second object over the default one.
  const auto other = std::make_shared<smtp_handler::smtp_target_object>("oncall", "/settings/SMTP/client/targets/oncall");
  other->set_property_string("template file", "/etc/nscp/oncall.txt");
  client::destination_container d = configured_target({{"address", "h"}, {"template file", "/etc/nscp/alert.txt"}});
  d.apply(other);
  EXPECT_EQ(smtp_client::connection_data(d, client::destination_container()).template_file, "/etc/nscp/oncall.txt");
}

TEST(SmtpOptions, TheTemplateFileIsNotARequestOption) {
  // The agent reads the file and mails it: naming it is the operator's call,
  // not that of whoever can run submit_smtp.
  smtp_handler::options_reader_impl reader;
  boost::program_options::options_description desc;
  client::destination_container source, data;
  reader.process(desc, source, data);
  EXPECT_EQ(desc.find_nothrow("template file", false), nullptr);
  EXPECT_EQ(desc.find_nothrow("template-file", false), nullptr);
  EXPECT_NE(desc.find_nothrow("template", false), nullptr);
}

TEST_F(SmtpTargetSettings, AConfiguredTemplateFileReachesTheConnection) {
  set("ops", {{"address", "mail.example.com"}, {"template file", "/etc/nscp/alert.txt"}});

  const auto t = load("ops");
  ASSERT_TRUE(t);
  EXPECT_TRUE(settings_->has_registered("template file"));
  EXPECT_EQ(connection_of(t).template_file, "/etc/nscp/alert.txt");
}

TEST_F(SmtpTargetSettings, TheHeartbeatSubjectAndTemplateFilesReachTheConnection) {
  set("ops", {{"address", "mail.example.com"},
              {"heartbeat subject", "alive: ${summary}"},
              {"heartbeat template file", "/etc/nscp/beat.html"},
              {"heartbeat text template file", "/etc/nscp/beat.txt"}});

  const auto t = load("ops");
  ASSERT_TRUE(t);
  for (const char *key : {"heartbeat subject", "heartbeat template file", "heartbeat text template file"}) EXPECT_TRUE(settings_->has_registered(key)) << key;
  const smtp_client::connection_data con = connection_of(t);
  EXPECT_EQ(con.heartbeat_subject, "alive: ${summary}");
  EXPECT_EQ(con.heartbeat_template_file, "/etc/nscp/beat.html");
  EXPECT_EQ(con.heartbeat_text_template_file, "/etc/nscp/beat.txt");
  // Not the alert ones.
  EXPECT_EQ(con.template_file, "");
  EXPECT_EQ(con.subject_template, "[${kind_title}] ${alias} on ${host} is ${status}");
}

TEST_F(SmtpTargetSettings, WithoutATemplateFileTheBodyIsTheTemplateSetting) {
  set("ops", {{"address", "mail.example.com"}});

  const auto t = load("ops");
  ASSERT_TRUE(t);
  EXPECT_EQ(connection_of(t).template_file, "");
}

// --- The built-in mail, HTML templates and the text beside them --------------

TEST(SmtpDefaultMail, ATargetWithNoTemplateSendsTheBuiltInMailInBothForms) {
  const smtp::message msg = message_for({});

  EXPECT_EQ(msg.subject, "[NSClient++] disk_c on web01 is CRITICAL");
  EXPECT_EQ(msg.body,
            "disk_c on web01 is CRITICAL\n"
            "\n"
            "C: 37.4GB/39.3GB used\n"
            "\n"
            "  C: used = 37.4GB\n"
            "\n"
            "-- \n"
            "NSClient++ on web01, check \"check_drivesize\", 2026-12-15 10:00:00\n");
  EXPECT_NE(msg.html.find("disk_c on web01 is CRITICAL"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find("background:#c62828"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find("<td style=\"padding:2px 12px 2px 0\">C: used</td><td style=\"padding:2px 12px 2px 0\">37.4GB</td>"), std::string::npos) << msg.html;
  // A metric with a unit but no thresholds: empty cells, not the unit alone.
  EXPECT_NE(msg.html.find("<td style=\"padding:2px 12px 2px 0\">37.4GB</td><td style=\"padding:2px 12px 2px 0\"></td><td></td></tr>"), std::string::npos)
      << msg.html;
  EXPECT_NE(msg.html.find(">C: 37.4GB/39.3GB used</pre>"), std::string::npos) << msg.html;
}

TEST(SmtpDefaultMail, TheThresholdsAreListedWhenTheCheckHasThem) {
  const PB::Commands::QueryResponseMessage::Response sample = smtp_client::sample_result();
  client::destination_container sender;
  sender.set_host("web01");
  const smtp::message msg = smtp_client::build_message(smtp_client::connection_data(configured_target({{"address", "h"}}), sender), sample, "now");

  EXPECT_NE(msg.body.find("  C: used = 91%, warn 85%, crit 95%\n"), std::string::npos) << msg.body;
  EXPECT_NE(msg.body.find("  C: free = 22.4GB, warn 37.5GB, crit 12.5GB\n"), std::string::npos) << msg.body;
  // In the table too, and a metric without a threshold gets an empty cell
  // rather than a unit on its own.
  EXPECT_NE(msg.html.find("<td style=\"padding:2px 12px 2px 0\">85%</td><td>95%</td>"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find("<td style=\"padding:2px 12px 2px 0\">37.5GB</td><td>12.5GB</td>"), std::string::npos) << msg.html;
  // The colour of a warning, and only that one.
  EXPECT_NE(msg.html.find("background:#ed6c02\""), std::string::npos) << msg.html;
}

TEST(SmtpDefaultMail, AThresholdWrittenAsARangeIsShownWithoutTheUnit) {
  // load=15%;10:20;@0:90 - the unit glued onto a range ("10:20%") reads as
  // malformed, so a range is printed as the check wrote it.
  PB::Commands::QueryResponseMessage::Response r = disk_result();
  auto *value = r.mutable_lines(0)->mutable_perf(0)->mutable_float_value();
  value->set_unit("%");
  value->set_value(15);
  value->mutable_warning()->set_value(10);
  value->set_warning_range("10:20");
  value->mutable_critical()->set_value(0);
  value->set_critical_range("@0:90");
  const smtp::message msg = message_for({}, r);

  EXPECT_NE(msg.body.find("  C: used = 15%, warn 10:20, crit @0:90\n"), std::string::npos) << msg.body;
  EXPECT_NE(msg.html.find("<td style=\"padding:2px 12px 2px 0\">10:20</td><td>@0:90</td>"), std::string::npos) << msg.html;
}

TEST(SmtpDefaultMail, AResultWithoutPerformanceDataHasNoTableAndNoGap) {
  PB::Commands::QueryResponseMessage::Response r;
  r.set_command("check_ok");
  r.set_alias("heartbeat");
  r.set_result(PB::Common::ResultCode::OK);
  r.add_lines()->set_message("Everything is fine");
  const smtp::message msg = message_for({}, r);

  EXPECT_EQ(msg.body,
            "heartbeat on web01 is OK\n"
            "\n"
            "Everything is fine\n"
            "\n"
            "-- \n"
            "NSClient++ on web01, check \"check_ok\", 2026-12-15 10:00:00\n");
  EXPECT_EQ(msg.html.find("Metric"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find("background:#2e7d32\""), std::string::npos) << msg.html;
}

TEST(SmtpDefaultMail, CheckOutputIsEscapedInTheHtmlAndNotInTheText) {
  const std::string hostile = "<script>alert('x')</script> & <b>bold</b>";
  const smtp::message msg = message_for({}, disk_result(hostile));

  EXPECT_NE(msg.body.find(hostile), std::string::npos) << msg.body;
  EXPECT_EQ(msg.html.find("<script"), std::string::npos) << msg.html;
  EXPECT_EQ(msg.html.find("<b>bold"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find("&lt;script&gt;"), std::string::npos) << msg.html;
}

TEST(SmtpDefaultMail, FormatTextSendsTheTextAlone) {
  const smtp::message msg = message_for({{"format", "text"}});

  EXPECT_TRUE(msg.html.empty());
  EXPECT_EQ(msg.body.compare(0, 28, "disk_c on web01 is CRITICAL\n"), 0) << msg.body;
}

TEST(SmtpDefaultMail, TheFormatIsNotCaseSensitive) { EXPECT_TRUE(message_for({{"format", "Text"}}).html.empty()); }

TEST(SmtpDefaultMail, AnUnknownFormatFailsRatherThanGuessing) {
  try {
    message_for({{"format", "markdown"}});
    FAIL() << "expected template_exception";
  } catch (const smtp_client::template_exception &e) {
    EXPECT_STREQ(e.what(), "invalid format (expected html or text)");
  }
}

TEST(SmtpDefaultMail, AOneLineTemplateIsStillAPlainTextMail) {
  // What every target configured before the built-in mail existed has.
  const smtp::message msg = message_for({{"template", "%source%: %message%"}});

  EXPECT_EQ(msg.body, "disk_c: C: 37.4GB/39.3GB used|'C: used'=37.4GB");
  EXPECT_TRUE(msg.html.empty());
}

TEST(SmtpHtmlTemplate, AnHtmlFileIsTheHtmlBodyWithItsValuesEscaped) {
  const temp_template file("<h1>{{alias}}</h1>\n<p>{{output}}</p>\n", ".html");
  const smtp::message msg = message_for({{"template file", file.path.string()}}, disk_result("used > 85% & rising"));

  EXPECT_EQ(msg.html, "<h1>disk_c</h1>\n<p>used &gt; 85% &amp; rising</p>\n");
}

TEST(SmtpHtmlTemplate, TheTextBesideItIsTheHtmlWithoutItsTags) {
  const temp_template file("<h1>{{alias}}</h1>\n<p>{{output}}</p>\n", ".html");
  const smtp::message msg = message_for({{"template file", file.path.string()}}, disk_result("used > 85% & rising"));

  EXPECT_EQ(msg.body, "disk_c\n\nused > 85% & rising\n");
}

TEST(SmtpHtmlTemplate, TheExtensionDecidesWhateverItsCase) {
  const temp_template file("<p>{{alias}}</p>", ".HTM");
  EXPECT_EQ(message_for({{"template file", file.path.string()}}).html, "<p>disk_c</p>");
}

TEST(SmtpHtmlTemplate, ATextTemplateFileReplacesTheGeneratedText) {
  const temp_template html("<p>{{output}}</p>", ".html");
  const temp_template text("{{alias}}: {{output}}\n");
  const smtp::message msg = message_for({{"template file", html.path.string()}, {"text template file", text.path.string()}}, disk_result("used > 85%"));

  EXPECT_EQ(msg.html, "<p>used &gt; 85%</p>");
  EXPECT_EQ(msg.body, "disk_c: used > 85%\n");
}

TEST(SmtpHtmlTemplate, ATextTemplateFileAlsoReplacesTheBuiltInText) {
  const temp_template text("{{alias}} is {{status}}\n");
  const smtp::message msg = message_for({{"text template file", text.path.string()}});

  EXPECT_EQ(msg.body, "disk_c is CRITICAL\n");
  EXPECT_NE(msg.html.find("background:#c62828"), std::string::npos);
}

TEST(SmtpHtmlTemplate, FormatTextSendsOnlyTheTextOfAnHtmlTemplate) {
  const temp_template file("<p>{{alias}}</p>", ".html");
  const smtp::message msg = message_for({{"template file", file.path.string()}, {"format", "text"}});

  EXPECT_TRUE(msg.html.empty());
  EXPECT_EQ(msg.body, "disk_c\n");
}

TEST(SmtpHtmlTemplate, AnUnreadableTextTemplateFileFailsTheMail) {
  const temp_template html("<p>{{output}}</p>", ".html");
  EXPECT_THROW(message_for({{"template file", html.path.string()}, {"text template file", "/nonexistent/nscp/alert.txt"}}), smtp_client::template_exception);
}

TEST(SmtpTextTemplateFile, ARequestCannotSetIt) {
  // The same reasoning as `template file`: the agent reads it and mails it.
  client::destination_container d = configured_target({{"address", "h"}});
  d.set_string_data("text template file", "/etc/shadow");
  PB::Common::Host host;
  PB::Common::KeyValue *kvp = host.add_metadata();
  kvp->set_key("text template file");
  kvp->set_value("/etc/shadow");
  d.apply_host(host);
  EXPECT_EQ(smtp_client::connection_data(d, client::destination_container()).text_template_file, "");

  smtp_handler::options_reader_impl reader;
  boost::program_options::options_description desc;
  client::destination_container source, data;
  reader.process(desc, source, data);
  EXPECT_EQ(desc.find_nothrow("text template file", false), nullptr);
}

TEST(SmtpRecipientList, TheRecipientSettingMayNameSeveral) {
  const smtp::message msg = message_for({{"recipient", "ops@example.com, oncall@example.com"}});
  EXPECT_EQ(msg.to, (std::vector<std::string>{"ops@example.com", "oncall@example.com"}));
}

TEST(SmtpRecipientList, ARequestThatChangesTheListIsARecipientOverride) {
  // The guard compares the key, so a list is covered as one value: adding an
  // address to it is as much an override as replacing it.
  client::destination_container d = configured_target({{"address", "h"}, {"password", "s3cret"}, {"recipient", "ops@example.com"}});
  EXPECT_TRUE(d.recipient_changes().empty());
  d.set_string_data("recipient", "ops@example.com, attacker@example.com");
  EXPECT_EQ(d.recipient_changes().count("recipient"), 1u);
}

// --- html_to_text ------------------------------------------------------------

using smtp_client::html_to_text;

TEST(HtmlToText, TagsGoAndBlocksEndTheLine) { EXPECT_EQ(html_to_text("<div>one</div><div>two <b>bold</b></div>"), "one\ntwo bold\n"); }

TEST(HtmlToText, AParagraphAndAHeadingLeaveABlankLine) { EXPECT_EQ(html_to_text("<h1>Title</h1><p>one</p><p>two</p>"), "Title\n\none\n\ntwo\n"); }

TEST(HtmlToText, NestedBlocksClosingTogetherAreOneBreak) { EXPECT_EQ(html_to_text("<div><div><div>one</div></div></div><div>two</div>"), "one\ntwo\n"); }

TEST(HtmlToText, WhiteSpaceCollapsesAsItDoesOnScreen) {
  EXPECT_EQ(html_to_text("  <p>\n   one\n   two   three\n</p>\n\n\n  <p>four</p>  "), "one two three\n\nfour\n");
}

TEST(HtmlToText, ATableRowReadsAcross) {
  EXPECT_EQ(html_to_text("<table><tr><th>Metric</th><th>Value</th></tr>\n<tr><td>C: used</td><td>91%</td></tr></table>"), "Metric  Value\nC: used  91%\n");
}

TEST(HtmlToText, BrIsALineBreakEachTime) { EXPECT_EQ(html_to_text("one<br>two<br/><br />three"), "one\ntwo\n\nthree\n"); }

TEST(HtmlToText, PreKeepsItsLinesAndSpacing) {
  EXPECT_EQ(html_to_text("<p>out:</p><pre>\nline 1\n  indented\n\nline 4</pre><p>end</p>"), "out:\n\nline 1\n  indented\n\nline 4\n\nend\n");
}

TEST(HtmlToText, EntitiesAreDecodedAfterTheTagsAreGone) {
  // "&lt;b&gt;" is text that says <b>, not a tag to strip.
  EXPECT_EQ(html_to_text("<p>&lt;b&gt; &amp; &quot;x&quot; &#39;y&#x27; a&nbsp;b &#228;</p>"), "<b> & \"x\" 'y' a b \xC3\xA4\n");
}

TEST(HtmlToText, AnUnknownEntityAndABareAmpersandStayAsWritten) { EXPECT_EQ(html_to_text("AT&T &bogus; &#xZZ; 5 < 6"), "AT&T &bogus; &#xZZ; 5 < 6\n"); }

TEST(HtmlToText, HeadStyleAndScriptGoWithTheirContent) {
  EXPECT_EQ(html_to_text("<html><head><title>t</title><style>p { color: red }</style></head><body><script>var a = '<p>';</script><p>shown</p></body></html>"),
            "shown\n");
}

TEST(HtmlToText, CommentsGo) { EXPECT_EQ(html_to_text("one<!-- <p>hidden</p> -->two"), "onetwo\n"); }

TEST(HtmlToText, MalformedMarkupDoesNotLoseTheRestOrHang) {
  EXPECT_EQ(html_to_text("<p>one</p><style>never closed"), "one\n");
  EXPECT_EQ(html_to_text("a <"), "a <\n");
  EXPECT_EQ(html_to_text("<!-- never closed"), "");
  EXPECT_EQ(html_to_text(""), "");
}

TEST(HtmlToText, TheBuiltInHtmlReadsAsAMail) {
  const std::string text = html_to_text(message_for({}).html);

  EXPECT_NE(text.find("disk_c on web01 is CRITICAL\n"), std::string::npos) << text;
  EXPECT_NE(text.find("Host  web01\n"), std::string::npos) << text;
  EXPECT_NE(text.find("C: 37.4GB/39.3GB used\n"), std::string::npos) << text;
  EXPECT_NE(text.find("C: used  37.4GB\n"), std::string::npos) << text;
  EXPECT_EQ(text.find('<'), std::string::npos) << text;
}

// --- Notifications: what the mail says about the change, and its thread ------

namespace {
notification::state about(const std::string &kind, const std::string &incident = "abc123") {
  notification::state st;
  st.kind = kind;
  st.previous = "WARNING";
  st.since = "2026-12-15 09:00:00";
  st.duration = "1h";
  st.count = 12;
  st.incident = incident;
  return st;
}
smtp::message notification_for(const notification::state &st, std::map<std::string, std::string> options = {},
                               const PB::Commands::QueryResponseMessage::Response &result = disk_result()) {
  options["address"] = "h";
  options["sender"] = "alerts@example.com";
  client::destination_container sender;
  sender.set_host("web01");
  return smtp_client::build_message(smtp_client::connection_data(configured_target(options), sender), result, "2026-12-15 10:00:00", st);
}
}  // namespace

TEST(SmtpNotification, TheDefaultSubjectNamesTheKind) {
  EXPECT_EQ(notification_for(about("problem")).subject, "[PROBLEM] disk_c on web01 is CRITICAL");
  EXPECT_EQ(notification_for(about("reminder")).subject, "[REMINDER] disk_c on web01 is CRITICAL");
  EXPECT_EQ(notification_for(about("change")).subject, "[CHANGE] disk_c on web01 is CRITICAL");
  EXPECT_EQ(notification_for(about("recovery")).subject, "[RECOVERY] disk_c on web01 is CRITICAL");
  EXPECT_EQ(notification_for(notification::state()).subject, "[NSClient++] disk_c on web01 is CRITICAL") << "a result keeps the subject it had";
}

TEST(SmtpNotification, TheBuiltInMailSaysWhatItWasAndSinceWhen) {
  const smtp::message msg = notification_for(about("change"));
  EXPECT_NE(msg.body.find("C: 37.4GB/39.3GB used\n\nWas WARNING; in this state since 2026-12-15 09:00:00 (1h).\n\n  C: used"), std::string::npos) << msg.body;
  EXPECT_NE(msg.html.find(">Since</td><td>2026-12-15 09:00:00 (1h), was WARNING</td>"), std::string::npos) << msg.html;

  notification::state first = about("problem");
  first.previous.clear();
  EXPECT_NE(notification_for(first).body.find("\nIn this state since 2026-12-15 09:00:00 (1h).\n"), std::string::npos) << notification_for(first).body;
}

TEST(SmtpNotification, AResultHasNoSinceLine) {
  const smtp::message msg = notification_for(notification::state());
  EXPECT_EQ(msg.body.find("since"), std::string::npos) << msg.body;
  EXPECT_EQ(msg.html.find(">Since<"), std::string::npos) << msg.html;
}

TEST(SmtpNotification, TheFieldsReachOneLineTemplates) {
  const smtp::message msg = notification_for(about("reminder"), {{"subject", "${kind}/${kind_title}: ${alias} ${previous}->${status} x${count} ${incident}"},
                                                                 {"template", "since ${since} (${duration})"}});
  EXPECT_EQ(msg.subject, "reminder/REMINDER: disk_c WARNING->CRITICAL x12 abc123");
  EXPECT_EQ(msg.body, "since 2026-12-15 09:00:00 (1h)");
  // For a result the state fields are not there, and stay as written.
  EXPECT_EQ(notification_for(notification::state(), {{"template", "${kind} ${since}"}}).body, "result ${since}");
}

TEST(SmtpNotification, TheProblemMailStartsTheThreadAndTheOthersReplyToIt) {
  const smtp::message problem = notification_for(about("problem"));
  EXPECT_EQ(problem.message_id, "<nscp-incident-abc123@example.com>");
  EXPECT_EQ(problem.in_reply_to, "");
  for (const char *kind : {"reminder", "change", "recovery"}) {
    const smtp::message m = notification_for(about(kind));
    EXPECT_EQ(m.message_id, "") << kind << ": a random id of its own, made by send()";
    EXPECT_EQ(m.in_reply_to, "<nscp-incident-abc123@example.com>") << kind;
  }
  const smtp::message result = notification_for(notification::state());
  EXPECT_EQ(result.message_id, "");
  EXPECT_EQ(result.in_reply_to, "");
}

TEST(SmtpNotification, AResultKeptForALaterMailIsBounded) {
  // A result of a sensible size is kept as it is, performance data and all.
  const PB::Commands::QueryResponseMessage::Response sample = smtp_client::sample_result();
  EXPECT_EQ(smtp_client::held_result(sample).SerializeAsString(), sample.SerializeAsString());

  // One a peer made as large as it likes is not.
  PB::Commands::QueryResponseMessage::Response huge;
  huge.set_command(std::string(100000, 'c'));
  huge.set_alias("disk");
  huge.set_result(PB::Common::ResultCode::CRITICAL);
  for (int i = 0; i < 50; ++i) {
    PB::Commands::QueryResponseMessage::Response::Line *line = huge.add_lines();
    line->set_message("line " + std::to_string(i) + " " + std::string(100000, 'x'));
    nscapi::protobuf::functions::parse_performance_data(line, "'C: used'=91%;85;95;0;100");
  }
  const PB::Commands::QueryResponseMessage::Response held = smtp_client::held_result(huge);
  EXPECT_LE(held.ByteSizeLong(), 64u * 1024u);
  EXPECT_EQ(held.alias(), "disk");
  EXPECT_EQ(held.result(), PB::Common::ResultCode::CRITICAL);
  EXPECT_EQ(held.command().size(), 1024u);
  ASSERT_EQ(held.lines_size(), 1);
  EXPECT_EQ(held.lines(0).message().find("line 0 xxx"), 0u);
  EXPECT_NE(held.lines(0).message().find("(cut: the result was larger than 64 KiB)"), std::string::npos);
  EXPECT_EQ(held.lines(0).perf_size(), 0);
}

TEST(SmtpNotification, TheRemovedMailSaysTheCheckStoppedReporting) {
  notification::state st;
  st.kind = "removed";
  st.previous = "CRITICAL";
  st.duration = "2d";
  st.incident = "abc123";
  const smtp::message msg = notification_for(st, {}, smtp_client::removed_result(disk_result()));
  EXPECT_EQ(msg.subject, "[REMOVED] disk_c on web01 is UNKNOWN");
  EXPECT_EQ(msg.message_id, "");
  EXPECT_EQ(msg.in_reply_to, "<nscp-incident-abc123@example.com>") << "in the incident's thread";
  EXPECT_NE(msg.body.find("disk_c on web01 is UNKNOWN\n\nThis check has not reported for 2d and is no longer tracked"), std::string::npos) << msg.body;
  EXPECT_NE(msg.body.find("Last output seen, when it was CRITICAL:\nC: 37.4GB/39.3GB used\n"), std::string::npos) << msg.body;
  EXPECT_EQ(msg.body.find("C: used ="), std::string::npos) << "no stale performance data: " << msg.body;
  EXPECT_EQ(msg.body.find("this state since"), std::string::npos) << msg.body;
  EXPECT_NE(msg.html.find("has not reported for 2d and is no longer tracked"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find("Last output seen, when it was CRITICAL:"), std::string::npos) << msg.html;
  EXPECT_EQ(msg.html.find(">Metric<"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find("#616161"), std::string::npos) << "grey, as an UNKNOWN is";

  // Every other mail is as it was.
  EXPECT_EQ(notification_for(about("problem")).body.find("no longer tracked"), std::string::npos);
}

TEST(SmtpNotification, ARemovedCheckThatWasOkIsAMailOfItsOwn) {
  notification::state st;
  st.kind = "removed";
  st.previous = "OK";
  st.duration = "2d";
  PB::Commands::QueryResponseMessage::Response fine = disk_result("C: 12GB/39.3GB used");
  fine.set_result(PB::Common::ResultCode::OK);
  const smtp::message msg = notification_for(st, {}, smtp_client::removed_result(fine));
  EXPECT_EQ(msg.subject, "[REMOVED] disk_c on web01 is UNKNOWN");
  EXPECT_EQ(msg.message_id, "") << "a random id of its own, made by send()";
  EXPECT_EQ(msg.in_reply_to, "") << "no incident to answer";
  EXPECT_NE(msg.body.find("This check has not reported for 2d and is no longer tracked. If it should"), std::string::npos) << msg.body;
  EXPECT_EQ(msg.body.find("recovery"), std::string::npos) << "there is no incident to recover from: " << msg.body;
  EXPECT_NE(msg.body.find("Last output seen, when it was OK:\nC: 12GB/39.3GB used\n"), std::string::npos) << msg.body;
  EXPECT_EQ(msg.html.find("recovery"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find("Last output seen, when it was OK:"), std::string::npos) << msg.html;
}

TEST(SmtpNotification, WhatIsKeptForARemovalIsSmallAndComesBack) {
  const std::string kept = smtp_client::keep_for_removal(disk_result(), "web01", 512);
  PB::Commands::QueryResponseMessage::Response back;
  std::string host;
  ASSERT_TRUE(smtp_client::restore_for_removal(kept, back, host));
  EXPECT_EQ(host, "web01");
  EXPECT_EQ(back.alias(), "disk_c");
  EXPECT_EQ(back.command(), "check_drivesize");
  EXPECT_EQ(back.result(), PB::Common::ResultCode::CRITICAL);
  ASSERT_EQ(back.lines_size(), 1);
  EXPECT_EQ(back.lines(0).message(), "C: 37.4GB/39.3GB used");
  EXPECT_EQ(back.lines(0).perf_size(), 0);

  // Bounded, whatever the result: it is saved for every open incident.
  PB::Commands::QueryResponseMessage::Response huge = disk_result(std::string(100000, 'x'));
  huge.set_alias(std::string(100000, 'a'));
  for (const std::size_t most : {std::size_t(512), std::size_t(1024)}) {
    const std::string cut = smtp_client::keep_for_removal(huge, std::string(100000, 'h'), most);
    EXPECT_LE(cut.size(), most);
    ASSERT_TRUE(smtp_client::restore_for_removal(cut, back, host)) << "still enough to mail the removal with";
    EXPECT_EQ(back.alias().find("aaaa"), 0u);
    EXPECT_FALSE(back.lines(0).message().empty()) << "some of the output";
  }
  // More room keeps more of the output.
  EXPECT_GT(smtp_client::keep_for_removal(huge, "web01", 1024).size(), smtp_client::keep_for_removal(huge, "web01", 512).size());
  // Output that escapes badly in JSON is cut until it fits, or left out.
  const std::string controls = smtp_client::keep_for_removal(disk_result(std::string(1000, '\x01')), "web01", 512);
  EXPECT_LE(controls.size(), 512u);
  EXPECT_FALSE(controls.empty());
  EXPECT_EQ(smtp_client::keep_for_removal(disk_result(), "web01", 20), "") << "too little room: nothing";

  EXPECT_FALSE(smtp_client::restore_for_removal("not json", back, host));
  EXPECT_FALSE(smtp_client::restore_for_removal("[1]", back, host));
}

// --- The heartbeat: a summary of the target, in no thread ---------------------

namespace {
notification::state heartbeat_about(const std::size_t open) {
  notification::state st;
  st.kind = "heartbeat";
  st.checks = 12;
  st.problems = static_cast<long long>(open);
  st.summary = open == 0 ? "12 checks, no problems" : "12 checks, " + std::to_string(open) + (open == 1 ? " problem" : " problems");
  st.every = "1d";
  if (open > 0) st.open.push_back(notification::incident_line{"disk_c", "CRITICAL", "2026-12-15 09:00:00", "1h"});
  if (open > 1) st.open.push_back(notification::incident_line{"mem", "WARNING", "", ""});
  return st;
}
smtp::message heartbeat_for(const notification::state &st, std::map<std::string, std::string> options = {}) {
  const client::notify::status worst = st.open.empty() ? client::notify::status::ok : client::notify::status::critical;
  return notification_for(st, std::move(options), smtp_client::heartbeat_result(worst));
}
}  // namespace

TEST(SmtpHeartbeat, TheBuiltInSubjectSummarisesTheTarget) {
  EXPECT_EQ(heartbeat_for(heartbeat_about(1)).subject, "[Heartbeat] NSClient++ on web01: 12 checks, 1 problem");
  EXPECT_EQ(heartbeat_for(heartbeat_about(0)).subject, "[Heartbeat] NSClient++ on web01: 12 checks, no problems");
}

TEST(SmtpHeartbeat, ItIsInNoThread) {
  const smtp::message msg = heartbeat_for(heartbeat_about(1));
  EXPECT_EQ(msg.message_id, "") << "a random id of its own, made by send()";
  EXPECT_EQ(msg.in_reply_to, "");
}

TEST(SmtpHeartbeat, TheBuiltInMailListsTheOpenProblems) {
  const smtp::message msg = heartbeat_for(heartbeat_about(2));
  EXPECT_EQ(msg.body,
            "NSClient++ on web01 is running: 12 checks, 2 problems.\n"
            "\n"
            "Open problems:\n"
            "  disk_c is CRITICAL since 2026-12-15 09:00:00 (1h)\n"
            "  mem is WARNING\n"
            "\n"
            "A heartbeat is mailed every 1d while the agent runs. If one does not arrive, the agent is not running or cannot reach the mail "
            "server.\n"
            "\n"
            "-- \n"
            "NSClient++ on web01, 2026-12-15 10:00:00\n");
  EXPECT_NE(msg.html.find("NSClient++ on web01 is running: 12 checks, 2 problems"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find("background:#c62828"), std::string::npos) << "the worst open status: " << msg.html;
  EXPECT_NE(
      msg.html.find("<td style=\"padding:2px 12px 2px 0\">disk_c</td><td style=\"padding:2px 12px 2px 0\">CRITICAL</td><td>2026-12-15 09:00:00 (1h)</td>"),
      std::string::npos)
      << msg.html;
  EXPECT_NE(msg.html.find(">mem</td><td style=\"padding:2px 12px 2px 0\">WARNING</td><td></td>"), std::string::npos) << msg.html;
  EXPECT_EQ(msg.html.find(">Check<"), std::string::npos) << "about no check: " << msg.html;
  EXPECT_EQ(msg.html.find("<pre"), std::string::npos) << msg.html;
}

TEST(SmtpHeartbeat, NothingOpenIsSaidSo) {
  const smtp::message msg = heartbeat_for(heartbeat_about(0));
  EXPECT_NE(msg.body.find("is running: 12 checks, no problems.\n\nNo check has a problem open.\n\nA heartbeat"), std::string::npos) << msg.body;
  EXPECT_EQ(msg.body.find("Open problems"), std::string::npos) << msg.body;
  EXPECT_NE(msg.html.find("background:#2e7d32"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find("No check has a problem open."), std::string::npos) << msg.html;
}

TEST(SmtpHeartbeat, ALongListEndsWithHowManyMore) {
  notification::state st = heartbeat_about(1);
  st.more = 7;
  const smtp::message msg = heartbeat_for(st);
  EXPECT_NE(msg.body.find("  disk_c is CRITICAL since 2026-12-15 09:00:00 (1h)\n  and 7 more\n"), std::string::npos) << msg.body;
  EXPECT_NE(msg.html.find("and 7 more</td>"), std::string::npos) << msg.html;
}

TEST(SmtpHeartbeat, FormatTextSendsTheHeartbeatTextAlone) {
  const smtp::message msg = heartbeat_for(heartbeat_about(1), {{"format", "text"}});
  EXPECT_TRUE(msg.html.empty());
  EXPECT_EQ(msg.body.find("NSClient++ on web01 is running: 12 checks, 1 problem.\n"), 0u) << msg.body;
}

TEST(SmtpHeartbeat, TheAlertSubjectAndTemplatesAreNotUsed) {
  // Written for a check: a heartbeat is not one.
  temp_template html("<p>{{alias}} is {{status}}: {{output}}</p>", ".html");
  temp_template text("{{alias}} is {{status}}");
  const smtp::message msg = heartbeat_for(heartbeat_about(1), {{"subject", "ALERT ${alias} ${status}"},
                                                               {"template file", html.path.string()},
                                                               {"text template file", text.path.string()},
                                                               {"template", "one line ${alias}"}});
  EXPECT_EQ(msg.subject, "[Heartbeat] NSClient++ on web01: 12 checks, 1 problem");
  EXPECT_EQ(msg.body, heartbeat_for(heartbeat_about(1)).body);
  EXPECT_EQ(msg.html, heartbeat_for(heartbeat_about(1)).html);
  // ... and the alert mails do not use the heartbeat's.
  temp_template beat("beat {{summary}}");
  const smtp::message alert = notification_for(about("problem"), {{"heartbeat subject", "HB ${summary}"}, {"heartbeat template file", beat.path.string()}});
  EXPECT_EQ(alert.subject, "[PROBLEM] disk_c on web01 is CRITICAL");
  EXPECT_EQ(alert.body.find("beat"), std::string::npos) << alert.body;
}

TEST(SmtpHeartbeat, AHeartbeatSubjectOfItsOwn) {
  EXPECT_EQ(heartbeat_for(heartbeat_about(1), {{"heartbeat subject", "${kind}: ${host} ${status} ${checks}/${problems} every ${every}"}}).subject,
            "heartbeat: web01 CRITICAL 12/1 every 1d");
  EXPECT_EQ(heartbeat_for(heartbeat_about(1), {{"heartbeat subject", ""}}).subject, "[Heartbeat] NSClient++ on web01: 12 checks, 1 problem")
      << "empty is the built-in one";
}

TEST(SmtpHeartbeat, AHeartbeatTemplateFileOfItsOwn) {
  // Plain text: the body alone.
  temp_template text("{{summary}}{{#open}}\n{{alias}}={{status}}{{/open}}");
  const smtp::message plain = heartbeat_for(heartbeat_about(2), {{"heartbeat template file", text.path.string()}});
  EXPECT_EQ(plain.body, "12 checks, 2 problems\ndisk_c=CRITICAL\nmem=WARNING");
  EXPECT_TRUE(plain.html.empty());

  // HTML: escaped, with its text derived from it.
  temp_template html("<p>{{summary}} &amp; {{#open}}<b>{{alias}}</b>{{/open}}</p>", ".html");
  const smtp::message rich = heartbeat_for(heartbeat_about(1), {{"heartbeat template file", html.path.string()}});
  EXPECT_EQ(rich.html, "<p>12 checks, 1 problem &amp; <b>disk_c</b></p>");
  EXPECT_EQ(rich.body, "12 checks, 1 problem & disk_c\n");
  EXPECT_TRUE(heartbeat_for(heartbeat_about(1), {{"heartbeat template file", html.path.string()}, {"format", "text"}}).html.empty());

  EXPECT_THROW(heartbeat_for(heartbeat_about(1), {{"heartbeat template file", "/nonexistent/nscp/beat.txt"}}), smtp_client::template_exception);
}

TEST(SmtpHeartbeat, AHeartbeatTextTemplateFileOfItsOwn) {
  temp_template text("text: {{summary}}");
  // Beside the built-in heartbeat HTML.
  const smtp::message msg = heartbeat_for(heartbeat_about(1), {{"heartbeat text template file", text.path.string()}});
  EXPECT_EQ(msg.body, "text: 12 checks, 1 problem");
  EXPECT_NE(msg.html.find("is running: 12 checks, 1 problem"), std::string::npos) << msg.html;
  // Beside a heartbeat HTML file of its own.
  temp_template html("<p>{{summary}}</p>", ".html");
  const smtp::message both =
      heartbeat_for(heartbeat_about(1), {{"heartbeat template file", html.path.string()}, {"heartbeat text template file", text.path.string()}});
  EXPECT_EQ(both.html, "<p>12 checks, 1 problem</p>");
  EXPECT_EQ(both.body, "text: 12 checks, 1 problem");
}

TEST(SmtpHeartbeat, ARequestCannotNameTheHeartbeatTemplateFiles) {
  // The same reasoning as `template file`: the agent reads them and mails them.
  for (const char *key : {"heartbeat template file", "heartbeat text template file"}) {
    client::destination_container d = configured_target({{"address", "h"}});
    d.set_string_data(key, "/etc/shadow");
    PB::Common::Host host;
    PB::Common::KeyValue *kvp = host.add_metadata();
    kvp->set_key(key);
    kvp->set_value("/etc/shadow");
    d.apply_host(host);
    const smtp_client::connection_data con(d, client::destination_container());
    EXPECT_EQ(con.heartbeat_template_file, "") << key;
    EXPECT_EQ(con.heartbeat_text_template_file, "") << key;

    smtp_handler::options_reader_impl reader;
    boost::program_options::options_description desc;
    client::destination_container source, data;
    reader.process(desc, source, data);
    EXPECT_EQ(desc.find_nothrow(key, false), nullptr) << key;
  }
  // A configured target can.
  const smtp_client::connection_data con(configured_target({{"address", "h"}, {"heartbeat template file", "/srv/beat.html"}}), client::destination_container());
  EXPECT_EQ(con.heartbeat_template_file, "/srv/beat.html");
}

TEST(SmtpHeartbeat, EveryAlertMailIsAsItWas) {
  for (const char *kind : {"problem", "reminder", "change", "recovery", "removed"}) {
    const smtp::message m = notification_for(about(kind));
    EXPECT_EQ(m.body.find("heartbeat"), std::string::npos) << kind << ": " << m.body;
    EXPECT_EQ(m.html.find("heartbeat"), std::string::npos) << kind;
    EXPECT_EQ(m.html.find("is running"), std::string::npos) << kind;
  }
}

// ============================================================================
// include context: the machine's diagnostics in the mail
// ============================================================================

namespace {

// Two tables as a diagnostics snapshot has them: one with rows of every cell
// type, one with none.
PB::Diagnostics::DiagnosticsMessage sample_snapshot(const std::string &process = "acme-indexer") {
  PB::Diagnostics::DiagnosticsMessage snapshot;
  PB::Diagnostics::Section *top = snapshot.add_sections();
  top->set_name("processes.top_cpu");
  top->set_description("Processes using the most CPU over the last second");
  const auto column = [top](const std::string &name, const PB::Diagnostics::Column::Type type, const std::string &unit = "") {
    PB::Diagnostics::Column *c = top->add_columns();
    c->set_name(name);
    c->set_type(type);
    c->set_unit(unit);
  };
  column("name", PB::Diagnostics::Column::STRING);
  column("pid", PB::Diagnostics::Column::INT);
  column("cpu", PB::Diagnostics::Column::FLOAT, "percent");
  column("started", PB::Diagnostics::Column::TIMESTAMP);
  column("elevated", PB::Diagnostics::Column::BOOL);
  PB::Diagnostics::Row *row = top->add_rows();
  row->add_cells()->set_s(process);
  row->add_cells()->set_i(4711);
  row->add_cells()->set_f(87.5);
  row->add_cells()->set_i(1797328800);  // 2026-12-15T10:00:00Z
  row->add_cells()->set_b(true);
  row = top->add_rows();
  row->add_cells()->set_s("sh");
  row->add_cells()->set_i(9);
  // A missing value, and a row shorter than the table.
  row->add_cells();

  PB::Diagnostics::Section *services = snapshot.add_sections();
  services->set_name("services.problems");
  services->add_columns()->set_name("name");
  services->add_columns()->set_name("state");
  return snapshot;
}

notification::context sample_tables(const std::string &process = "acme-indexer") {
  notification::context c = smtp_client::diagnostics_tables(sample_snapshot(process));
  c.captured = "2026-12-15 09:59:58";
  return notification::cap_context(c);
}

smtp::message message_with(const notification::context *extra, std::map<std::string, std::string> options = {},
                           const notification::state &st = notification::state()) {
  options["address"] = "h";
  client::destination_container sender;
  sender.set_host("web01");
  return smtp_client::build_message(smtp_client::connection_data(configured_target(options), sender), disk_result(), "2026-12-15 10:00:00", st, extra);
}

}  // namespace

TEST(SmtpContext, ASnapshotBecomesTablesOfText) {
  const notification::context c = smtp_client::diagnostics_tables(sample_snapshot());
  ASSERT_EQ(c.tables.size(), 2u);
  EXPECT_EQ(c.tables[0].name, "processes.top_cpu");
  EXPECT_EQ(c.tables[0].title, "Processes using the most CPU over the last second");
  EXPECT_EQ(c.tables[0].columns, (std::vector<std::string>{"name", "pid", "cpu (percent)", "started", "elevated"}));
  ASSERT_EQ(c.tables[0].rows.size(), 2u);
  EXPECT_EQ(c.tables[0].rows[0], (std::vector<std::string>{"acme-indexer", "4711", "87.5", "2026-12-15T10:00:00Z", "true"}));
  EXPECT_EQ(c.tables[0].rows[1], (std::vector<std::string>{"sh", "9", "", "", ""}));
  // A table nobody described is called what it is named.
  EXPECT_EQ(c.tables[1].title, "services.problems");
  EXPECT_TRUE(c.tables[1].rows.empty());
}

TEST(SmtpContext, ATableThatCouldNotBeCollectedSaysSo) {
  PB::Diagnostics::DiagnosticsMessage snapshot = sample_snapshot();
  snapshot.mutable_sections(1)->set_error("the service manager did not answer");
  EXPECT_EQ(smtp_client::diagnostics_tables(snapshot).tables[1].title, "services.problems (not collected: the service manager did not answer)");
}

TEST(SmtpContext, TheBuiltInMailPrintsTheTablesAfterThePerformanceData) {
  const notification::context c = sample_tables();
  const smtp::message msg = message_with(&c);

  EXPECT_EQ(msg.body,
            "disk_c on web01 is CRITICAL\n"
            "\n"
            "C: 37.4GB/39.3GB used\n"
            "\n"
            "  C: used = 37.4GB\n"
            "\n"
            "Diagnostics of the agent's machine, taken 2026-12-15 09:59:58:\n"
            "\n"
            "Processes using the most CPU over the last second\n"
            "  name          pid   cpu (percent)  started               elevated\n"
            "  acme-indexer  4711  87.5           2026-12-15T10:00:00Z  true\n"
            "  sh            9\n"
            "\n"
            "services.problems\n"
            "  (no rows)\n"
            "\n"
            "-- \n"
            "NSClient++ on web01, check \"check_drivesize\", 2026-12-15 10:00:00\n");

  const std::string::size_type perf = msg.html.find(">C: used</td>");
  const std::string::size_type heading = msg.html.find("Diagnostics of the agent's machine, taken 2026-12-15 09:59:58</div>");
  const std::string::size_type footer = msg.html.find("NSClient++ on web01, 2026-12-15 10:00:00</div>");
  ASSERT_NE(perf, std::string::npos) << msg.html;
  ASSERT_NE(heading, std::string::npos) << msg.html;
  ASSERT_NE(footer, std::string::npos) << msg.html;
  EXPECT_LT(perf, heading);
  EXPECT_LT(heading, footer);
  EXPECT_NE(msg.html.find("<div style=\"margin:12px 0 4px;font-weight:600\">Processes using the most CPU over the last second</div>\n"), std::string::npos)
      << msg.html;
  EXPECT_NE(msg.html.find("<tr style=\"text-align:left;color:#666\"><th style=\"padding:2px 12px 2px 0\">name</th><th style=\"padding:2px 12px 2px 0\">pid</th>"
                          "<th style=\"padding:2px 12px 2px 0\">cpu (percent)</th>"),
            std::string::npos)
      << msg.html;
  EXPECT_NE(msg.html.find("    <tr><td style=\"padding:2px 12px 2px 0\">acme-indexer</td><td style=\"padding:2px 12px 2px 0\">4711</td>"
                          "<td style=\"padding:2px 12px 2px 0\">87.5</td>"),
            std::string::npos)
      << msg.html;
  // A row is as wide as its table, empty cells included.
  EXPECT_NE(msg.html.find("<td style=\"padding:2px 12px 2px 0\">9</td><td style=\"padding:2px 12px 2px 0\"></td><td style=\"padding:2px 12px 2px 0\"></td>"
                          "<td style=\"padding:2px 12px 2px 0\"></td></tr>\n"),
            std::string::npos)
      << msg.html;
  EXPECT_NE(msg.html.find("services.problems</div>\n  <div style=\"color:#666;font-size:13px\">(no rows)</div>\n"), std::string::npos) << msg.html;
  EXPECT_EQ(msg.html.find("more rows"), std::string::npos);
  EXPECT_EQ(msg.html.find("truncated"), std::string::npos);
}

TEST(SmtpContext, AMailWithoutContextIsWhatItWasBefore) {
  // The exact bodies of the tests above (SmtpDefaultMail) are unchanged; and
  // no context, an empty one and none at all are the same mail.
  const smtp::message before = message_for({});
  const notification::context nothing;
  for (const notification::context *extra : {static_cast<const notification::context *>(nullptr), &nothing}) {
    const smtp::message msg = message_with(extra);
    EXPECT_EQ(msg.body, before.body);
    EXPECT_EQ(msg.html, before.html);
  }
  EXPECT_EQ(before.body.find("Diagnostics"), std::string::npos);
  EXPECT_EQ(before.html.find("Diagnostics"), std::string::npos);
  // The same for a mail about a change of state.
  const notification::context c = sample_tables();
  for (const char *kind : {"problem", "reminder", "change", "recovery", "removed"}) {
    const smtp::message plain = notification_for(about(kind));
    EXPECT_EQ(plain.body.find("Diagnostics"), std::string::npos) << kind;
    EXPECT_EQ(plain.html.find("Diagnostics"), std::string::npos) << kind;
    const smtp::message with = message_with(&c, {{"sender", "alerts@example.com"}}, about(kind));
    EXPECT_EQ(with.body.compare(0, plain.body.find("\n-- \n"), plain.body, 0, plain.body.find("\n-- \n")), 0)
        << kind << ": everything before the context is as it was\n"
        << with.body;
  }
}

TEST(SmtpContext, WhatWasLeftOutIsSaid) {
  PB::Diagnostics::DiagnosticsMessage snapshot;
  for (int t = 0; t < 12; ++t) {
    PB::Diagnostics::Section *s = snapshot.add_sections();
    s->set_name("table" + std::to_string(t));
    s->add_columns()->set_name("n");
    for (int r = 0; r < (t == 0 ? 23 : 1); ++r) s->add_rows()->add_cells()->set_i(r);
  }
  const notification::context c = notification::cap_context(smtp_client::diagnostics_tables(snapshot));
  const smtp::message msg = message_with(&c);

  EXPECT_NE(msg.body.find("  19\n  and 3 more rows\n\ntable1\n"), std::string::npos) << msg.body;
  EXPECT_NE(msg.body.find("table9\n  n\n  0\n\n(context truncated: not everything that was collected fits in a mail)\n\n-- \n"), std::string::npos) << msg.body;
  EXPECT_EQ(msg.body.find("table10"), std::string::npos) << msg.body;
  EXPECT_NE(msg.html.find("<div style=\"color:#666;font-size:13px\">and 3 more rows</div>\n"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find(">(context truncated: not everything that was collected fits in a mail)</div>\n"), std::string::npos) << msg.html;
  EXPECT_EQ(msg.html.find("table10"), std::string::npos);
}

TEST(SmtpContext, ACellIsEscapedInTheHtmlAndCannotBreakOutOfItsLine) {
  // What a process calls itself is not the agent's to trust.
  const std::string hostile = "<script>alert('x')</script>\r\nBcc: attacker@example.com\r\n\r\n.\r\n<img src=x onerror=y> & \"q\"";
  const notification::context c = sample_tables(hostile);
  const smtp::message msg = message_with(&c);

  EXPECT_EQ(msg.html.find("<script"), std::string::npos) << msg.html;
  EXPECT_EQ(msg.html.find("<img"), std::string::npos) << msg.html;
  EXPECT_NE(msg.html.find("<td style=\"padding:2px 12px 2px 0\">&lt;script&gt;alert(&#39;x&#39;)&lt;/script&gt; ..."), std::string::npos) << msg.html;
  // The prompt's rendering, which this reuses, shows a cell up to its first
  // line break; nothing after it is in the mail, in either form.
  for (const std::string *body : {&msg.body, &msg.html}) {
    EXPECT_EQ(body->find("Bcc:"), std::string::npos) << *body;
    EXPECT_EQ(body->find('\r'), std::string::npos) << *body;
    EXPECT_EQ(body->find("onerror"), std::string::npos) << *body;
  }
  EXPECT_NE(msg.body.find("\n  <script>alert('x')</script> ...  4711  87.5"), std::string::npos) << msg.body;

  // And a cell that reaches the document with a line break in it - a table
  // from somewhere else than a snapshot - is one line all the same.
  notification::context raw;
  notification::context_table t;
  t.name = "t";
  t.title = "one\r\ntwo";
  t.columns = {"c"};
  t.rows = {{"a\r\nSubject: b\n.\n<b>c</b>"}};
  raw.tables = {t};
  const notification::context capped = notification::cap_context(raw);
  const smtp::message other = message_with(&capped);
  EXPECT_NE(other.body.find("\none  two\n  c\n  a  Subject: b . <b>c</b>\n\n-- \n"), std::string::npos) << other.body;
  EXPECT_NE(other.html.find("<td style=\"padding:2px 12px 2px 0\">a  Subject: b . &lt;b&gt;c&lt;/b&gt;</td>"), std::string::npos) << other.html;
}

TEST(SmtpContext, ATemplateFileGetsTheSameTables) {
  const temp_template file(
      "{{#has_context}}{{#context.tables}}{{name}}: {{#rows}}{{#.}}[{{.}}]{{/.}};{{/rows}}\n{{/context.tables}}{{/has_context}}"
      "{{^has_context}}none{{/has_context}}",
      ".txt");
  const notification::context c = sample_tables();
  EXPECT_EQ(message_with(&c, {{"template file", file.path.string()}}).body,
            "processes.top_cpu: [acme-indexer][4711][87.5][2026-12-15T10:00:00Z][true];[sh][9][][][];\nservices.problems: \n");
  EXPECT_EQ(message_with(nullptr, {{"template file", file.path.string()}}).body, "none");
}

TEST(SmtpContext, AHeartbeatNeverCarriesIt) {
  const notification::context c = sample_tables();
  notification::state st;
  st.kind = "heartbeat";
  st.summary = "1 check, 0 problems";
  st.every = "24h";
  const smtp::message with = message_with(&c, {}, st);
  const smtp::message without = message_with(nullptr, {}, st);
  EXPECT_EQ(with.body, without.body);
  EXPECT_EQ(with.html, without.html);
}

TEST(SmtpContext, TheSettingIsNoneOrDiagnostics) {
  smtp_client::context_mode mode = smtp_client::context_mode::diagnostics;
  EXPECT_TRUE(smtp_client::parse_context_mode("", mode));
  EXPECT_EQ(mode, smtp_client::context_mode::none);
  EXPECT_TRUE(smtp_client::parse_context_mode("none", mode));
  EXPECT_EQ(mode, smtp_client::context_mode::none);
  EXPECT_TRUE(smtp_client::parse_context_mode(" Diagnostics ", mode));
  EXPECT_EQ(mode, smtp_client::context_mode::diagnostics);
  // Not built: a metrics snapshot is thousands of keys with no mail to put
  // them in. Anything unknown is none, and said to be unknown.
  for (const char *value : {"metrics", "all", "true", "diagnostic"}) {
    mode = smtp_client::context_mode::diagnostics;
    EXPECT_FALSE(smtp_client::parse_context_mode(value, mode)) << value;
    EXPECT_EQ(mode, smtp_client::context_mode::none) << value;
  }
}

TEST(SmtpContext, OnlyAMailThatSaysSomethingIsWrongCarriesIt) {
  using PB::Common::ResultCode;
  for (const char *kind : {"problem", "change", "reminder"}) EXPECT_TRUE(smtp_client::wants_context(kind, ResultCode::CRITICAL)) << kind;
  for (const char *kind : {"recovery", "removed", "heartbeat"}) {
    EXPECT_FALSE(smtp_client::wants_context(kind, ResultCode::OK)) << kind;
    EXPECT_FALSE(smtp_client::wants_context(kind, ResultCode::UNKNOWN)) << kind;
  }
  EXPECT_TRUE(smtp_client::wants_context("result", ResultCode::WARNING));
  EXPECT_TRUE(smtp_client::wants_context("result", ResultCode::CRITICAL));
  EXPECT_TRUE(smtp_client::wants_context("result", ResultCode::UNKNOWN));
  EXPECT_FALSE(smtp_client::wants_context("result", ResultCode::OK));
}

// --- Reading it from the core -------------------------------------------------

namespace {

// The failed-check log as the core answers for it: one entry, the newest.
struct fake_failures {
  std::int64_t timestamp = 1000;
  PB::Failures::DiagnosticsContext::State listed = PB::Failures::DiagnosticsContext::CAPTURED;
  PB::Failures::DiagnosticsContext::State held = PB::Failures::DiagnosticsContext::CAPTURED;
  bool has_entry = true;
  bool answers = true;
  bool garbage = false;
  bool entry_gone = false;
  std::vector<std::string> calls;

  std::string answer(const bool with_snapshot, const PB::Failures::DiagnosticsContext::State state) const {
    if (!answers) return "";
    if (garbage) return "\xFF\xFF not a message";
    PB::Failures::FailuresResponseMessage message;
    PB::Failures::FailuresResponseMessage::Response *payload = message.add_payload();
    payload->set_enabled(true);
    if (has_entry && !(with_snapshot && entry_gone)) {
      PB::Failures::FailedCheck *entry = payload->add_entries();
      entry->set_index(7);
      entry->set_timestamp(timestamp);
      entry->mutable_diagnostics()->set_state(state);
      entry->mutable_diagnostics()->set_captured_at(timestamp - 2);
      if (with_snapshot && state == PB::Failures::DiagnosticsContext::CAPTURED) entry->mutable_diagnostics()->mutable_snapshot()->CopyFrom(sample_snapshot());
    }
    return message.SerializeAsString();
  }
  smtp_client::failure_source source() {
    return smtp_client::failure_source{[this](const unsigned long long since, const unsigned int limit) {
                                         calls.push_back("list " + std::to_string(since) + " " + std::to_string(limit));
                                         return answer(false, listed);
                                       },
                                       [this](const unsigned long long index) {
                                         calls.push_back("entry " + std::to_string(index));
                                         return answer(true, held);
                                       }};
  }
};

}  // namespace

TEST(SmtpContextRead, TheNewestFailuresSnapshotIsRead) {
  fake_failures core;
  notification::context out;
  std::string why;
  ASSERT_TRUE(smtp_client::read_failure_context(core.source(), 1003, out, why)) << why;
  // The newest entry is asked for, then that entry with its snapshot.
  EXPECT_EQ(core.calls, (std::vector<std::string>{"list 0 1", "entry 7"}));
  ASSERT_EQ(out.tables.size(), 2u);
  EXPECT_EQ(out.tables[0].name, "processes.top_cpu");
  EXPECT_EQ(out.captured, notification::format_local_time(998));
  EXPECT_FALSE(out.truncated);
}

TEST(SmtpContextRead, AFailureTooFarFromTheResultIsNotItsContext) {
  for (const std::time_t received : {std::time_t(880), std::time_t(1120)}) {
    fake_failures core;
    notification::context out;
    std::string why;
    EXPECT_TRUE(smtp_client::read_failure_context(core.source(), received, out, why)) << "120 seconds either way is the same moment: " << why;
  }
  for (const std::time_t received : {std::time_t(879), std::time_t(1121), std::time_t(5000)}) {
    fake_failures core;
    notification::context out;
    std::string why;
    EXPECT_FALSE(smtp_client::read_failure_context(core.source(), received, out, why)) << received;
    EXPECT_NE(why.find("away from the result"), std::string::npos) << why;
    EXPECT_TRUE(out.empty());
    // The snapshot is not fetched to find that out.
    EXPECT_EQ(core.calls, (std::vector<std::string>{"list 0 1"}));
  }
  // A result restored after a restart has no receive time.
  fake_failures core;
  notification::context out;
  std::string why;
  EXPECT_FALSE(smtp_client::read_failure_context(core.source(), 0, out, why));
  EXPECT_TRUE(core.calls.empty());
}

TEST(SmtpContextRead, WhateverCannotBeReadIsNoContextAndAReason) {
  const auto read = [](fake_failures &core) {
    notification::context out;
    std::string why;
    EXPECT_FALSE(smtp_client::read_failure_context(core.source(), 1000, out, why));
    EXPECT_TRUE(out.empty());
    EXPECT_FALSE(why.empty());
    return why;
  };
  {
    // A core that predates the call answers nothing.
    fake_failures core;
    core.answers = false;
    EXPECT_NE(read(core).find("did not answer"), std::string::npos);
  }
  {
    fake_failures core;
    core.garbage = true;
    EXPECT_NE(read(core).find("could not be read"), std::string::npos);
  }
  {
    fake_failures core;
    core.has_entry = false;
    EXPECT_NE(read(core).find("no entry"), std::string::npos);
  }
  for (const auto state : {PB::Failures::DiagnosticsContext::DISABLED, PB::Failures::DiagnosticsContext::NONE, PB::Failures::DiagnosticsContext::EVICTED,
                           PB::Failures::DiagnosticsContext::TOO_LARGE}) {
    // `capture diagnostics` off, no round yet, released, too large.
    fake_failures core;
    core.listed = state;
    const std::string why = read(core);
    EXPECT_NE(why.find("has no diagnostics"), std::string::npos) << why;
    EXPECT_EQ(core.calls.size(), 1u);
  }
  {
    // Released between the two calls.
    fake_failures core;
    core.held = PB::Failures::DiagnosticsContext::EVICTED;
    EXPECT_NE(read(core).find("are gone (evicted)"), std::string::npos);
  }
  {
    // The entry itself fell out of the log between the two calls.
    fake_failures core;
    core.entry_gone = true;
    EXPECT_NE(read(core).find("no entry"), std::string::npos);
  }
  {
    notification::context out;
    std::string why;
    EXPECT_FALSE(smtp_client::read_failure_context(smtp_client::failure_source(), 1000, out, why));
  }
}
