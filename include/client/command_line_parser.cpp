// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <boost/algorithm/string.hpp>
#include <client/command_line_parser.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_copy.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <nscapi/protobuf/nagios.hpp>
#include <str/utf8.hpp>
#include <str/utils.hpp>

#ifdef _WIN32
#pragma warning(disable : 4100)
#pragma warning(disable : 4101)
#pragma warning(disable : 4456)
#endif

namespace po = boost::program_options;

struct payload_builder {
  enum types { type_submit, type_query, type_exec, type_none };

  ::PB::Commands::SubmitRequestMessage submit_message;
  ::PB::Commands::QueryResponseMessage::Response *submit_payload;

  ::PB::Commands::ExecuteRequestMessage exec_message;
  ::PB::Commands::ExecuteRequestMessage::Request *exec_payload;

  ::PB::Commands::QueryRequestMessage query_message;
  ::PB::Commands::QueryRequestMessage::Request *query_payload;

  types type;
  std::string separator;
  payload_builder() : submit_payload(nullptr), exec_payload(nullptr), query_payload(nullptr), type(type_none), separator("|") {}

  void set_type(types type_) { type = type_; }

  void set_separator(const std::string &value) { separator = value; }
  bool is_query() const { return type == type_query; }
  bool is_exec() const { return type == type_exec; }
  bool is_submit() const { return type == type_submit; }

  void set_result(const std::string &value);
  void set_message(const std::string &value) {
    if (is_submit()) {
      PB::Commands::QueryResponseMessage::Response::Line *l = get_submit_payload()->add_lines();
      l->set_message(value);
    } else if (is_exec()) {
      throw client::cli_exception("message not supported for exec");
    } else {
      throw client::cli_exception("message not supported for query");
    }
  }
  void set_command(const std::string &value) {
    if (is_submit()) {
      get_submit_payload()->set_command(value);
    } else if (is_exec()) {
      get_exec_payload()->set_command(value);
    } else {
      get_query_payload()->set_command(value);
    }
  }
  void set_arguments(const std::vector<std::string> &value) {
    if (is_submit()) {
      throw client::cli_exception("arguments not supported for submit");
    } else if (is_exec()) {
      for (const std::string &a : value) get_exec_payload()->add_arguments(a);
    } else {
      for (const std::string &a : value) get_query_payload()->add_arguments(a);
    }
  }
  void set_batch(const std::vector<std::string> &data);

  // Forget everything the option notifiers built. A request naming target= is
  // parsed a second time once that target has been applied, so an explicit
  // option still beats the target, and po::notify then runs every notifier
  // again. The payload notifiers append - an argument, a message line, a batch
  // record - so without this the second parse sent each of them twice.
  void reset() {
    submit_message.Clear();
    exec_message.Clear();
    query_message.Clear();
    submit_payload = nullptr;
    exec_payload = nullptr;
    query_payload = nullptr;
  }

 private:
  ::PB::Commands::QueryResponseMessage::Response *get_submit_payload() {
    if (submit_payload == nullptr) submit_payload = submit_message.add_payload();
    return submit_payload;
  }
  ::PB::Commands::QueryRequestMessage::Request *get_query_payload() {
    if (query_payload == nullptr) query_payload = query_message.add_payload();
    return query_payload;
  }
  ::PB::Commands::ExecuteRequestMessage::Request *get_exec_payload() {
    if (exec_payload == nullptr) exec_payload = exec_message.add_payload();
    return exec_payload;
  }
};

// Keys whose values are credentials. to_string() feeds trace/debug logging in
// every client module (IcingaClient traces the whole target container on
// submit, for instance), and a password copied into the log outlives every
// other control protecting it — so mask by key here, not at each call site.
// The same test decides whether a configured target carries credentials for
// the host-override guard.
bool client::is_sensitive_key(const std::string &key) { return key.find("password") != std::string::npos || key.find("token") != std::string::npos; }

bool client::is_address_key(const std::string &key) { return key == "host" || key == "address" || key == "port"; }

// `proxy` names the host the request is actually sent to; `no proxy` decides
// whether the configured one is used at all. Neither shows up in the address,
// which is why the destination comparison in check_host_override() cannot see
// them on its own.
bool client::is_route_key(const std::string &key) { return key == "proxy" || key == "no proxy"; }

// The transport-security keys. `host=` moves the credential to another host;
// these leave the destination alone and remove the guarantee that whoever
// answers for it is the configured server - `submit_nrdp verify=none` hands
// the token to a DNS or on-path attacker without moving anything the address
// guard can see. `ca`, `certificate` and `dh` are here for a second reason:
// they are file paths, and a caller who can choose one learns from the result
// whether that path exists and loads, with the agent's privileges.
bool client::is_transport_key(const std::string &key) {
  static const std::set<std::string> keys = {"verify mode",     "insecure",           "insecure-skip-verify", "use psk", "security",
                                             "ssl",             "use ssl",            "no ssl",               "ca",      "certificate",
                                             "certificate key", "certificate format", "allowed ciphers",      "dh",      "tls version"};
  return keys.count(key) != 0;
}

// submit_smtp addresses a message; the submission server it authenticates to
// is unchanged, so nothing above notices, yet the caller picked who receives
// the mail and who it claims to be from - the agent's authenticated account
// used as an open relay.
bool client::is_recipient_key(const std::string &key) { return key == "recipient" || key == "sender"; }

// A URL can carry the credential in its own text, where the key it is stored
// under says nothing about it: `address = https://h/submit.php?token=SECRET`
// is a form this project documents, and `https://user:pass@h/` is the other.
// Such an address is as much a configured credential as a `password` key, so
// the host-override guard has to see it as one - otherwise `host=` redirects
// the whole URL, token and all, to a caller-chosen host.
bool client::value_carries_credentials(const std::string &value) {
  const std::string lower = boost::algorithm::to_lower_copy(value);
  const std::string::size_type query = lower.find('?');
  if (query != std::string::npos) {
    static const char *const sensitive_params[] = {"token=", "password=", "passwd=", "secret=", "apikey=", "api_key=", "access_key="};
    for (const char *param : sensitive_params) {
      const std::string::size_type at = lower.find(param, query);
      if (at == std::string::npos) continue;
      // Only as a parameter name, so "?next=/reset-password=x" does not count.
      if (at == query + 1 || lower[at - 1] == '&' || lower[at - 1] == ';') return true;
    }
  }
  // userinfo: scheme://user:password@host. A bare `user@host` carries no
  // secret, so the colon is what makes this one.
  const std::string::size_type scheme = lower.find("://");
  if (scheme != std::string::npos) {
    const std::string::size_type authority = scheme + 3;
    const std::string::size_type end = lower.find_first_of("/?#", authority);
    const std::string::size_type at = lower.rfind('@', end == std::string::npos ? std::string::npos : end);
    if (at != std::string::npos && at > authority) {
      const std::string::size_type colon = lower.find(':', authority);
      if (colon != std::string::npos && colon < at) return true;
    }
  }
  return false;
}

std::string client::configuration::check_host_override(const po::variables_map &vm, const destination_container &d) {
  // Decided on the destination the request ends up with, not on which options
  // it used: --host, --port and --address are only the usual way to move it,
  // and a header host entry moves it just as effectively. An override that
  // names the address the target already had changes nothing and is allowed.
  // Nothing configured is at stake: either the target carries no credentials,
  // or the request supplied its own for every one of them - a caller may send
  // a password it brought itself wherever it likes.
  if (!d.has_inherited_credentials() || d.allow_host_override) return "";
  bool moved = false;
  if (d.configured_address.empty()) {
    // The target named no destination of its own, so it configures a secret
    // but not where it goes. Whatever the request supplied is a caller-chosen
    // host, and sending the target's credentials there is the very thing this
    // guard exists to stop. Only allow it when the request did not choose one.
    moved = d.address_from_request;
  } else if (d.address.to_string() != d.configured_address) {
    // An override that names the address the target already had changes
    // nothing and is allowed.
    moved = true;
  }
  // The destination can stay exactly what the target named and the request
  // still end up somewhere else: `proxy=http://attacker:3128/` hands the whole
  // request, credentials included, to that host - in the clear for an http://
  // target, and as a CONNECT tunnel the proxy terminates once `verify=none`
  // is added for an https:// one. A request that repeats the configured proxy
  // changes nothing, and `no proxy` is guarded the same way since it decides
  // whether the configured proxy is used at all.
  const std::set<std::string> rerouted = d.route_changes();
  if (!moved && rerouted.empty()) return "";

  // Name the options actually used where there are any, so the message points
  // at the part of the request to change - and only the ones that changed
  // something: a --host repeating the configured address, or a --proxy
  // repeating the configured proxy, is not why the request is refused.
  const struct {
    const char *option;
    bool changed;
  } override_options[] = {{"host", moved},
                          {"port", moved},
                          {"address", moved},
                          {"proxy", rerouted.count("proxy") != 0},
                          {"no-proxy", rerouted.count("no proxy") != 0}};
  std::string how;
  for (const auto &o : override_options) {
    if (!o.changed || vm.count(o.option) == 0) continue;
    if (!how.empty()) how += "/";
    how += "--";
    how += o.option;
  }
  if (how.empty()) {
    // A header host entry, or a route key that arrived as metadata: name the
    // keys that moved rather than options the request never spelled out.
    std::set<std::string> keys = rerouted;
    if (moved) keys.insert("address");
    how = "the request changed " + str::utils::joinEx(keys, "/");
  }
  const std::string what = moved ? (rerouted.empty() ? "destination" : "destination and proxy") : "proxy";
  const std::string consequence =
      moved ? "send the configured credentials to a caller-chosen host" : "hand the request, configured credentials included, to a caller-chosen proxy";
  // Refused rather than sent without the credentials: a submission that
  // silently goes out unauthenticated looks like a server-side problem, while
  // an error names the setting that decides this.
  return "The configured target '" + d.configured_target + "' carries credentials, so its " + what + " cannot be changed by the request (" + how +
         "): that would " + consequence + ". Supply the credentials with the request, configure the other host or proxy as its own target and select it "
         "with target=, or set 'allow host override = true' on the target to permit this.";
}

// Transport security is decided by the target, not by the request, whenever
// the credentials in play are the target's own. Refusing rather than silently
// honouring the stronger of the two: "which of these is weaker" is a judgement
// the agent would have to make for `ca`, `security`, `tls version` and a
// cipher list alike, and getting it wrong once means sending the credential
// to an unverified peer. A request that brought its own credentials, or a
// target that opted in with `allow host override`, is unaffected - exactly as
// for the address and the proxy.
std::string client::configuration::check_transport_override(const po::variables_map &vm, const destination_container &d) {
  if (!d.has_inherited_credentials() || d.allow_host_override) return "";
  const std::set<std::string> changed = d.transport_changes();
  if (changed.empty()) return "";

  // Name the options the request actually spelled out; a value that arrived as
  // header metadata or as a bare `key=value` token has no option to name, so
  // fall back to the keys.
  static const struct {
    const char *key;
    const char *option;
  } option_for[] = {{"verify mode", "verify"},
                    {"verify mode", "verify-mode"},
                    {"ca", "ca"},
                    {"insecure", "insecure"},
                    {"insecure-skip-verify", "insecure-skip-verify"},
                    {"use psk", "no-psk"},
                    {"security", "security"},
                    {"ssl", "ssl"},
                    {"use ssl", "use-ssl"},
                    {"no ssl", "no-ssl"},
                    {"certificate", "certificate"},
                    {"certificate key", "certificate-key"},
                    {"certificate format", "certificate-format"},
                    {"allowed ciphers", "allowed-ciphers"},
                    {"dh", "dh"},
                    {"tls version", "tls-version"}};
  std::set<std::string> named;
  for (const auto &o : option_for) {
    if (changed.count(o.key) == 0 || vm.count(o.option) == 0) continue;
    named.insert(std::string("--") + o.option);
  }
  const std::string how = named.empty() ? ("the request changed " + str::utils::joinEx(changed, "/")) : str::utils::joinEx(named, "/");
  return "The configured target '" + d.configured_target +
         "' carries credentials, so the transport security of the connection cannot be changed by the request (" + how +
         "): that decides whether the host receiving those credentials has to prove it is the configured one. Supply the credentials with the request, "
         "configure a target with the transport settings you want and select it with target=, or set 'allow host override = true' on the target to permit "
         "this.";
}

// Who a message is addressed to is part of what the target configures, on the
// same terms: the agent holds the mailbox credentials, so a caller choosing
// both ends of the message is using the agent as an authenticated relay. The
// opt-in is its own key, because letting callers pick a recipient is a much
// smaller decision than letting them pick the server.
std::string client::configuration::check_recipient_override(const po::variables_map &vm, const destination_container &d) {
  if (!d.has_inherited_credentials() || d.allow_host_override || d.allow_recipient_override) return "";
  const std::set<std::string> changed = d.recipient_changes();
  if (changed.empty()) return "";

  std::set<std::string> named;
  for (const std::string &key : changed) {
    if (vm.count(key) != 0) named.insert("--" + key);
  }
  const std::string how = named.empty() ? ("the request changed " + str::utils::joinEx(changed, "/")) : str::utils::joinEx(named, "/");
  return "The configured target '" + d.configured_target + "' carries credentials, so the message addressing cannot be changed by the request (" + how +
         "): that would send mail of the caller's choosing through the configured account. Configure the addresses on the target, supply the credentials "
         "with the request, or set 'allow recipient override = true' on the target to permit this.";
}

std::string client::configuration::check_request_overrides(const po::variables_map &vm, const destination_container &d) {
  std::string refused = check_host_override(vm, d);
  if (refused.empty()) refused = check_transport_override(vm, d);
  if (refused.empty()) refused = check_recipient_override(vm, d);
  return refused;
}

// The forward paths hand the request to the module as it arrived, so there is
// no parsed command line to name options from - every refusal falls back to
// naming the keys that changed. They used to skip the guard altogether, which
// was harmless while no forward command carried a credential and stopped being
// so once remote_nscpforward started sending the target's password.
std::string client::configuration::check_forward_overrides(const destination_container &d) {
  const po::variables_map no_options;
  return check_request_overrides(no_options, d);
}

std::string client::destination_container::to_string() const {
  std::stringstream ss;
  // to_log_safe_string(), not to_string(): a target address is free to carry
  // credentials in its query parameters (".../submit.php?token=..."), and this
  // whole string goes to the trace log. The parameters are not what identifies
  // the destination.
  ss << "address: " << address.to_log_safe_string() << ", timeout: " << timeout << ", retry: " << retry << ", data: { ";
  for (const data_map::value_type &t : data) {
    ss << t.first << ": " << (is_sensitive_key(t.first) ? "***" : t.second) << ", ";
  }
  ss << "}";
  return ss.str();
}

void client::options_reader_interface::add_ssl_options(boost::program_options::options_description &desc, client::destination_container &data) {
  // clang-format off
  desc.add_options()
  ("certificate", po::value<std::string>()->notifier([&data](const auto& v) { data.set_string_data("certificate", v); }),
	"The client certificate to use")
    ("dh", po::value<std::string>()->notifier([&data](const auto& v) { data.set_string_data("dh", v); }),
	"The DH key to use")
    ("certificate-key", po::value<std::string>()->notifier([&data](const auto& v) { data.set_string_data("certificate key", v); }),
	"The private key belonging to the client certificate (when it is not in the certificate file itself)")
    ("certificate-format", po::value<std::string>()->notifier([&data](const auto& v) { data.set_string_data("certificate format", v); }),
	"Client certificate format")
    ("ca", po::value<std::string>()->notifier([&data](const auto& v) { data.set_string_data("ca", v); }),
	"The certificate authority the server certificate is verified against")
    ("verify", po::value<std::string>()->notifier([&data](const auto& v) { data.set_string_data("verify mode", v); }),
	"How to verify the server certificate. Comma separated list of options: none, peer (or certificate), peer-cert, fail-if-no-cert (or fail-if-no-peer-cert, client-certificate). For a self signed certificate use peer-cert and point --ca at that certificate; none leaves the connection encrypted but the server unauthenticated, so an on-path attacker can impersonate it undetected.")
    ("allowed-ciphers", po::value<std::string>()->notifier([&data](const auto& v) { data.set_string_data("allowed ciphers", v); }),
	"The OpenSSL cipher list the connection is restricted to")
    ("ssl,n", po::value<bool>()->implicit_value(true)->notifier([&data](const bool& v) { data.set_bool_data("ssl", v); }),
	"Initial an ssl handshake with the server.")
    ;
  // clang-format on
}

void client::add_host_options(po::options_description &desc, client::destination_container &container, const client::host_role role) {
  // clang-format off
  if (role == client::host_role::target) {
    desc.add_options()
      ("host,H", po::value<std::string>()->notifier([&container](const auto& v) { container.set_host(v); }),
	"The host of the host running the server")
      ("port,P", po::value<std::string>()->notifier([&container](const auto& v) { container.set_port(v); }),
	"The port of the host running the server")
      ("address", po::value<std::string>()->notifier([&container](const auto& v) { container.set_address(v); }),
	"The address (host:port) of the host running the server")
      ;
    return;
  }
  desc.add_options()
    ("source-host", po::value<std::string>()->notifier([&container](const auto& v) { container.set_string_data("host", v); }),
	"Source/sender host name (default is auto which means use the name of the actual host)")
    ("sender-host", po::value<std::string>()->notifier([&container](const auto& v) { container.set_string_data("host", v); }),
	"Source/sender host name (default is auto which means use the name of the actual host)")
    ;
  // clang-format on
}

po::options_description add_common_options(client::destination_container &source, client::destination_container &destination) {
  po::options_description desc("Common options");
  // The connection settings name the server we are about to talk to.
  client::add_host_options(desc, destination, client::host_role::target);
  // clang-format off
  desc.add_options()
    ("timeout,T", po::value<int>()->notifier([&destination](const int& v) { destination.set_int_data("timeout", v); }),
	"Number of seconds before connection times out (default=10)")
    ("target,t", po::value<std::string>()->notifier([&destination](const auto& v) { destination.set_string_data("$target.id$", v); }),
	"Target to use (lookup connection info from config)")
    ("retry", po::value<int>()->notifier([&destination](const int& v) { destination.set_int_data("retry", v); }),
	"Number of times ti retry a failed connection attempt (default=2)")
    ("retries", po::value<int>()->notifier([&destination](const int& v) { destination.set_int_data("retry", v); }),
	"legacy version of retry")
    ;
  // clang-format on
  // ...and the sender host names the agent the result speaks for, which is the
  // source container - the one every handler reads it back from. It used to
  // bind to `destination`, where set_string_data() routes the well-known
  // "host" key into the typed address field, so naming a source host silently
  // rewrote the address of the server being connected to and never reached the
  // sender at all.
  client::add_host_options(desc, source, client::host_role::source);
  return desc;
}
po::options_description add_query_options(client::destination_container &source, client::destination_container &destination, payload_builder &builder) {
  // clang-format off
  po::options_description desc("Query options");
  desc.add_options()
    ("command,c", po::value<std::string >()->notifier([&builder](const auto& v) { builder.set_command(v); }),
	"The name of the command that the remote daemon should run")
    ("argument,a", po::value<std::vector<std::string> >()->notifier([&builder](const auto& v) { builder.set_arguments(v); }),
	"Set command line arguments")
    ("separator", po::value<std::string>()->notifier([&builder](const auto& v) { builder.set_separator(v); }),
	"Separator to use for the batch command (default is |)")
    ("batch", po::value<std::vector<std::string> >()->notifier([&builder](const auto& v) { builder.set_batch(v); }),
	"Add multiple records using the separator format is: command|argument|argument")
    ;
  // clang-format on
  return desc;
}
po::options_description add_submit_options(client::destination_container &source, client::destination_container &destination, payload_builder &builder) {
  po::options_description desc("Submit options");
  // clang-format off
  desc.add_options()
    ("command,c", po::value<std::string >()->notifier([&builder](const auto& v) { builder.set_command(v); }),
	"The name of the command that the remote daemon should run")
    ("alias,a", po::value<std::string>()->notifier([&builder](const auto& v) { builder.set_command(v); }),
	"Same as command")
    ("message,m", po::value<std::string>()->notifier([&builder](const auto& v) { builder.set_message(v); }),
	"Message")
    ("result,r", po::value<std::string>()->notifier([&builder](const auto& v) { builder.set_result(v); }),
	"Result code either a number or OK, WARN, CRIT, UNKNOWN")
    ("separator", po::value<std::string>()->notifier([&builder](const auto& v) { builder.set_separator(v); }),
	"Separator to use for the batch command (default is |)")
    ("batch", po::value<std::vector<std::string> >()->notifier([&builder](const auto& v) { builder.set_batch(v); }),
	"Add multiple records using the separator format is: command|result|message")
    ;
  // clang-format on
  return desc;
}
po::options_description add_exec_options(client::destination_container &source, client::destination_container &destination, payload_builder &builder) {
  po::options_description desc("Execute options");
  // clang-format off
  desc.add_options()
    ("command,c", po::value<std::string >()->notifier([&builder](const auto& v) { builder.set_command(v); }),
	"The name of the command that the remote daemon should run")
    ("argument", po::value<std::vector<std::string> >()->notifier([&builder](const auto& v) { builder.set_arguments(v); }),
	"Set command line arguments")
    ("separator", po::value<std::string>()->notifier([&builder](const auto& v) { builder.set_separator(v); }),
	"Separator to use for the batch command (default is |)")
    ("batch", po::value<std::vector<std::string> >()->notifier([&builder](const auto& v) { builder.set_batch(v); }),
	"Add multiple records using the separator format is: command|argument|argument")
    ;
  // clang-format on
  return desc;
}

std::string client::configuration::add_command(const std::string &name, const std::string &args) {
  command_container data;
  bool first = true;
  for (const std::string &s : str::utils::parse_command(args)) {
    if (first) {
      data.command = s;
      first = false;
    } else {
      data.arguments.push_back(s);
    }
  }

  std::string key = boost::algorithm::to_lower_copy(name);
  data.key = key;
  {
    boost::unique_lock<boost::shared_mutex> lock(tables_mutex_);
    commands[data.key] = data;
  }
  return key;
}

client::destination_container client::configuration::get_target(const std::string &name) const {
  destination_container d;
  object_handler_type::object_instance op = find_target(name);
  if (op) {
    d.apply(op);
  } else {
    op = find_target("default");
    if (op) d.apply(op);
  }
  return d;
}

client::destination_container client::configuration::get_sender() const {
  destination_container s;
  s.set_address(default_sender);
  return s;
}

void client::configuration::do_query(const PB::Commands::QueryRequestMessage &request, PB::Commands::QueryResponseMessage &response) {
  PB::Commands::QueryResponseMessage local_response;

  std::string target = "default";
  if (!request.header().recipient_id().empty())
    target = request.header().recipient_id();
  else if (!request.header().destination_id().empty())
    target = request.header().destination_id();

  for (const std::string &t : str::utils::split_lst(target, std::string(","))) {
    destination_container d = get_target(t);
    destination_container s = get_sender();

    // Next apply the header object
    d.apply(t, request.header());
    s.apply(request.header().sender_id(), request.header());
    std::string command = request.header().command();

    if (!command.empty()) {
      // If we have a header command treat the data as a batch
      i_do_query(s, d, command, request, response, true);
    } else {
      // Parse each objects command and execute them
      for (int i = 0; i < request.payload_size(); i++) {
        ::PB::Commands::QueryRequestMessage local_request_message;
        const ::PB::Commands::QueryRequestMessage::Request &local_request = request.payload(i);
        local_request_message.mutable_header()->CopyFrom(request.header());
        local_request_message.add_payload()->CopyFrom(local_request);
        const std::string &command_name = local_request.command();
        ::PB::Commands::QueryResponseMessage local_response_message;
        i_do_query(s, d, command_name, local_request_message, local_response_message, false);
        for (int j = 0; j < local_response_message.payload_size(); j++) {
          response.add_payload()->CopyFrom(local_response_message.payload(j));
        }
      }
    }
  }
}

po::options_description client::configuration::create_descriptor(const std::string &command, client::destination_container &source,
                                                                 client::destination_container &destination) const {
  po::options_description desc = nscapi::program_options::create_desc(command);
  desc.add(add_common_options(source, destination));
  if (client_desc) desc.add(client_desc(source, destination));
  return desc;
}

void client::configuration::i_do_query(destination_container &s, destination_container &d, std::string command,
                                       const PB::Commands::QueryRequestMessage &request, PB::Commands::QueryResponseMessage &response, bool use_header) {
  try {
    bool custom_command = false;

    const boost::optional<command_container> custom = find_command(command);
    if (custom) {
      command = custom.value().command;
      custom_command = true;
      // TODO: Build argument vector here!
    }
    // Prefix and suffix both select forwarding. Test the suffix with
    // ends_with: command.size() - 8 underflows for a shorter name and the
    // substr then throws, which the catch at the bottom turns into an
    // "Exception processing command line" answer for every command under
    // eight characters.
    if (boost::algorithm::starts_with(command, "forward_") || boost::algorithm::ends_with(command, "_forward")) {
      for (const PB::Commands::QueryRequestMessage::Request &p : request.payload()) {
        if (p.arguments_size() > 0) {
          for (const std::string &a : p.arguments()) {
            if (a == "help-pb") {
              ::PB::Registry::ParameterDetails details;
              ::PB::Registry::ParameterDetail *td = details.add_parameter();
              td->set_name("*");
              td->set_short_description("This command will forward all arguments to remote system");
              nscapi::protobuf::functions::set_response_good_wdata(*response.add_payload(), details.SerializeAsString());
              return;
            }
          }
        }
      }
      // No arguments are parsed here, but the header still decides where the
      // request goes: apply() has already laid its host entry for this target
      // over the configured one, so a forwarded request is held to the same
      // terms as one built from options.
      const std::string refused = check_forward_overrides(d);
      if (!refused.empty()) return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), refused);
      if (!handler->query(s, d, request, response)) nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " failed");
    } else {
      po::options_description desc = create_descriptor(command, s, d);
      payload_builder builder;
      if (boost::algorithm::starts_with(command, "check_") || boost::algorithm::ends_with(command, "_query")) {
        builder.set_type(payload_builder::type_query);
        desc.add(add_query_options(s, d, builder));
      } else if (command.substr(0, 5) == "exec_") {
        builder.set_type(payload_builder::type_exec);
        desc.add(add_exec_options(s, d, builder));
      } else if (command.substr(0, 7) == "submit_") {
        builder.set_type(payload_builder::type_submit);
        desc.add(add_submit_options(s, d, builder));
      } else {
        return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " not found");
      }
      boost::program_options::variables_map vm;
      reader->process(desc, s, d);
      // Parse the request's arguments against the descriptor. Factored out
      // because --target has to be able to run it a second time, once the
      // target it names has been applied.
      bool parse_failed = false;
      const auto parse_arguments = [&]() {
        if (custom_command) {
          // TODO: Parse argument vector here
          return true;
        }
        if (use_header) {
          // TODO: Parse header here
          return true;
        }
        for (int i = 0; i < request.payload_size(); i++) {
          ::PB::Commands::QueryResponseMessage::Response resp;
          // Apply any arguments from command line
          po::positional_options_description p;
          p.add("argument", -1);

          if (!nscapi::program_options::process_arguments_from_request(vm, desc, request.payload(i), resp, p)) {
            response.add_payload()->CopyFrom(resp);
            parse_failed = true;
            return false;
          }
        }
        return true;
      };
      if (!parse_arguments()) return;

      // target=/-t names another configured target: apply it, then re-apply
      // the command line so an explicit option still beats what the target
      // says. i_do_exec has always done this; the query path silently ignored
      // it, so `target=` did nothing for exactly the callers (REST, NRPE) that
      // reach a client command as a query - including anyone following the
      // advice check_host_override() gives.
      if (d.has_data("$target.id$")) {
        const std::string t = d.get_string_data("$target.id$");
        object_handler_type::object_instance op = find_target(t);
        if (op) {
          d.apply(op);
          d.apply(t, request.header());
          builder.reset();
          if (!parse_arguments()) return;
        }
      }
      if (parse_failed) return;

      const std::string refused = check_request_overrides(vm, d);
      if (!refused.empty()) return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), refused);

      if (client_pre) {
        if (!client_pre(s, d)) return;
      }

      if (builder.is_query()) {
        PB::Commands::QueryResponseMessage local_response;
        if (!handler->query(s, d, builder.query_message, local_response)) {
          return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " failed");
        }
        for (const ::PB::Commands::QueryResponseMessage::Response &td : local_response.payload()) {
          response.add_payload()->CopyFrom(td);
        }
      } else if (builder.is_exec()) {
        PB::Commands::ExecuteResponseMessage local_response;
        if (!handler->exec(s, d, builder.exec_message, local_response)) {
          return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " failed");
        }
        for (const ::PB::Commands::ExecuteResponseMessage::Response &td : local_response.payload()) {
          nscapi::protobuf::functions::copy_response(command, response.add_payload(), td);
        }
        // TODO: Convert reply to native reply
      } else if (builder.is_submit()) {
        PB::Commands::SubmitResponseMessage local_response;
        if (!handler->submit(s, d, builder.submit_message, local_response)) {
          return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " failed");
        }
        for (const ::PB::Commands::SubmitResponseMessage::Response &td : local_response.payload()) {
          nscapi::protobuf::functions::copy_response(command, response.add_payload(), td);
        }
      } else {
        return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " not found");
      }
    }
  } catch (const std::exception &e) {
    return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), "Exception processing command line: " + utf8::utf8_from_native(e.what()));
  }
}

bool client::configuration::do_exec(const PB::Commands::ExecuteRequestMessage &request, PB::Commands::ExecuteResponseMessage &response,
                                    const std::string &default_command_arg) {
  PB::Commands::ExecuteResponseMessage local_response;

  std::string target = "default";
  if (!request.header().recipient_id().empty())
    target = request.header().recipient_id();
  else if (!request.header().destination_id().empty())
    target = request.header().destination_id();

  for (const std::string &t : str::utils::split_lst(target, std::string(","))) {
    destination_container d = get_target(t);
    destination_container s = get_sender();

    // Next apply the header object
    d.apply(t, request.header());
    s.apply(request.header().sender_id(), request.header());

    if (d.has_data("command")) {
      std::string command = d.get_string_data("command");
      // If we have a header command treat the data as a batch
      return i_do_exec(s, d, command, request, response, true);
    } else {
      bool found = false;
      // Parse each objects command and execute them
      for (int i = 0; i < request.payload_size(); i++) {
        ::PB::Commands::ExecuteRequestMessage local_request_message;
        const ::PB::Commands::ExecuteRequestMessage::Request &local_request = request.payload(i);
        local_request_message.mutable_header()->CopyFrom(request.header());
        local_request_message.add_payload()->CopyFrom(local_request);
        std::string command = local_request.command();
        if (command.empty()) command = default_command_arg;
        ::PB::Commands::ExecuteResponseMessage local_response_message;
        if (i_do_exec(s, d, command, local_request_message, local_response_message, false)) {
          found = true;
        }
        for (int j = 0; j < local_response_message.payload_size(); j++) {
          response.add_payload()->CopyFrom(local_response_message.payload(j));
        }
      }
      if (!found) {
        nscapi::protobuf::functions::set_response_bad(*response.add_payload(), "failed");
      }
      return found;
    }
  }
  return false;
}

bool client::configuration::i_do_exec(destination_container &s, destination_container &d, std::string command,
                                      const PB::Commands::ExecuteRequestMessage &request, PB::Commands::ExecuteResponseMessage &response, bool use_header) {
  try {
    bool custom_command = false;

    const boost::optional<command_container> custom = find_command(command);
    if (custom) {
      command = custom.value().command;
      custom_command = true;
      // TODO: Build argument vector here!
    }
    if (command.substr(0, 8) == "forward_") {
      const std::string refused = check_forward_overrides(d);
      if (!refused.empty()) {
        nscapi::protobuf::functions::set_response_bad(*response.add_payload(), refused);
        return true;
      }
      if (!handler->exec(s, d, request, response)) {
        nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " failed");
        return true;
      }
    } else {
      boost::program_options::variables_map vm;
      po::options_description desc = create_descriptor(command, s, d);
      payload_builder builder;
      if (command.substr(0, 6) == "check_" || command.empty()) {
        builder.set_type(payload_builder::type_query);
        desc.add(add_query_options(s, d, builder));
      } else if (command.substr(0, 5) == "exec_") {
        builder.set_type(payload_builder::type_exec);
        desc.add(add_exec_options(s, d, builder));
      } else if (boost::algorithm::starts_with(command, "submit_") || boost::algorithm::ends_with(command, "_submit")) {
        builder.set_type(payload_builder::type_submit);
        desc.add(add_submit_options(s, d, builder));
      } else {
        nscapi::protobuf::functions::set_response_bad(*response.add_payload(), "Module does not know of any command called: " + command);
        return false;
      }
      reader->process(desc, s, d);
      if (custom_command) {
        // TODO: Parse argument vector here
      } else if (use_header) {
        // TODO: Parse header here
      } else {
        for (int i = 0; i < request.payload_size(); i++) {
          ::PB::Commands::ExecuteResponseMessage::Response resp;
          // Apply any arguments from command line
          // TODO: This is broken as it overwrite the source/targets
          if (!nscapi::program_options::process_arguments_from_request(vm, desc, request.payload(i), resp)) {
            response.add_payload()->CopyFrom(resp);
            return true;
          }
        }
      }
      if (d.has_data("$target.id$")) {
        std::string t = d.get_string_data("$target.id$");

        // If we have a target, apply it
        object_handler_type::object_instance op = find_target(t);
        if (op) {
          d.apply(op);

          // Next apply the header object
          d.apply(t, request.header());
        }

        // If we have --target speciied apply the target and reapply the command line
        builder.reset();
        if (custom_command) {
          // TODO: Parse argument vector here
        } else if (use_header) {
          // TODO: Parse header here
        } else {
          for (int i = 0; i < request.payload_size(); i++) {
            ::PB::Commands::ExecuteResponseMessage::Response resp;
            // Apply any arguments from command line
            // TODO: This is broken as it overwrite the source/targets
            if (!nscapi::program_options::process_arguments_from_request(vm, desc, request.payload(i), resp)) {
              response.add_payload()->CopyFrom(resp);
              return true;
            }
          }
        }
      }
      // After --target has had its say: the guard applies to whichever
      // configured target the connection ends up loaded from.
      const std::string refused = check_request_overrides(vm, d);
      if (!refused.empty()) {
        nscapi::protobuf::functions::set_response_bad(*response.add_payload(), refused);
        return true;
      }

      if (builder.type == payload_builder::type_query) {
        PB::Commands::QueryResponseMessage local_response;
        if (!handler->query(s, d, builder.query_message, local_response)) {
          nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " failed");
          return true;
        }
        for (const ::PB::Commands::QueryResponseMessage::Response &td : local_response.payload()) {
          nscapi::protobuf::functions::copy_response(command, response.add_payload(), td);
        }
      } else if (builder.type == payload_builder::type_exec) {
        PB::Commands::ExecuteResponseMessage local_response;
        if (!handler->exec(s, d, builder.exec_message, local_response)) {
          nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " failed");
          return true;
        }
        for (const ::PB::Commands::ExecuteResponseMessage::Response &td : local_response.payload()) {
          response.add_payload()->CopyFrom(td);
        }
      } else if (builder.type == payload_builder::type_submit) {
        PB::Commands::SubmitResponseMessage local_response;
        if (!handler->submit(s, d, builder.submit_message, local_response)) {
          nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " failed");
          return true;
        }
        for (const ::PB::Commands::SubmitResponseMessage::Response &td : local_response.payload()) {
          nscapi::protobuf::functions::copy_response(command, response.add_payload(), td);
        }
      }
    }
    return true;
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response.add_payload(), "Exception processing command line: " + utf8::utf8_from_native(e.what()));
    return true;
  }
}

void client::configuration::do_submit_item(const PB::Commands::SubmitRequestMessage &request, const destination_container &s, destination_container d,
                                           PB::Commands::SubmitResponseMessage &response) {
  // Parse each objects command and execute them
  for (const ::PB::Commands::QueryResponseMessage::Response &local_request : request.payload()) {
    ::PB::Commands::SubmitRequestMessage local_request_message;
    local_request_message.mutable_header()->CopyFrom(request.header());
    local_request_message.add_payload()->CopyFrom(local_request);
    ::PB::Commands::SubmitResponseMessage local_response_message;
    i_do_submit(s, d, "forward_raw", local_request_message, local_response_message, false);
    for (const ::PB::Commands::SubmitResponseMessage_Response &p : local_response_message.payload()) {
      response.add_payload()->CopyFrom(p);
    }
  }
}

void client::configuration::do_submit(const PB::Commands::SubmitRequestMessage &request, PB::Commands::SubmitResponseMessage &response) {
  PB::Commands::ExecuteResponseMessage local_response;

  std::string target = "default";
  if (!request.header().recipient_id().empty()) {
    std::string r = request.header().recipient_id();
    target = request.header().recipient_id();
  } else if (!request.header().destination_id().empty())
    target = request.header().destination_id();

  for (const std::string &t : str::utils::split_lst(target, std::string(","))) {
    destination_container d = get_target(t);
    destination_container s = get_sender();

    // Next apply the header object
    d.apply(t, request.header());
    s.apply(request.header().sender_id(), request.header());

    if (d.has_data("command")) {
      std::string command = d.get_string_data("command");
      // If we have a header command treat the data as a batch
      i_do_submit(s, d, command, request, response, true);
    } else {
      do_submit_item(request, s, d, response);
    }
  }
}

void client::configuration::i_do_submit(const destination_container &s, destination_container &d, std::string command,
                                        const PB::Commands::SubmitRequestMessage &request, PB::Commands::SubmitResponseMessage &response, bool use_header) {
  try {
    boost::program_options::variables_map vm;

    const boost::optional<command_container> custom = find_command(command);
    if (custom) {
      command = custom.value().command;
      // TODO: Build argument vector here!
    }
    if (command.substr(0, 8) == "forward_") {
      // Every passive result reaches its client through here (do_submit_item
      // forwards each one as forward_raw), so this is the guard for anything
      // a submission's header host entry tries to change.
      const std::string refused = check_forward_overrides(d);
      if (!refused.empty()) return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), refused);
      if (!handler->submit(s, d, request, response)) return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " failed");
    } else {
      return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), command + " not found");
    }
  } catch (const std::exception &e) {
    return nscapi::protobuf::functions::set_response_bad(*response.add_payload(), "Exception processing command line: " + utf8::utf8_from_native(e.what()));
  }
}

void client::configuration::do_metrics(const PB::Metrics::MetricsMessage &request) const {
  std::string target = "default";
  if (!request.header().recipient_id().empty())
    target = request.header().recipient_id();
  else if (!request.header().destination_id().empty())
    target = request.header().destination_id();

  for (const std::string &t : str::utils::split_lst(target, std::string(","))) {
    destination_container d = get_target(t);
    destination_container s = get_sender();

    // Next apply the header object
    d.apply(t, request.header());
    s.apply(request.header().sender_id(), request.header());

    handler->metrics(s, d, request);
  }
}

void client::configuration::finalize(const std::shared_ptr<nscapi::settings_proxy> &settings) {
  boost::unique_lock<boost::shared_mutex> lock(tables_mutex_);
  targets.add_samples(settings);
  targets.add_missing(settings, "default", "");
}
void payload_builder::set_result(const std::string &value) {
  if (is_submit()) {
    get_submit_payload()->set_result(nscapi::protobuf::functions::parse_nagios(value));
  } else if (is_exec()) {
    throw client::cli_exception("result not supported for exec");
  } else {
    throw client::cli_exception("result not supported for query");
  }
}

void payload_builder::set_batch(const std::vector<std::string> &data) {
  if (is_submit()) {
    for (const std::string &e : data) {
      submit_payload = submit_message.add_payload();
      std::vector<std::string> line;
      boost::iter_split(line, e, boost::algorithm::first_finder(separator));
      if (line.size() >= 3) set_message(line[2]);
      if (line.size() >= 2) set_result(line[1]);
      if (!line.empty()) set_command(line[0]);
    }
  } else if (type == type_exec) {
    for (const std::string &e : data) {
      exec_payload = exec_message.add_payload();
      std::list<std::string> line;
      boost::iter_split(line, e, boost::algorithm::first_finder(separator));
      if (!line.empty()) {
        set_command(line.front());
        line.pop_front();
      }
      for (const std::string &a : line) {
        get_exec_payload()->add_arguments(a);
      }
    }
  } else {
    for (const std::string &e : data) {
      query_payload = query_message.add_payload();
      std::list<std::string> line;
      boost::iter_split(line, e, boost::algorithm::first_finder(separator));
      if (!line.empty()) {
        set_command(line.front());
        line.pop_front();
      }
      for (const std::string &a : line) {
        get_query_payload()->add_arguments(a);
      }
    }
  }
}
