// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/filesystem.hpp>
#include <client/command_line_parser.hpp>
#include <fstream>
#include <net/socket/socket_helpers.hpp>
#include <notification/document.hpp>
#include <notification/line_template.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/protobuf/functions_convert.hpp>
#include <nscapi/protobuf/functions_exec.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/functions_submit.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <sstream>
#include <str/format.hpp>
#include <str/utils.hpp>

#include "smtp.hpp"

namespace smtp_client {
struct connection_data : socket_helpers::connection_info {
  typedef connection_info parent;

  // Authentication / transport
  std::string username;
  std::string password;
  std::string security;  // "none" | "starttls" | "tls"
  std::string ca_path;   // CA bundle verifying the server certificate
  bool insecure_skip_verify = false;
  std::string canonical_name;  // EHLO hostname

  // Message construction
  std::string sender;  // From: header / envelope sender
  std::string sender_hostname;
  std::string recipient_str;
  std::string subject_template;
  std::string template_string;
  std::string template_file;  // a Mustache template for the body; wins over template_string

  connection_data(client::destination_container arguments, client::destination_container sender_container) {
    address = arguments.address.host;
    port_ = arguments.address.get_port_string("587");
    // destination_container routes the well-known "timeout" key into a typed
    // field (see set_string_data), never into the free-form data map, so
    // get_int_data("timeout") could not see a configured value and the fallback
    // always won. The settings layer notifies the documented default (30) for
    // every target, the implicit "default" one included, so an unset container
    // default (10) is only reached by a container built without settings.
    // Unlike CollectdClient, where 0 means "no time limit", a 0 here would
    // expire the deadline before the connect starts and fail every
    // submission, so only a positive value replaces the inherited 30.
    if (arguments.timeout > 0) timeout = static_cast<unsigned int>(arguments.timeout);
    // No `retry` here: smtp::send() makes exactly one attempt per submission
    // and this client has no retry loop to feed. Reading the setting into the
    // inherited field only made it look honoured. Retrying a submission is not
    // free either - a failure after the server accepted DATA would deliver the
    // notification twice - so the option stays unread until there is a
    // retry policy that distinguishes a transient failure from a permanent
    // rejection.

    username = arguments.get_string_data("username");
    password = arguments.get_string_data("password");
    security = arguments.get_string_data("security");
    if (security.empty()) security = "starttls";
    ca_path = arguments.get_string_data("ca");
    insecure_skip_verify = arguments.get_bool_data("insecure-skip-verify");

    sender = arguments.get_string_data("sender");
    recipient_str = arguments.get_string_data("recipient");
    subject_template = arguments.get_string_data("subject");
    template_string = arguments.get_string_data("template");
    // Not get_string_data(): the data map is writable by the request (an
    // option, a bare key=value token, the metadata of a header host entry),
    // and this names a file the agent reads and mails out.
    template_file = arguments.get_settings_only_data("template file");

    // get_host(), not the data map: destination_container routes the
    // well-known "host" key into a typed field, so the map lookup never found
    // it - which left the EHLO name below falling back to "localhost" instead
    // of naming this agent.
    sender_hostname = sender_container.get_host();
    if (sender_hostname.empty()) sender_hostname = sender_container.get_string_data("host");
    canonical_name = arguments.get_string_data("ehlo-hostname");
  }

  // The module's `hostname` setting, already expanded, for a result that
  // names no host of its own: one a schedule without `source =` or a script's
  // simple_submit put on the channel. A host carried by the request (the
  // schedule's `source`, `source-host=` on submit_smtp) identifies the
  // machine the result is about and is kept.
  void use_agent_hostname(const std::string& hostname) {
    if (sender_hostname.empty()) sender_hostname = hostname;
  }

  // The name announced in EHLO: `ehlo-hostname` when the target sets one,
  // otherwise the host the mail is about. Empty leaves smtp::send() to say
  // "localhost".
  std::string ehlo_name() const { return canonical_name.empty() ? sender_hostname : canonical_name; }

  std::string to_string() const {
    std::stringstream ss;
    ss << "host: " << parent::to_string();
    ss << ", recipient: " << recipient_str;
    ss << ", sender: " << sender;
    ss << ", sender-host: " << (sender_hostname.empty() ? "<unset>" : sender_hostname);
    ss << ", username: " << (username.empty() ? "<unset>" : username);
    ss << ", password: " << (password.empty() ? "<unset>" : "<set>");
    ss << ", security: " << security;
    ss << ", ca: " << (ca_path.empty() ? "<openssl defaults>" : ca_path);
    ss << ", subject: " << subject_template;
    ss << ", template-len: " << template_string.size();
    if (!template_file.empty()) ss << ", template-file: " << template_file;
    return ss.str();
  }
};

// A template the operator named could not be turned into a message. what()
// is safe to hand back to whoever submitted the result; the path, and why it
// could not be read, stay in detail() for the log.
struct template_exception : std::runtime_error {
  template_exception(const std::string& what, std::string detail) : std::runtime_error(what), detail_(std::move(detail)) {}
  const std::string& detail() const { return detail_; }

 private:
  std::string detail_;
};

// A template is a page of text; anything near this size is the wrong file.
static const std::size_t max_template_file_size = 1024 * 1024;

// The text of the template, or a template_exception - never an empty string
// standing in for a file that could not be read, which would go out as a
// mail with nothing in it and be reported as sent.
inline std::string read_template_file(const std::string& path) {
  // A directory opens as a stream on some platforms and then reads as
  // nothing; a FIFO or a device has no size to check and no end to reach.
  boost::system::error_code ec;
  if (!boost::filesystem::is_regular_file(path, ec) || ec) throw template_exception("cannot read the template file", path + " is not a readable file");
  std::ifstream file(path, std::ios::binary);
  if (!file) throw template_exception("cannot read the template file", path);
  // Bounded by what is read, not by a size asked for beforehand: the limit
  // then holds whatever the file turns out to be by the time it is read.
  std::string text(max_template_file_size + 1, '\0');
  file.read(&text[0], static_cast<std::streamsize>(text.size()));
  if (file.bad()) throw template_exception("cannot read the template file", path + ": read failed");
  const std::size_t got = static_cast<std::size_t>(file.gcount());
  if (got > max_template_file_size)
    throw template_exception("the template file is too large", path + " is larger than " + std::to_string(max_template_file_size) + " bytes");
  if (got == 0) throw template_exception("the template file is empty", path);
  text.resize(got);
  return text;
}

// The mail for one result. The subject and the `template` setting are
// one-line templates (notification/line_template.hpp: ${name}, %(name) and
// the older %name%); `template file` is a Mustache template and, when set,
// is the body. Both are rendered against the same document, so they see the
// same fields.
//
// The Mustache body is rendered without escaping: it is sent as text/plain,
// where &lt; would arrive as four characters.
inline smtp::message build_message(const connection_data& con, const ::PB::Commands::QueryResponseMessage_Response& p, const std::string& time) {
  const mustache::value document = notification::build_document(p, con.sender_hostname, time);

  smtp::message msg;
  msg.from = con.sender;
  msg.to = con.recipient_str;
  // A header is one line, whatever the check printed.
  msg.subject = notification::single_line(notification::render_line(con.subject_template, document));
  if (con.template_file.empty()) {
    msg.body = notification::render_line(notification::expand_newlines(con.template_string), document);
  } else {
    const std::string text = read_template_file(con.template_file);
    mustache::options plain;
    plain.escape = nullptr;
    try {
      msg.body = mustache::render(text, document, plain);
    } catch (const mustache::error& e) {
      throw template_exception(std::string("the template file is not valid: ") + e.what(), con.template_file);
    }
  }
  return msg;
}

struct smtp_client_handler : client::handler_interface {
  // The agent's trusted CA bundle, resolved once from ${ca-path} at module
  // load (SMTPClient::loadModuleEx). The `ca` target setting carries the same
  // default, but only a target whose settings were actually read gets it: a
  // command-line submission, or a default target built from the target
  // object's constructor properties, arrives with `ca` unset. Without this
  // fallback those paths dropped back to OpenSSL's built-in verify paths -
  // which on Windows do not include the certificate store, the exact hole the
  // `ca` setting exists to close.
  std::string default_ca;

  // The module's `hostname` setting, expanded once at module load
  // (SMTPClient::loadModuleEx). It is the ${host} of a result that arrives
  // without a host and, unless `ehlo-hostname` is set, the EHLO name. Held
  // here rather than pushed through client::configuration::set_sender():
  // that keeps the value as a url and get_sender() runs it through
  // net::parse(), which cuts at the first colon - an ${address_ipv6}
  // expansion would come out as "2001" (see SyslogClient).
  std::string hostname;

  void set_hostname(std::string value) { hostname = std::move(value); }

  bool query(client::destination_container, client::destination_container, const PB::Commands::QueryRequestMessage&,
             PB::Commands::QueryResponseMessage&) override {
    return false;
  }

  bool submit(client::destination_container sender, client::destination_container target, const PB::Commands::SubmitRequestMessage& request_message,
              PB::Commands::SubmitResponseMessage& response_message) override {
    const PB::Common::Header& request_header = request_message.header();
    nscapi::protobuf::functions::make_return_header(response_message.mutable_header(), request_header);

    connection_data con(target, sender);
    // Fold the fallback in before tracing, so the trace shows the bundle the
    // submission will actually verify against. An explicit `ca` - including
    // `none`, which asks for OpenSSL's defaults - is left alone.
    if (con.ca_path.empty()) con.ca_path = default_ca;
    con.use_agent_hostname(hostname);
    NSC_TRACE_ENABLED() { NSC_TRACE_MSG("SMTP target: " + con.to_string()); }

    smtp::connection_config cfg;
    cfg.server = con.address;
    cfg.port = con.port_;
    cfg.username = con.username;
    cfg.password = con.password;
    cfg.security = con.security;
    cfg.ca_path = con.ca_path;
    cfg.insecure_skip_verify = con.insecure_skip_verify;
    cfg.canonical_name = con.ehlo_name();
    cfg.timeout_seconds = static_cast<int>(con.timeout);

    for (const ::PB::Commands::QueryResponseMessage_Response& p : request_message.payload()) {
      const std::string source_alias = p.alias().empty() ? p.command() : p.alias();

      smtp::message msg;
      try {
        msg = build_message(con, p, str::format::format_date(boost::posix_time::second_clock::local_time()));
      } catch (const template_exception& e) {
        NSC_LOG_ERROR(std::string("SMTP send failed: ") + e.what() + " (" + e.detail() + ")");
        nscapi::protobuf::functions::append_simple_submit_response_payload(response_message.add_payload(), source_alias, false,
                                                                           std::string("SMTP send failed: ") + e.what());
        continue;
      }

      try {
        smtp::send(cfg, msg);
        nscapi::protobuf::functions::append_simple_submit_response_payload(response_message.add_payload(), source_alias, true, "Email sent successfully");
      } catch (const smtp::smtp_exception& e) {
        // The detail can name a request-supplied path and why it failed to
        // load, so it stays in the log; the submit response gets what() alone.
        NSC_LOG_ERROR(std::string("SMTP send failed: ") + e.what() + (e.has_detail() ? " (" + e.detail() + ")" : ""));
        nscapi::protobuf::functions::append_simple_submit_response_payload(response_message.add_payload(), source_alias, false,
                                                                           std::string("SMTP send failed: ") + e.what());
      }
    }
    return true;
  }

  bool exec(client::destination_container, client::destination_container, const PB::Commands::ExecuteRequestMessage&,
            PB::Commands::ExecuteResponseMessage&) override {
    return false;
  }

  bool metrics(client::destination_container, client::destination_container, const PB::Metrics::MetricsMessage&) override { return false; }
};
}  // namespace smtp_client
