// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/algorithm/string.hpp>
#include <boost/filesystem.hpp>
#include <boost/json.hpp>
#include <client/command_line_parser.hpp>
#include <client/notification_tracker.hpp>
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

#include "default_templates.hpp"
#include "failure_context.hpp"
#include "html_to_text.hpp"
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
  std::string template_file;       // a Mustache template for the body; wins over template_string
  std::string text_template_file;  // a Mustache template for the text alternative of an HTML body
  // The same three for a heartbeat (notify = changes, `heartbeat`), which
  // never uses the alert ones above; empty means the built-in ones.
  std::string heartbeat_subject;
  std::string heartbeat_template_file;
  std::string heartbeat_text_template_file;
  std::string format;  // "html" | "text": whether an HTML body may be sent at all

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
    text_template_file = arguments.get_settings_only_data("text template file");
    heartbeat_subject = arguments.get_string_data("heartbeat subject");
    // Settings-only for the same reason as `template file`.
    heartbeat_template_file = arguments.get_settings_only_data("heartbeat template file");
    heartbeat_text_template_file = arguments.get_settings_only_data("heartbeat text template file");
    format = arguments.get_string_data("format");
    if (format.empty()) format = "html";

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
    if (!text_template_file.empty()) ss << ", text-template-file: " << text_template_file;
    if (!heartbeat_template_file.empty()) ss << ", heartbeat-template-file: " << heartbeat_template_file;
    if (!heartbeat_text_template_file.empty()) ss << ", heartbeat-text-template-file: " << heartbeat_text_template_file;
    ss << ", format: " << format;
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

// Whether a template file is an HTML one. The extension decides, because the
// two are rendered differently: an HTML template has its values escaped and
// is sent as text/html with a plain-text alternative beside it.
inline bool is_html_template(const std::string& path) {
  const std::string ext = boost::algorithm::to_lower_copy(boost::filesystem::path(path).extension().string());
  return ext == ".html" || ext == ".htm";
}

// A Mustache template file rendered against the document. `html` is whether
// the values are escaped for HTML; in a text template "&lt;" would arrive as
// four characters.
inline std::string render_template_file(const std::string& path, const mustache::value& document, const bool html) {
  const std::string text = read_template_file(path);
  mustache::options opts;
  if (!html) opts.escape = nullptr;
  try {
    return mustache::render(text, document, opts);
  } catch (const mustache::error& e) {
    throw template_exception(std::string("the template file is not valid: ") + e.what(), path);
  }
}

inline std::string render_default_template(const char* text, const mustache::value& document, const bool html) {
  mustache::options opts;
  if (!html) opts.escape = nullptr;
  return mustache::render(text, document, opts);
}

// The mail for one result. The subject and the `template` setting are
// one-line templates (notification/line_template.hpp: ${name}, %(name) and
// the older %name%); `template file` is a Mustache template. All of them are
// rendered against the same document, so they see the same fields.
//
// What the body is, in order:
//   template file    an .html / .htm file is the HTML body, and the text
//                    beside it is `text template file` when there is one and
//                    the HTML without its tags when there is not; any other
//                    file is a plain text body
//   template         a one-line template, sent as plain text
//   neither          the shipped default (default_templates.hpp), HTML with
//                    its text alternative
// `format = text` sends the text alone, whichever of these produced it.
//
// `about` is what the mail is about when the target sends only changes
// (client/notification_queue.hpp): the kind and the state fields of the
// document, and the incident the mail threads on. The mail that opens an
// incident takes its Message-ID from it; the ones after it name that id in
// In-Reply-To and References.
//
// A heartbeat (kind heartbeat) is about the target, not a check, and is
// built from its own settings in the same order: `heartbeat subject`,
// `heartbeat template file` and `heartbeat text template file`, and the
// built-in heartbeat ones where they are not set. It never uses the alert
// `subject`, `template` or `template file`, which are written for a check.
//
// `extra` is the context of the mail (a target's `include context`,
// failure_context.hpp), already cut to size; null for none. It is in the
// document for every template, and the built-in ones print it.
inline smtp::message build_message(const connection_data& con, const ::PB::Commands::QueryResponseMessage_Response& p, const std::string& time,
                                   const notification::state& about = notification::state(), const notification::context* extra = nullptr) {
  const mustache::value document = notification::build_document(p, con.sender_hostname, time, about, extra);

  const std::string format = boost::algorithm::to_lower_copy(con.format);
  if (format != "html" && format != "text") throw template_exception("invalid format (expected html or text)", "format = " + con.format);
  const bool want_html = format == "html";

  smtp::message msg;
  msg.from = con.sender;
  msg.to = smtp::detail::split_recipients(con.recipient_str);
  const bool heartbeat = about.kind == "heartbeat";
  const std::string subject_template =
      heartbeat ? (con.heartbeat_subject.empty() ? std::string(defaults::heartbeat_subject) : con.heartbeat_subject) : con.subject_template;
  const std::string& template_file = heartbeat ? con.heartbeat_template_file : con.template_file;
  const std::string& text_template_file = heartbeat ? con.heartbeat_text_template_file : con.text_template_file;
  // There is no one-line body template for a heartbeat.
  const std::string template_string = heartbeat ? std::string() : con.template_string;
  const char* const default_html = heartbeat ? defaults::heartbeat_html_template : defaults::html_template;
  const char* const default_text = heartbeat ? defaults::heartbeat_text_template : defaults::text_template;

  // A header is one line, whatever the check printed.
  msg.subject = notification::single_line(notification::render_line(subject_template, document));
  if (!about.incident.empty()) {
    const std::string thread = smtp::detail::thread_message_id(about.incident, con.sender, con.ehlo_name());
    if (about.kind == "problem")
      msg.message_id = thread;
    else
      msg.in_reply_to = thread;
  }

  std::string html;
  if (!template_file.empty()) {
    if (!is_html_template(template_file)) {
      msg.body = render_template_file(template_file, document, false);
      return msg;
    }
    html = render_template_file(template_file, document, true);
  } else if (!template_string.empty()) {
    msg.body = notification::render_line(notification::expand_newlines(template_string), document);
    return msg;
  } else {
    html = render_default_template(default_html, document, true);
    msg.body = render_default_template(default_text, document, false);
  }
  if (!text_template_file.empty())
    msg.body = render_template_file(text_template_file, document, false);
  else if (msg.body.empty())
    msg.body = html_to_text(html);
  if (want_html) msg.html = html;
  return msg;
}

// What `nscp smtp test` sends: a result shaped like a real one - a status
// that is not OK, a line of output, performance data with thresholds - so the
// mail shows what an alert will look like, and worded so that nobody who
// receives it goes looking for the disk.
inline PB::Commands::QueryResponseMessage::Response sample_result() {
  PB::Commands::QueryResponseMessage::Response result;
  result.set_command("check_drivesize");
  result.set_alias("test alert");
  result.set_result(PB::Common::ResultCode::WARNING);
  PB::Commands::QueryResponseMessage::Response::Line* line = result.add_lines();
  line->set_message("This is a test alert sent with `nscp smtp test`. Nothing is wrong: the figures below are made up to show what an alert looks like.");
  nscapi::protobuf::functions::parse_performance_data(line, "'C: used'=91%;85;95;0;100 'C: free'=22.4GB;37.5;12.5;0;250");
  return result;
}

// What a heartbeat's document is built from besides its own fields
// (notification::state): its status alone. notification::build_document()
// reads the status, and the is_ok ... is_unknown flags the title is coloured
// by, from a result; everything else a heartbeat shows is in `about`.
inline PB::Commands::QueryResponseMessage::Response heartbeat_result(const client::notify::status status) {
  PB::Commands::QueryResponseMessage::Response result;
  result.set_result(static_cast<PB::Common::ResultCode>(static_cast<int>(status)));
  return result;
}

// What a target with `notify = changes` keeps of a result until its mail goes
// out, one per check: the result as it is, when it is at most `max_bytes`.
// A larger one - a peer that submits to the channel decides its size - keeps
// its output up to that size, marked as cut, and no performance data, and
// its names and arguments are cut to a kilobyte each.
inline PB::Commands::QueryResponseMessage::Response held_result(const PB::Commands::QueryResponseMessage::Response& p,
                                                                const std::size_t max_bytes = 64 * 1024) {
  if (p.ByteSizeLong() <= max_bytes) return p;
  const std::size_t name_bytes = 1024;
  PB::Commands::QueryResponseMessage::Response held;
  held.set_id(p.id());
  held.set_result(p.result());
  held.set_source(p.source().substr(0, name_bytes));
  held.set_command(p.command().substr(0, name_bytes));
  held.set_alias(p.alias().substr(0, name_bytes));
  std::size_t argument_bytes = 0;
  for (const std::string& a : p.arguments()) {
    if (argument_bytes + a.size() > name_bytes) break;
    argument_bytes += a.size();
    held.add_arguments(a);
  }
  const std::string marker = "\n... (cut: the result was larger than " + std::to_string(max_bytes / 1024) + " KiB)";
  const std::size_t room = max_bytes > held.ByteSizeLong() + marker.size() + 16 ? max_bytes - held.ByteSizeLong() - marker.size() - 16 : 0;
  std::string text;
  for (const auto& line : p.lines()) {
    if (!text.empty()) text += "\n";
    text += line.message().substr(0, room + 1);
    if (text.size() > room) break;
  }
  if (text.size() > room) text.resize(room);
  held.add_lines()->set_message(text + marker);
  return held;
}

// What a `removed` mail is said with: the check's last result, as UNKNOWN -
// nobody knows what it would say now - and without its performance data,
// whose figures are no longer current. The built-in mail labels the output
// as the last one seen.
inline PB::Commands::QueryResponseMessage::Response removed_result(const PB::Commands::QueryResponseMessage::Response& last) {
  PB::Commands::QueryResponseMessage::Response r = last;
  r.set_result(PB::Common::ResultCode::UNKNOWN);
  for (auto& line : *r.mutable_lines()) line.clear_perf();
  return r;
}

// What a target with `notify = changes` and `notify removed` saves of a
// check's result, so that it can still mail the check's removal after a
// restart (the result itself is not saved): the alias, the command, the
// status, the host the mail is about and the start of the output, in at most
// `most` bytes - the notifier allows 512 for most checks and 1 KiB for one
// with an incident open. The output is cut first, then the names; empty
// when even the names do not fit.
inline std::string keep_for_removal(const PB::Commands::QueryResponseMessage::Response& r, const std::string& host, const std::size_t most) {
  std::string output;
  for (const auto& line : r.lines()) {
    if (!output.empty()) output += "\n";
    output += line.message();
    if (output.size() > most) break;
  }
  const auto make = [&](const std::size_t name_bytes, const std::size_t output_bytes) {
    boost::json::object o;
    o["alias"] = client::notify::utf8_safe(client::notify::utf8_prefix(r.alias(), name_bytes));
    o["command"] = client::notify::utf8_safe(client::notify::utf8_prefix(r.command(), name_bytes));
    o["host"] = client::notify::utf8_safe(client::notify::utf8_prefix(host, name_bytes));
    o["status"] = static_cast<int>(r.result());
    if (output_bytes > 0) o["output"] = client::notify::utf8_safe(client::notify::utf8_prefix(output, output_bytes));
    return boost::json::serialize(o);
  };
  // Names as long as a key may be, then shorter; the output halved until it
  // fits (JSON can make a byte of it six).
  for (const std::size_t name_bytes : {std::size_t(256), std::size_t(64)}) {
    for (std::size_t output_bytes = most; output_bytes >= 16; output_bytes /= 2) {
      const std::string kept = make(name_bytes, output_bytes);
      if (kept.size() <= most) return kept;
    }
    const std::string kept = make(name_bytes, 0);
    if (kept.size() <= most) return kept;
  }
  return std::string();
}

// keep_for_removal() back into a result, and the host it was about. False for
// anything that is not what it wrote.
inline bool restore_for_removal(const std::string& kept, PB::Commands::QueryResponseMessage::Response& r, std::string& host) {
  boost::system::error_code ec;
  const boost::json::value v = boost::json::parse(kept, ec);
  if (ec || !v.is_object()) return false;
  const boost::json::object& o = v.as_object();
  const auto text = [&o](const char* key) {
    const boost::json::value* f = o.if_contains(key);
    return f != nullptr && f->is_string() ? std::string(f->as_string().c_str()) : std::string();
  };
  const boost::json::value* status = o.if_contains("status");
  if (status == nullptr || !status->is_int64() || status->as_int64() < 0 || status->as_int64() > 3) return false;
  r.Clear();
  r.set_alias(text("alias"));
  r.set_command(text("command"));
  r.set_result(static_cast<PB::Common::ResultCode>(status->as_int64()));
  r.add_lines()->set_message(text("output"));
  host = text("host");
  return true;
}

// The context for the results being submitted on this thread, or null.
// SMTPClient::handleNotification sets it around the submission of a result
// from the channel to a target with `include context`, which is the only way
// one reaches submit() below: the command line, REST and `nscp smtp test`
// come through the same call and never set it. On the thread rather than in
// the request, because a request is what a caller writes.
inline const notification::context*& channel_context() {
  static thread_local const notification::context* current = nullptr;
  return current;
}
struct channel_context_scope {
  explicit channel_context_scope(const notification::context* extra) : previous_(channel_context()) { channel_context() = extra; }
  ~channel_context_scope() { channel_context() = previous_; }
  channel_context_scope(const channel_context_scope&) = delete;
  channel_context_scope& operator=(const channel_context_scope&) = delete;

 private:
  const notification::context* previous_;
};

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
  // here rather than pushed through client::configuration::set_sender(), and
  // applied only when the request names no host of its own. Kept whole: an
  // ${address_ipv6} expansion must not come out as "2001" (see SyslogClient).
  std::string hostname;

  void set_hostname(std::string value) { hostname = std::move(value); }

  bool query(client::destination_container, client::destination_container, const PB::Commands::QueryRequestMessage&,
             PB::Commands::QueryResponseMessage&) override {
    return false;
  }

  // The connection for one target: its settings with the module's fallbacks
  // folded in.
  void prepare(connection_data& con, smtp::connection_config& cfg) const {
    // Fold the fallback in before tracing, so the trace shows the bundle the
    // submission will actually verify against. An explicit `ca` - including
    // `none`, which asks for OpenSSL's defaults - is left alone.
    if (con.ca_path.empty()) con.ca_path = default_ca;
    con.use_agent_hostname(hostname);
    NSC_TRACE_ENABLED() { NSC_TRACE_MSG("SMTP target: " + con.to_string()); }

    cfg.server = con.address;
    cfg.port = con.port_;
    cfg.username = con.username;
    cfg.password = con.password;
    cfg.security = con.security;
    cfg.ca_path = con.ca_path;
    cfg.insecure_skip_verify = con.insecure_skip_verify;
    cfg.canonical_name = con.ehlo_name();
    cfg.timeout_seconds = static_cast<int>(con.timeout);
  }

  static bool send_one(const connection_data& con, const smtp::connection_config& cfg, const ::PB::Commands::QueryResponseMessage_Response& p,
                       const notification::state& about, std::string& error, const notification::context* extra = nullptr) {
    smtp::message msg;
    try {
      msg = build_message(con, p, str::format::format_date(boost::posix_time::second_clock::local_time()), about, extra);
    } catch (const template_exception& e) {
      NSC_LOG_ERROR(std::string("SMTP send failed: ") + e.what() + " (" + e.detail() + ")");
      error = std::string("SMTP send failed: ") + e.what();
      return false;
    }
    try {
      smtp::send(cfg, msg);
      return true;
    } catch (const smtp::smtp_exception& e) {
      // The detail can name a request-supplied path and why it failed to
      // load, so it stays in the log; the submit response gets what() alone.
      NSC_LOG_ERROR(std::string("SMTP send failed: ") + e.what() + (e.has_detail() ? " (" + e.detail() + ")" : ""));
      error = std::string("SMTP send failed: ") + e.what();
      return false;
    }
  }

  bool submit(client::destination_container sender, client::destination_container target, const PB::Commands::SubmitRequestMessage& request_message,
              PB::Commands::SubmitResponseMessage& response_message) override {
    const PB::Common::Header& request_header = request_message.header();
    nscapi::protobuf::functions::make_return_header(response_message.mutable_header(), request_header);

    connection_data con(target, sender);
    smtp::connection_config cfg;
    prepare(con, cfg);

    for (const ::PB::Commands::QueryResponseMessage_Response& p : request_message.payload()) {
      const std::string source_alias = p.alias().empty() ? p.command() : p.alias();
      std::string error;
      // Only a result that says something is wrong: the context is of the
      // machine at its latest failure, which an OK result is not.
      const notification::state about;
      const notification::context* extra = wants_context(about.kind, p.result()) ? channel_context() : nullptr;
      if (send_one(con, cfg, p, about, error, extra))
        nscapi::protobuf::functions::append_simple_submit_response_payload(response_message.add_payload(), source_alias, true, "Email sent successfully");
      else
        nscapi::protobuf::functions::append_simple_submit_response_payload(response_message.add_payload(), source_alias, false, error);
    }
    return true;
  }

  // One mail, for a target that sends only changes: called on the target's
  // notification thread (SMTPClient's notifiers). False with `error` set
  // when it was not sent.
  bool send_notification(const client::destination_container& sender, const client::destination_container& target,
                         const ::PB::Commands::QueryResponseMessage_Response& p, const notification::state& about, std::string& error,
                         const notification::context* extra = nullptr) {
    connection_data con(target, sender);
    smtp::connection_config cfg;
    prepare(con, cfg);
    return send_one(con, cfg, p, about, error, extra);
  }

  bool exec(client::destination_container, client::destination_container, const PB::Commands::ExecuteRequestMessage&,
            PB::Commands::ExecuteResponseMessage&) override {
    return false;
  }

  bool metrics(client::destination_container, client::destination_container, const PB::Metrics::MetricsMessage&) override { return false; }
};
}  // namespace smtp_client
