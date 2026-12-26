// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/program_options.hpp>
#include <client/command_line_parser.hpp>
#include <memory>
#include <nscapi/nscapi_targets.hpp>
#include <nscapi/settings/helper.hpp>

#include "default_templates.hpp"

namespace smtp_handler {
namespace sh = nscapi::settings_helper;
// The header used to borrow these aliases from whatever included it
// (SMTPClient.h happens to declare both at global scope), which left it
// uncompilable on its own and so untestable.
namespace po = boost::program_options;

struct smtp_target_object : nscapi::targets::target_object {
  typedef target_object parent;

  smtp_target_object(const std::string& alias, const std::string& path) : parent(alias, path) {
    set_property_int("timeout", 30);
    set_property_string("address", "smtp://smtp.example.com:587");
    set_property_string("security", "starttls");
    set_property_string("sender", "nscp@localhost");
    set_property_string("recipient", "nscp@localhost");
    set_property_string("subject", smtp_client::defaults::subject);
    // No `template`: a target that names none sends the shipped default mail.
    set_property_string("notify", "all");
    set_property_string("confirm", "1");
    set_property_string("remind every", "0");
    set_property_string("minimum status", "warning");
    set_property_string("forget after", "48h");
    set_property_bool("notify removed", false);
    set_property_string("heartbeat", "0");
    set_property_string("heartbeat subject", smtp_client::defaults::heartbeat_subject);
    set_property_string("include context", "none");
    // No heartbeat template files: the built-in heartbeat mail.
  }
  smtp_target_object(const nscapi::settings_objects::object_instance& other, const std::string& alias, const std::string& path) : parent(other, alias, path) {}

  void read(const nscapi::settings_helper::settings_impl_interface_ptr proxy, const bool oneliner, const bool is_sample) override {
    parent::read(proxy, oneliner, is_sample);

    nscapi::settings_helper::settings_registry settings(proxy);

    nscapi::settings_helper::path_extension root_path = settings.path(get_path());
    if (is_sample) root_path.set_sample();

    root_path
        .add_key()

        .add_string("sender", sh::string_fun_key([this](auto value) { this->set_property_string("sender", value); }, "nscp@localhost"), "SENDER",
                    "Envelope sender / From: header. Use a real address (e.g. alerts@example.com) - public providers like Gmail and Microsoft 365 reject "
                    "submissions where From: differs from the authenticated mailbox.")

        .add_string("recipient", sh::string_fun_key([this](auto value) { this->set_property_string("recipient", value); }, "nscp@localhost"), "RECIPIENT",
                    "Who the mail goes to: one address, or several separated by commas. Every address gets the same mail and is listed in its To: "
                    "header. If the server refuses one of them the mail is not sent to any.")

        .add_string("subject", sh::string_fun_key([this](auto value) { this->set_property_string("subject", value); }, smtp_client::defaults::subject),
                    "SUBJECT",
                    "Subject template, one line. ${name} (or %(name), or the older %name%) is replaced with a field of the result: host, time, alias "
                    "(the schedule's name, or the command), command, status (OK, WARNING, CRITICAL, UNKNOWN), output (the check's text without "
                    "performance data), perfdata, and message (both, as the Nagios plugin string). %source% is the same as ${alias}.")

        .add_string("template", sh::string_fun_key([this](auto value) { this->set_property_string("template", value); }, ""), "TEMPLATE",
                    "A one-line body template, sent as plain text. The same fields and syntax as `subject`; write \\n for a line break. Empty (the "
                    "default) sends the built-in mail: the check, its status, its output and a table of its performance data, as HTML with a "
                    "plain-text alternative. Ignored when `template file` is set.")

        .add_string("format", sh::string_fun_key([this](auto value) { this->set_property_string("format", value); }, "html"), "FORMAT",
                    "`html` (default) sends an HTML body with a plain-text alternative, when the template is an HTML one: the built-in mail, or "
                    "an .html `template file`. `text` sends the plain text alone.")

        // Deliberately not a submit_smtp option: a caller able to run the
        // command would otherwise be able to have the agent read any file it
        // can open and mail it out. Leaving the option out is not what keeps
        // a request from setting it, though - header metadata and bare
        // key=value tokens reach the same data map options do. The key is a
        // settings-only one (client::is_settings_only_key), which the
        // container keeps where a request cannot write.
        .add_string("template file", sh::path_fun_key([this](auto value) { this->set_property_string("template file", value); }, ""), "TEMPLATE FILE",
                    "A Mustache template file for the body, for when one line is not enough: {{name}} prints a field, {{#name}}...{{/name}} repeats "
                    "for each item of a list (lines, and perf inside a line) or prints when the field is set, {{^name}}...{{/name}} prints when it is "
                    "not. The fields are those of `subject`, plus is_ok, is_warning, is_critical, is_unknown, is_problem, has_perf and lines. A file "
                    "named .html or .htm is an HTML body: its values are escaped, and it is sent with a plain-text alternative beside it. Any other "
                    "file is sent as plain text. When set it replaces `template`.")

        // Settings-only for the same reason as `template file`.
        .add_string("text template file", sh::path_fun_key([this](auto value) { this->set_property_string("text template file", value); }, ""),
                    "TEXT TEMPLATE FILE",
                    "A Mustache template file for the plain-text alternative of an HTML body. Without it the text is the HTML with its tags "
                    "removed (or the built-in text, beside the built-in HTML).")

        .add_string("username", sh::string_fun_key([this](auto value) { this->set_property_string("username", value); }, ""), "AUTH USERNAME",
                    "SMTP AUTH username. Empty disables auth (only valid for unauthenticated relays). For Gmail use the full Google account address; for "
                    "Microsoft 365 use the UPN. App passwords work for both.")

        .add_password("password", sh::string_fun_key([this](auto value) { this->set_property_string("password", value); }, ""), "AUTH PASSWORD",
                      "SMTP AUTH password. Stored sensitive. Credentials are only sent over a TLS / STARTTLS-secured connection; a submission with a "
                      "password configured and security=none fails instead of sending them in clear.")

        .add_string("security", sh::string_fun_key([this](auto value) { this->set_property_string("security", value); }, "starttls"), "TRANSPORT SECURITY",
                    "Connection security. `starttls` (default, port 587) connects in clear and upgrades to TLS before AUTH; `tls` (alias `ssl`) connects "
                    "with TLS immediately (port 465); `none` is plain SMTP and is only safe for trusted internal relays.")

        .add_string("ca", sh::path_fun_key([this](auto value) { this->set_property_string("ca", value); }, "${ca-path}"), "CA",
                    "Certificate authority bundle used to verify the submission server's certificate. Defaults to the agent's trusted bundle: the "
                    "distribution's CA store on unix, and the exported Windows ROOT store on Windows. Set to `none` to fall back to OpenSSL's built-in "
                    "default paths, which on Windows do not include the system certificate store.")

        .add_string("ehlo-hostname", sh::string_fun_key([this](auto value) { this->set_property_string("ehlo-hostname", value); }, ""), "EHLO HOSTNAME",
                    "Hostname to advertise in EHLO. Defaults to the agent's hostname; some submission services require a real FQDN here.")

        .add_bool("insecure-skip-verify", sh::bool_fun_key([this](auto value) { this->set_property_bool("insecure-skip-verify", value); }, false),
                  "SKIP TLS CERT VERIFY",
                  "When true, skip certificate validation on the server. Only safe for self-signed test environments; never set this on a production "
                  "submission service.")

        .add_bool("allow recipient override", sh::bool_fun_key([this](auto value) { this->set_property_bool("allow recipient override", value); }, false),
                  "ALLOW RECIPIENT OVERRIDE",
                  "Let a request choose `recipient=` and `sender=` while this target's configured AUTH credentials are used. Off by default: the agent "
                  "holds the mailbox credentials, so a caller able to run submit_smtp would otherwise be able to send mail of their choosing through the "
                  "operator's authenticated account. Only consulted when the target carries a password: a request that supplies its own credentials, and "
                  "one that keeps the configured addresses, are unaffected. `allow host override = true` implies this.")

        // Read by SMTPClient::handleNotification from the configured target
        // only (client::notify::parse_policy): they decide what a result on
        // the channel turns into, so nothing a request carries changes them.
        .add_string("notify", sh::string_fun_key([this](auto value) { this->set_property_string("notify", value); }, "all"), "NOTIFY",
                    "Which results become mail. `all` (default) sends every result that reaches the channel, as it arrives. `changes` sends one "
                    "mail when a check goes into a problem status (kind `problem`), one when it moves to another problem status (`change`, e.g. "
                    "WARNING to CRITICAL), one when it is OK again (`recovery`), a `reminder` while it stays the same if `remind every` is set, and "
                    "with `notify removed` one when it stops reporting (`removed`). "
                    "Mails are then sent from a queue, retried until the server takes them, and threaded per incident. Only results on the channel "
                    "are tracked: submit_smtp and `nscp smtp test` always send at once.")

        .add_string("confirm", sh::string_fun_key([this](auto value) { this->set_property_string("confirm", value); }, "1"), "CONFIRM",
                    "With `notify = changes`: how many results in a row a status takes before it counts (default 1). A check that changes status "
                    "more often than this sends nothing. The first results after a restart are not counted when they are UNKNOWN.")

        .add_string("remind every", sh::string_fun_key([this](auto value) { this->set_property_string("remind every", value); }, "0"), "REMIND EVERY",
                    "With `notify = changes`: how long a problem may last before it is mailed again as a reminder, e.g. 4h or 30m. 0 (default) "
                    "never reminds.")

        .add_string("minimum status", sh::string_fun_key([this](auto value) { this->set_property_string("minimum status", value); }, "warning"),
                    "MINIMUM STATUS",
                    "With `notify = changes`: the least a problem has to be to be mailed: `warning` (default, any problem), `unknown` (UNKNOWN or "
                    "CRITICAL) or `critical`. A problem below it opens no incident, so its recovery is not mailed either.")

        .add_string("forget after", sh::string_fun_key([this](auto value) { this->set_property_string("forget after", value); }, "48h"), "FORGET AFTER",
                    "With `notify = changes`: how long a check may go without a result before it counts as removed and is forgotten, e.g. 48h "
                    "(default) or 8d. Set it longer than the longest interval of the checks the target is sent, or a check that runs less often is "
                    "forgotten between its runs. 0 never forgets. Time the agent was not running does not count.")

        .add_bool("notify removed", sh::bool_fun_key([this](auto value) { this->set_property_bool("notify removed", value); }, false), "NOTIFY REMOVED",
                  "With `notify = changes`: mail every tracked check that stops reporting (see `forget after`) once more before it is forgotten, "
                  "as kind `removed` with status UNKNOWN - in its incident's thread when one is open, as a mail of its own otherwise. Removing many "
                  "schedules at once sends one mail per check. Off (default) only logs a warning for a check with an incident open.")

        .add_string("heartbeat", sh::string_fun_key([this](auto value) { this->set_property_string("heartbeat", value); }, "0"), "HEARTBEAT",
                    "With `notify = changes`: how often to mail a summary of the target even when nothing changed, e.g. 24h, so that a "
                    "mail that does not arrive says the agent is not running or cannot reach the server. Kind `heartbeat`: how many checks "
                    "are tracked and the incidents open. Counted from the last heartbeat, or from when the target started; none is sent at "
                    "start-up. 0 (default) sends none. Ignored, with an error in the log, on a target with `notify = all`.")

        // The heartbeat's own subject and body: it is about the target, not a
        // check, and never uses `subject`, `template` or `template file`.
        .add_string("heartbeat subject",
                    sh::string_fun_key([this](auto value) { this->set_property_string("heartbeat subject", value); }, smtp_client::defaults::heartbeat_subject),
                    "HEARTBEAT SUBJECT",
                    "Subject template of a heartbeat mail, one line, with the syntax of `subject`. Its fields are host, time, status (OK, or the "
                    "worst problem open), kind_title, summary (\"12 checks, 1 problem\"), checks, problems and every. Empty sends the built-in "
                    "subject.")

        // Settings-only for the same reason as `template file`.
        .add_string("heartbeat template file", sh::path_fun_key([this](auto value) { this->set_property_string("heartbeat template file", value); }, ""),
                    "HEARTBEAT TEMPLATE FILE",
                    "A Mustache template file for the body of a heartbeat mail, as `template file` is for an alert: an .html or .htm file is an HTML "
                    "body with a plain-text alternative, any other file plain text. Besides the fields of `heartbeat subject` it has has_open, "
                    "open (alias, status, since, duration for each open problem) and more. Empty (the default) sends the built-in heartbeat mail.")

        .add_string("heartbeat text template file",
                    sh::path_fun_key([this](auto value) { this->set_property_string("heartbeat text template file", value); }, ""),
                    "HEARTBEAT TEXT TEMPLATE FILE",
                    "A Mustache template file for the plain-text alternative of an HTML heartbeat body. Without it the text is the HTML with its "
                    "tags removed (or the built-in heartbeat text, beside the built-in heartbeat HTML).")

        // Read by SMTPClient from the configured target only, like `notify`:
        // what leaves the host with a mail is the operator's to decide, not
        // a request's.
        .add_string("include context", sh::string_fun_key([this](auto value) { this->set_property_string("include context", value); }, "none"),
                    "INCLUDE CONTEXT",
                    "What a mail about a problem says about the machine besides the check's own output. `none` (default) adds nothing. "
                    "`diagnostics` adds the tables of the core's latest diagnostics snapshot - the processes using the most CPU and memory, and "
                    "whatever else the loaded modules collect - as they were when the latest check failed. It needs `capture diagnostics = true` "
                    "under /settings/core/failed checks, and is added to a problem, change or reminder mail, and to a result that is not OK on a "
                    "target with `notify = all`; never to a recovery, an OK result, a heartbeat or `nscp smtp test`. The tables are cut to what a "
                    "mail carries (10 tables, 20 rows each) and left out when the latest failure is more than two minutes from the result. They "
                    "name processes, services with their executables and accounts, and quote event log messages and the output of other failed "
                    "checks, all of which then leave the host with the mail.");

    // Without these the keys above are declared but never registered or read:
    // the core reported them as "not used by any loaded module" and every
    // target went out with the constructor defaults.
    settings.register_all();
    settings.notify();
  }
};

struct options_reader_impl : client::options_reader_interface {
  nscapi::settings_objects::object_instance create(std::string alias, std::string path) override { return std::make_shared<smtp_target_object>(alias, path); }
  nscapi::settings_objects::object_instance clone(nscapi::settings_objects::object_instance parent, const std::string alias, const std::string path) override {
    return std::make_shared<smtp_target_object>(parent, alias, path);
  }

  // `source` is unused: --source-host / --sender-host are registered once by
  // add_common_options() against the source container. Registering them here
  // as well made program_options treat both names as ambiguous, so neither
  // could be used on an SMTP command at all.
  void process(boost::program_options::options_description& desc, client::destination_container&, client::destination_container& data) override {
    // clang-format off
    desc.add_options()
      ("sender", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("sender", value); }),
       "Envelope sender / From: header.")
      ("recipient", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("recipient", value); }),
       "Recipient address, or several separated by commas.")
      ("subject", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("subject", value); }),
       "Subject template; ${name} placeholders such as ${alias}, ${status} and ${output} are substituted.")
      ("template", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("template", value); }),
       "Body template; the same placeholders as the subject, and \\n for a line break.")
      ("format", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("format", value); }),
       "html (default) or text: whether an HTML body is sent, or its plain-text alternative alone.")
      ("username", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("username", value); }),
       "SMTP AUTH username.")
      ("password", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("password", value); }),
       "SMTP AUTH password.")
      ("security", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("security", value); }),
       "Transport security: none | starttls (default) | tls (alias ssl).")
      ("ca", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("ca", value); }),
       "CA bundle used to verify the server certificate (default: the agent's trusted bundle, ${ca-path}).")
      ("ehlo-hostname", po::value<std::string>()->notifier([&data] (auto value) { data.set_string_data("ehlo-hostname", value); }),
       "Hostname to send in EHLO.")
      // Not bool_switch, for two reasons. It rejects the single
      // "insecure-skip-verify=true" token that REST passes, with "does not
      // take any arguments" - and only on that transport, so the CLI kept
      // working while every REST caller got an error. It also carries a
      // default, which fires this notifier with false on every submission that
      // does not name the option, overwriting whatever the target configured.
      // No default_value here for the same reason: `data` arrives already
      // populated from the target, and an absent option must leave it alone.
      ("insecure-skip-verify", po::value<bool>()->implicit_value(true)->notifier([&data] (auto value) { data.set_bool_data("insecure-skip-verify", value); }),
       "Skip TLS certificate validation (test environments only).")
      ;
    // clang-format on
  }
};
}  // namespace smtp_handler
