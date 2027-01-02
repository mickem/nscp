// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "NSCAClient.h"

#include <discovery/target_settings.hpp>
#include <memory>
#include <net/socket/socket_helpers.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/settings_functions.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscpcrypt/nscpcrypt.hpp>
#include <sstream>
#include <str/utf8.hpp>
#include <str/utils.hpp>
#include <utility>

#include "nsca_client.hpp"
#include "nsca_handler.hpp"

/**
 * Default c-tor
 * @return
 */
NSCAClient::NSCAClient()
    : simple_plugin(), client_("nsca", std::make_shared<nsca_client::nsca_client_handler>(), std::make_shared<nsca_handler::options_reader_impl>()) {}

/**
 * Default d-tor
 * @return
 */
NSCAClient::~NSCAClient() = default;

bool NSCAClient::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode) {
  try {
    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias("NSCA", std::move(alias), "client");
    client_.set_path(settings.alias().get_settings_path("targets"));

    // clang-format off
    settings.alias().add_path_to_settings()
      ("NSCA CLIENT SECTION", "Section for NSCA passive check module.")

      ("handlers", sh::fun_values_path([this] (auto key, auto value) { this->add_command(key, value); }),
	      "CLIENT HANDLER SECTION", "",
	      "CLIENT HANDLER", "For more configuration options add a dedicated section")

      ("targets", sh::fun_values_path([this] (auto key, auto value) { this->add_target(key, value); }),
	      "REMOTE TARGET DEFINITIONS", "",
	      "TARGET", "For more configuration options add a dedicated section")
      ;

    // clang-format on
    settings.alias()
        .add_key_to_settings()
        .add_string("hostname", sh::string_key(&hostname_, "auto"), "HOSTNAME",
                    "The host name of the monitored computer.\nSet this to auto (default) to use the windows name of the computer.\n\n"
                    "auto\tHostname\n"
                    "${host}\tHostname\n"
                    "${host_lc}\tHostname in lowercase\n"
                    "${host_uc}\tHostname in uppercase\n"
                    "${domain}\tDomainname\n"
                    "${domain_lc}\tDomainname in lowercase\n"
                    "${domain_uc}\tDomainname in uppercase\n"
                    "${address_ipv4}\tIPv4 address of the computer\n"
                    "${address_ipv6}\tIPv6 address of the computer (lowercase, compressed)\n"
                    "${address_ipv6_lc}\tIPv6 address in lowercase (compressed)\n"
                    "${address_ipv6_uc}\tIPv6 address in uppercase (compressed)\n"
                    "${address_ipv6_lc_comp}\tIPv6 address in lowercase, compressed (2001:db8::7)\n"
                    "${address_ipv6_lc_uncomp}\tIPv6 address in lowercase, uncompressed (2001:0db8:0000:0000:0000:0000:0000:0007)\n"
                    "${address_ipv6_uc_comp}\tIPv6 address in uppercase, compressed\n"
                    "${address_ipv6_uc_uncomp}\tIPv6 address in uppercase, uncompressed\n")

        .add_string("encoding", sh::string_key(&encoding_, ""), "NSCA DATA ENCODING", "", true)

        .add_string("channel", sh::string_key(&channel_, "NSCA"), "CHANNEL", "The channel to listen to.");

    settings.register_all();
    settings.notify();

    client_.finalize(nscapi::settings_proxy::create(get_id(), get_core()));

    nscapi::core_helper core(get_core(), get_id());
    core.register_channel(channel_);

    hostname_ = socket_helpers::expand_hostname(hostname_);
    client_.set_sender(hostname_);
  } catch (nsclient::nsclient_exception &e) {
    NSC_LOG_ERROR_EXR("NSClient API exception: ", e);
    return false;
  } catch (std::exception &e) {
    NSC_LOG_ERROR_EXR("loading", e);
    return false;
  } catch (...) {
    NSC_LOG_ERROR_EX("loading");
    return false;
  }
  return true;
}

//////////////////////////////////////////////////////////////////////////
// Settings helpers
//

void NSCAClient::add_target(const std::string &key, const std::string &arg) {
  try {
    client_.add_target(nscapi::settings_proxy::create(get_id(), get_core()), key, arg);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add target: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add target: " + key);
  }
}

void NSCAClient::add_command(const std::string &key, const std::string &arg) {
  try {
    nscapi::core_helper core(get_core(), get_id());
    std::string k = client_.add_command(key, arg);
    if (!k.empty()) core.register_command(k.c_str(), "NSCA relay for: " + key);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add command: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add command: " + key);
  }
}

/**
 * Unload (terminate) module.
 * Attempt to stop the background processing thread.
 * @return true if successfully, false if not (if not things might be bad)
 */
bool NSCAClient::unloadModule() {
  client_.clear();
  return true;
}

void NSCAClient::query_fallback(const PB::Commands::QueryRequestMessage &request_message, PB::Commands::QueryResponseMessage &response_message) {
  client_.do_query(request_message, response_message);
}

bool NSCAClient::commandLineExec(int target_mode, const PB::Commands::ExecuteRequestMessage &request, PB::Commands::ExecuteResponseMessage &response) {
  for (const PB::Commands::ExecuteRequestMessage::Request &payload : request.payload()) {
    // This module's own command, and only the two ways it can arrive: `nscp
    // nsca install ...` (the module's alias), or an exec aimed at this module
    // by name. Matching `arguments(0) == "install"` on its own was enough for
    // any broadcast exec whose first argument happened to be "install" to
    // enable the module and write settings - WEBServer checks the command name
    // for the same reason.
    const bool addressed_to_us = payload.command() == "nsca" || target_mode == NSCAPI::target_module;
    if (addressed_to_us && payload.arguments_size() > 0 && payload.arguments(0) == "install") {
      PB::Commands::ExecuteResponseMessage::Response *rp = response.add_payload();
      return cli_install(payload, rp);
    }
  }
  if (target_mode == NSCAPI::target_module) {
    return client_.do_exec(request, response, "submit_");
  }
  return false;
}

namespace {
const std::string kTargetPath = "/settings/NSCA/client/targets/default";
const std::string kClientPath = "/settings/NSCA/client";
const std::string kServerPath = "/settings/NSCA/server";

// True for a /modules value that actually loads the module.
bool module_is_enabled(const std::string &value) {
  return !value.empty() && value != "disabled" && value != "0" && value != "false";
}
}  // namespace

// Resolve a cipher name to the id the modules use, or refuse. Writing a name
// the agent cannot resolve and reporting success leaves a dead module at the
// next restart - NSCAServer declines to load on it, a client target throws at
// the first submission - and encryption_to_int() is the same resolver both of
// those go through, so it also answers "is this one of the names for no cipher"
// without this command re-implementing the list.
//
// `from_command_line` only shapes the message: a name that came off disk is not
// the operator's typo of the moment, and they need to be told where it is and
// that --encryption replaces it.
bool NSCAClient::resolve_cipher(const std::string &encryption, bool from_command_line, int &resolved,
                                PB::Commands::ExecuteResponseMessage::Response *response) const {
  try {
    resolved = nscp::encryption::helpers::encryption_to_int(encryption);
    return true;
  } catch (const nscp::encryption::encryption_exception &e) {
    const std::string where =
        from_command_line ? "" : " - the value already in the configuration, which --encryption <cipher> replaces";
    nscapi::protobuf::functions::set_response_bad(*response, "Unknown cipher '" + encryption + "'" + where + ": " +
                                                                utf8::utf8_from_native(e.what()) + "\nAvailable: " +
                                                                nscp::encryption::helpers::get_crypto_string(", "));
    return false;
  }
}

bool NSCAClient::cli_install(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) const {
  namespace pf = nscapi::protobuf::functions;
  po::options_description desc;

  install_args args;
  bool server = false;

  // options_description takes a const char*, and the cipher list is computed,
  // so it needs a string that outlives the add_options() call below. (The
  // module's other option blocks get away with `.c_str()` on a temporary
  // because boost copies it immediately; a named local does not rely on that.)
  const std::string encryption_help = std::string("Cipher, which has to match `decryption_method` in the daemon's nsca.cfg. Available:\n") +
                                      nscp::encryption::helpers::get_crypto_string("\n");

  // clang-format off
  desc.add_options()("help", "Show help.")
      ("server", po::value<bool>(&server)->implicit_value(true)->default_value(false),
       "Configure the *listening* side (NSCAServer) - the port this agent accepts NSCA submissions on and the key the hosts submitting to it use. "
       "Without it only submission is configured, which is what almost every agent wants. The two sides have separate keys on purpose: they are "
       "shared with different peers, and NSCAServer reads neither the client's key nor /settings/default.")
      ("host", po::value<std::string>(&args.host), "Address of the NSCA server (the machine running the nsca daemon) to submit results to.")
      ("port", po::value<std::string>(&args.port),
       "Port to use: the one the nsca daemon listens on (5667 unless it was changed), or with --server the port to listen on.")
      ("password", po::value<std::string>(&args.password),
       "The shared key. NSCA encrypts with it rather than verifying it, so it has to be the same string as `password` in the daemon's nsca.cfg - or, "
       "with --server, the key every host submitting here uses. It is stored in clear text because a hash is not a key, and it is not the "
       "/settings/default password the web UI and check_nt verify callers against.")
      ("encryption", po::value<std::string>(&args.encryption), encryption_help.c_str())
      ("hostname", po::value<std::string>(&args.hostname),
       "The host name to submit results as. It has to match the host as Nagios/Icinga knows it, not necessarily this machine's name; `auto` uses "
       "the computer name. Submission only.")
      ;
  // clang-format on

  try {
    po::variables_map vm;
    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);
    po::parsed_options parsed = cmd.run();
    po::store(parsed, vm);
    po::notify(vm);

    if (vm.count("help")) {
      pf::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }

    if (server) {
      // Submission-only options would silently do nothing here, and a typo in
      // which side is being configured is worth a refusal rather than a
      // half-configured agent.
      if (!args.host.empty() || !args.hostname.empty()) {
        pf::set_response_bad(*response,
                             "--host and --hostname configure submission, not the listening side. With --server pass --port, --password and "
                             "--encryption; run the command again without --server to point this agent at a daemon.");
        return true;
      }
      return install_server(args, response);
    }
    return install_client(args, response);
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response);
    return true;
  }
}

bool NSCAClient::install_client(const install_args &in, PB::Commands::ExecuteResponseMessage::Response *response) const {
  namespace pf = nscapi::protobuf::functions;
  install_args args = in;
  const std::string &target_path = kTargetPath;
  const std::string &client_path = kClientPath;
  const std::string &server_path = kServerPath;

  // What is on disk already, so an option left out keeps its value. Also
  // whether NSCAServer is running, because it needs a key of its own and an
  // operator who has just set one here is the one to tell.
  std::string current_address, current_port, current_password, current_encryption, current_hostname;
  std::string nsca_server_module, nsca_server_password;
  pf::settings_query q(get_id());
  q.get(target_path, "address", "");
  q.get(target_path, "port", "");
  q.get(target_path, "password", "");
  q.get(target_path, "encryption", "");
  q.get(client_path, "hostname", "");
  q.get("/modules", "NSCAServer", "");
  q.get(server_path, "password", "");
  get_core()->settings_query(q.request(), q.response());
  if (!q.validate_response()) {
    pf::set_response_bad(*response, q.get_response_error());
    return true;
  }
  for (const pf::settings_query::key_values &val : q.get_query_key_response()) {
    if (val.matches(target_path, "address"))
      current_address = val.get_string();
    else if (val.matches(target_path, "port"))
      current_port = val.get_string();
    else if (val.matches(target_path, "password"))
      current_password = val.get_string();
    else if (val.matches(target_path, "encryption"))
      current_encryption = val.get_string();
    else if (val.matches(client_path, "hostname"))
      current_hostname = val.get_string();
    else if (val.matches("/modules", "NSCAServer"))
      nsca_server_module = val.get_string();
    else if (val.matches(server_path, "password"))
      nsca_server_password = val.get_string();
  }

  if (args.host.empty()) args.host = current_address;
  if (args.port.empty()) args.port = current_port;
  if (args.password.empty()) args.password = current_password;
  if (args.encryption.empty()) args.encryption = current_encryption;
  if (args.hostname.empty()) args.hostname = current_hostname;

  // A submission with nowhere to go is the one thing worth refusing over: the
  // module would load, register its channel and drop every result.
  if (args.host.empty()) {
    pf::set_response_bad(*response,
                         "No NSCA server to submit to. Pass --host <address of the machine running the nsca daemon>; --port, --password, "
                         "--encryption and --hostname are optional and keep their current values when left out.");
    return true;
  }
  // Only default the cipher on a fresh target, so a re-run never silently
  // changes a cipher the daemon is configured for.
  if (args.encryption.empty()) args.encryption = "aes256";
  int cipher = 0;
  if (!resolve_cipher(args.encryption, !in.encryption.empty(), cipher, response)) return true;

  std::stringstream result;
  pf::settings_query s(get_id());
  // What is written is worked out by the code `nscp setup` shares
  // (discovery/target_settings.hpp), so the two set NSCA up the same way.
  target_settings::nsca_client wanted;
  wanted.address = args.host;
  wanted.port = args.port;
  wanted.password = args.password;
  wanted.encryption = args.encryption;
  wanted.hostname = args.hostname;
  for (const target_settings::setting &v : target_settings::nsca_client_settings(wanted)) s.set(v.path, v.key, v.value);
  s.save();
  get_core()->settings_query(s.request(), s.response());
  if (!s.validate_response()) {
    pf::set_response_bad(*response, s.get_response_error());
    return true;
  }

  result << "Submitting NSCA results to " << args.host << (args.port.empty() ? "" : ":" + args.port) << " with encryption " << args.encryption
         << "." << std::endl;
  if (!args.hostname.empty()) {
    result << "Submitting as host name " << args.hostname << "." << std::endl;
  }
  if (args.password.empty()) {
    result << "WARNING: no password set. NSCA derives its key from the password, so an empty one is a well-known key: anyone who can reach the" << std::endl;
    result << "         daemon can forge submissions. Pass --password <the key from the daemon's nsca.cfg>." << std::endl;
  } else {
    result << "The key must match `password` in the daemon's nsca.cfg, and the cipher its `decryption_method`." << std::endl;
  }
  // The listening side does not borrow this key - it is the secret shared with
  // a remote daemon, not with the hosts submitting here - and it refuses to
  // start without one of its own. An operator who just configured submission
  // is the one to tell, before the next restart drops the server.
  if (module_is_enabled(nsca_server_module) && nsca_server_password.empty()) {
    result << "WARNING: NSCAServer is enabled but has no key of its own, and it does not use this one: this key is shared with the" << std::endl;
    result << "         daemon above, not with the hosts submitting to this agent. It refuses to start until you set" << std::endl;
    result << "         password=<the key those hosts use> under [" << server_path << "], or run `nscp nsca install --server" << std::endl;
    result << "         --password <that key>`." << std::endl;
  }
  result << "Restart nsclient++ for the change to take effect." << std::endl;
  pf::set_response_good(*response, result.str());
  return true;
}

bool NSCAClient::install_server(const install_args &in, PB::Commands::ExecuteResponseMessage::Response *response) const {
  namespace pf = nscapi::protobuf::functions;
  install_args args = in;
  const std::string &server_path = kServerPath;

  // As on the client side, an option left out keeps what is on disk.
  std::string current_port, current_password, current_encryption;
  pf::settings_query q(get_id());
  q.get(server_path, "port", "");
  q.get(server_path, "password", "");
  q.get(server_path, "encryption", "");
  get_core()->settings_query(q.request(), q.response());
  if (!q.validate_response()) {
    pf::set_response_bad(*response, q.get_response_error());
    return true;
  }
  for (const pf::settings_query::key_values &val : q.get_query_key_response()) {
    if (val.matches(server_path, "port"))
      current_port = val.get_string();
    else if (val.matches(server_path, "password"))
      current_password = val.get_string();
    else if (val.matches(server_path, "encryption"))
      current_encryption = val.get_string();
  }

  if (args.port.empty()) args.port = current_port;
  if (args.password.empty()) args.password = current_password;
  if (args.encryption.empty()) args.encryption = current_encryption;
  // Only default the cipher on a fresh section, so a re-run never silently
  // changes a cipher the submitting hosts are configured for.
  if (args.encryption.empty()) args.encryption = "aes256";

  int cipher = 0;
  if (!resolve_cipher(args.encryption, !in.encryption.empty(), cipher, response)) return true;
  const bool encrypted = cipher != nscp::encryption::helpers::no_encryption;
  // Writing a server that cannot start is worse than refusing: with a cipher
  // and no key it declines to load, because an empty password is a well-known
  // key anyone who can reach the port could forge submissions with.
  if (encrypted && args.password.empty()) {
    pf::set_response_bad(*response,
                         "No key for the listening side. NSCA derives its key from the password, so an empty one is a well-known key and the server "
                         "refuses to start with it. Pass --password <the key every host submitting here uses>, or --encryption none if the payload "
                         "genuinely needs no protection.");
    return true;
  }

  std::stringstream result;
  pf::settings_query s(get_id());
  s.set("/modules", "NSCAServer", "enabled");
  if (!args.port.empty()) s.set(server_path, "port", args.port);
  s.set(server_path, "encryption", args.encryption);
  s.set(server_path, "password", args.password);
  s.save();
  get_core()->settings_query(s.request(), s.response());
  if (!s.validate_response()) {
    pf::set_response_bad(*response, s.get_response_error());
    return true;
  }

  result << "Accepting NSCA submissions on port " << (args.port.empty() ? "5667" : args.port) << " with encryption " << args.encryption << "."
         << std::endl;
  if (encrypted) {
    result << "The key must match what every submitting host sends with: `password` in another agent's NSCA client target, or in nsca.cfg."
           << std::endl;
  } else {
    result << "WARNING: encryption is off, so submissions are accepted in the clear and anyone who can reach the port can forge them." << std::endl;
  }
  result << "This key is the listening side's own; submission to a remote daemon is configured separately, without --server." << std::endl;
  result << "Restart nsclient++ for the change to take effect." << std::endl;
  pf::set_response_good(*response, result.str());
  return true;
}

void NSCAClient::handleNotification(const std::string &, const PB::Commands::SubmitRequestMessage &request_message,
                                    PB::Commands::SubmitResponseMessage *response_message) {
  client_.do_submit(request_message, *response_message);
}
