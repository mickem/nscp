// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <stdexcept>
#include <string>
#include <vector>

namespace smtp {

// Synchronous SMTP submission client. Used by the SMTPClient module to
// deliver one notification per call. Designed to interoperate with Gmail,
// Microsoft 365 and any RFC 5321-compliant submission service.
//
// The implementation uses Boost.Asio synchronously - the previous async
// queue model never actually worked end-to-end and was substantially
// harder to reason about than a per-submission "connect, send, quit" flow.
// One submission per call also matches how SMTPClient::submit() is invoked
// from the rest of the agent.
//
// Security defaults that matter:
//   * security="starttls" by default (port 587 submission), upgrade to TLS
//     before auth.
//   * security="tls" forces implicit TLS from connect (port 465).
//   * security="none" is permitted for self-hosted internal relays only.
//   * AUTH PLAIN / AUTH LOGIN are supported and always wrapped in TLS
//     (we refuse to send credentials in clear).
//   * Envelope addresses and header values are validated against CRLF
//     injection.
//   * DATA payload is dot-stuffed per RFC 5321 5.2.7.
class smtp_exception : public std::runtime_error {
  // Log-only text. `ca` is a request option on submit_smtp, so the reason a
  // bundle failed to load - "No such file or directory", "Permission denied" -
  // must not travel back in the submission result, where it answers "does this
  // path exist and can the service read it?" for any file on the host.
  std::string diagnostic_;

 public:
  using std::runtime_error::runtime_error;
  smtp_exception(const std::string& what, std::string diagnostic) : std::runtime_error(what), diagnostic_(std::move(diagnostic)) {}
  const std::string& detail() const { return diagnostic_; }
  bool has_detail() const { return !diagnostic_.empty(); }
};

struct connection_config {
  std::string server;                 // hostname/IP of the SMTP server
  std::string port = "587";           // 25, 465, 587, ...
  std::string security = "starttls";  // "none" | "starttls" | "tls"
  std::string username;               // AUTH username (empty = no AUTH)
  std::string password;               // AUTH password
  std::string canonical_name;         // EHLO hostname; defaults to "localhost"
  std::string ca_path;                // CA bundle used to verify the server; "" / "none" = OpenSSL defaults
  bool insecure_skip_verify = false;  // for self-signed test servers
  int timeout_seconds = 30;
};

struct message {
  std::string from;             // envelope sender, also used as From: header
  std::vector<std::string> to;  // recipients: one RCPT TO each, all of them listed in To:
  std::string subject;          // header
  std::string body;             // the text/plain body; CRLF normalisation done internally
  // When set, the same content as HTML. The message is then sent as
  // multipart/alternative: `body` first, this second, so a client that shows
  // HTML shows this and every other one shows `body`.
  std::string html;
  // Threading (RFC 5322 3.6.4), for the mails of one incident. Empty
  // message_id has send() make a random one; a non-empty in_reply_to is sent
  // as both In-Reply-To and References. Both are complete ids, angle
  // brackets included (detail::thread_message_id).
  std::string message_id;
  std::string in_reply_to;
};

// Send one message synchronously. Throws smtp_exception on any failure
// (DNS, connect, TLS, AUTH, server rejection, protocol error). The error
// message is suitable for surfacing via NSC_LOG_ERROR.
void send(const connection_config& cfg, const message& msg);

// Internals exposed for unit testing. These are the security-critical
// transformations that protect against CRLF injection in addresses and
// headers, and that produce a wire-correct DATA payload (dot-stuffing
// per RFC 5321 5.2.7, CRLF normalisation). They are pure functions; tests
// can exercise them without standing up a real SMTP server.
namespace detail {
// Throws smtp_exception if `addr` is empty, contains a control character,
// or contains an angle bracket. Used for envelope addresses.
void validate_address(const std::string& addr, const char* what);

// Strips CR / LF / NUL from a header value so it cannot inject extra
// header lines. Returns the cleaned string.
std::string sanitise_header(const std::string& v);

// Throws smtp_exception unless `name` is usable as an EHLO/HELO argument: a
// domain name or an address literal, and nothing else. It is written straight
// into a command line, so a space (which would add EHLO parameters) or a CR /
// LF (which would start a command of its own) has to be refused here.
void validate_ehlo_name(const std::string& name);

// Applies RFC 5321 transparency (lines starting with "." are doubled) and
// normalises lone CR / LF to CRLF. Used for the DATA payload.
std::string dot_stuff_and_crlf(const std::string& body);

// True if `ehlo_reply` advertises `keyword` as an ESMTP capability. The reply
// is the multi-line EHLO response with its lines joined by '\n'; a capability
// is the first token of a line, after the "250-" / "250 " reply code, matched
// case-insensitively. Free text elsewhere in the reply - the greeting line, a
// capability's parameters - never counts as a capability.
bool has_capability(const std::string& ehlo_reply, const std::string& keyword);

// The SASL mechanisms advertised on the AUTH capability line, uppercased, in
// the order the server listed them. Empty when AUTH was not advertised.
std::vector<std::string> auth_mechanisms(const std::string& ehlo_reply);

// Renders server reply text for inclusion in an error message. Replies end up
// in the agent log and in the submit response, and their bytes are chosen by
// the peer: everything outside printable US-ASCII is replaced with '?' (both
// the C0 controls and the C1 range that carries single-byte terminal escapes),
// the '\n' separating the lines of a multi-line reply is rendered as " / " so
// one reply cannot forge additional log lines, and the result is truncated so
// a large reply cannot flood the log.
std::string scrub_reply(const std::string& reply);

// The addresses in a `recipient` value: a comma or semicolon separated list,
// each entry trimmed, empty entries dropped. No address is validated here -
// send() does that for each of them.
std::vector<std::string> split_recipients(const std::string& list);

// Quoted-printable (RFC 2045 6.7), with CRLF line endings. It is what lets a
// body carry what a check printed, whatever that was: bytes outside US-ASCII,
// and lines longer than the 998 bytes RFC 5322 allows, which strict relays
// refuse and lenient ones break wherever they like.
std::string quoted_printable(const std::string& text);

// A header value that is not plain US-ASCII, as RFC 2047 encoded words (UTF-8,
// base64), folded so that no line is longer than the 76 characters an encoded
// word's line may be. US-ASCII is returned as it is.
std::string encode_header_text(const std::string& text);

// Everything sent after DATA, before dot-stuffing: the headers, a blank line
// and the body, single part or multipart/alternative. The message id, the
// date and the boundary are parameters so a test sees exactly what it gave.
std::string render_data(const message& msg, const std::string& message_id, const std::string& date, const std::string& boundary);

// Builds the RFC 5322 Message-ID for one submission, angle brackets included.
// The right hand side is the sender's domain, falling back to `ehlo_name`;
// the left hand side is random. Callers get a different value every time.
std::string make_message_id(const std::string& from, const std::string& ehlo_name);

// The Message-ID of the mail that opens incident `incident`: the same every
// time it is asked for, so the mails that follow can name it in In-Reply-To
// and References, and a mail client shows them as one thread. Unique as long
// as the incident id is; only letters, digits, '.', '-' and '_' of it are
// used. The right hand side is chosen as make_message_id() chooses it.
std::string thread_message_id(const std::string& incident, const std::string& from, const std::string& ehlo_name);
}  // namespace detail

}  // namespace smtp
