// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "NRPEClient.h"

#include <config.h>

#include <boost/filesystem.hpp>
#include <memory>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_convert.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/settings_functions.hpp>
#include <nscapi/settings/helper.hpp>

#include "nrpe_client.hpp"
#include "nrpe_handler.hpp"

namespace sh = nscapi::settings_helper;

/**
 * Default c-tor
 * @return
 */
NRPEClient::NRPEClient() : client_("nrpe", std::make_shared<nrpe_client::nrpe_client_handler<> >(), std::make_shared<nrpe_handler::options_reader_impl>()) {}

/**
 * Default d-tor
 * @return
 */
NRPEClient::~NRPEClient() {}

bool NRPEClient::loadModuleEx(const std::string &alias, NSCAPI::moduleLoadMode) {
  try {
    client_.clear();
    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias("NRPE", alias, "client");

    client_.set_path(settings.alias().get_settings_path("targets"));

    // clang-format off
    settings.alias().add_path_to_settings()
      ("NRPE CLIENT SECTION", "Section for NRPE active/passive check module.")
      ("handlers", sh::fun_values_path([this] (const auto key, const auto value) { this->add_command(key, value); }),
	      "CLIENT HANDLER SECTION", "",
	      "TARGET", "For more configuration options add a dedicated section")
      ("targets", sh::fun_values_path([this] (const auto key, const auto value) { this->add_target(key, value); }),
	      "REMOTE TARGET DEFINITIONS", "",
	      "TARGET", "For more configuration options add a dedicated section")
    ;
    // clang-format on

    settings.alias().add_key_to_settings().add_string("channel", sh::string_key(&channel_, "NRPE"), "CHANNEL", "The channel to listen to.");

    settings.register_all();
    settings.notify();

    client_.finalize(nscapi::settings_proxy::create(get_id(), get_core()));

    nscapi::core_helper core(get_core(), get_id());
    core.register_channel(channel_);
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

void NRPEClient::add_target(const std::string &key, const std::string &args) {
  try {
    client_.add_target(nscapi::settings_proxy::create(get_id(), get_core()), key, args);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add target: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add target: " + key);
  }
}

void NRPEClient::add_command(const std::string &name, const std::string &args) {
  try {
    nscapi::core_helper core(get_core(), get_id());
    const std::string key = client_.add_command(name, args);
    if (!key.empty()) core.register_command(key.c_str(), "NRPE relay for: " + name);
  } catch (boost::program_options::validation_error &e) {
    NSC_LOG_ERROR_EXR("Failed to add command: " + name, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add command: " + name);
  }
}

/**
 * Unload (terminate) module.
 * Attempt to stop the background processing thread.
 * @return true if successfully, false if not (if not things might be bad)
 */
bool NRPEClient::unloadModule() { return true; }

void NRPEClient::query_fallback(const PB::Commands::QueryRequestMessage &request_message, PB::Commands::QueryResponseMessage &response_message) {
  client_.do_query(request_message, response_message);
}

bool NRPEClient::commandLineExec(const int target_mode, const PB::Commands::ExecuteRequestMessage &request, PB::Commands::ExecuteResponseMessage &response) {
  for (const PB::Commands::ExecuteRequestMessage::Request &payload : request.payload()) {
    if (payload.arguments_size() > 0 && payload.arguments(0) == "install") {
      PB::Commands::ExecuteResponseMessage::Response *rp = response.add_payload();
      return install_server(payload, rp);
    }
    if (payload.arguments_size() > 0 && payload.arguments(0) == "make-cert") {
      PB::Commands::ExecuteResponseMessage::Response *rp = response.add_payload();
      return make_cert(payload, rp);
    }
    if (payload.arguments_size() == 0 || payload.arguments(0) == "help") {
      PB::Commands::ExecuteResponseMessage::Response *rp = response.add_payload();
      nscapi::protobuf::functions::set_response_bad(*rp, "Usage: nscp nrpe [install|make-cert] --help");
      return true;
    }
  }
  if (target_mode == NSCAPI::target_module) return client_.do_exec(request, response, "check_nrpe");
  return false;
}

void NRPEClient::handleNotification(const std::string &, const PB::Commands::SubmitRequestMessage &request_message,
                                    PB::Commands::SubmitResponseMessage *response_message) {
  client_.do_submit(request_message, *response_message);
}

bool NRPEClient::install_server(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) const {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::options_description desc;
  std::string allowed_hosts, cert, key, arguments = "false", ciphers, insecure = "true", ca;
  unsigned int length = 1024;
  const std::string path = "/settings/NRPE/server";
  std::string verify = "peer-cert";
  std::string sslops = "no-sslv2,no-sslv3,no-tlsv1_1";
  std::string port = "5666";

  pf::settings_query q(get_id());
  q.get("/settings/default", "allowed hosts", "127.0.0.1");
  q.get(path, "insecure", "false");
  q.get(path, "ca", "");
  q.get(path, "certificate", "${certificate-path}/certificate.pem");
  q.get(path, "certificate key", "");
  q.get(path, "allow arguments", false);
  q.get(path, "allow nasty characters", false);
  q.get(path, "allowed ciphers", "");
  q.get(path, "verify mode", "");
  q.get(path, "ssl options", "");
  q.get(path, "port", "5666");

  get_core()->settings_query(q.request(), q.response());
  if (!q.validate_response()) {
    nscapi::protobuf::functions::set_response_bad(*response, q.get_response_error());
    return true;
  }
  std::list<pf::settings_query::key_values> values = q.get_query_key_response();
  for (const pf::settings_query::key_values &val : values) {
    if (val.matches("/settings/default", "allowed hosts"))
      allowed_hosts = val.get_string();
    else if (val.matches(path, "ca"))
      ca = val.get_string();
    else if (val.matches(path, "certificate"))
      cert = val.get_string();
    else if (val.matches(path, "certificate key"))
      key = val.get_string();
    else if (val.matches(path, "allowed ciphers"))
      ciphers = val.get_string();
    else if (val.matches(path, "insecure"))
      insecure = val.get_string();
    else if (val.matches(path, "allow arguments") && val.get_bool())
      arguments = "safe";
    else if (val.matches(path, "verify mode"))
      verify = val.get_string();
    else if (val.matches(path, "ssl options"))
      sslops = val.get_string();
    else if (val.matches(path, "port"))
      port = val.get_string();
  }
  for (const pf::settings_query::key_values &val : values) {
    if (val.matches(path, "allow nasty characters")) {
      if (arguments == "safe" && val.get_bool()) arguments = "all";
    }
  }

  std::stringstream result;
  if (ciphers == "ALL:!MD5:@STRENGTH:@SECLEVEL=0") {
    insecure = "true";
    // Both spellings of the secure preset. The `!aNULL` one is what the server
    // writes now; the one without it is what older installs have on disk. A
    // re-run has to recognise the string it just wrote, or `nrpe install`
    // reports "Inconsistent insecure option will overwrite" on a host it
    // configured itself a moment earlier - a downgrade warning for a downgrade
    // that is not happening.
  } else if (ciphers == "ALL:!aNULL:!ADH:!LOW:!EXP:!MD5:@STRENGTH" || ciphers == "ALL:!ADH:!LOW:!EXP:!MD5:@STRENGTH") {
    insecure = "false";
  } else if (!ciphers.empty()) {
    result << "WARNING: Inconsistent insecure option will overwrite: ciphers=" << ciphers << " with ALL:!MD5:@STRENGTH:@SECLEVEL=0\n";
    insecure = "false";
    ciphers = "ALL:!MD5:@STRENGTH:@SECLEVEL=0";
  }

  // clang-format off
  desc.add_options()
    ("help", "Show help.")
    ("allowed-hosts,h", po::value<std::string>(&allowed_hosts)->default_value(allowed_hosts),
	    "Set which hosts are allowed to connect")
    ("port", po::value<std::string>(&port)->default_value(port),
	    "Set the port NRPE listens on")
    ("ca", po::value<std::string>(&ca)->default_value(ca)->implicit_value("${certificate-path}/ca.pem"),
            "Length of payload (has to be same as on the server)")
    ("certificate", po::value<std::string>(&cert)->default_value(cert)->implicit_value("${certificate-path}/certificate.pem"),
	    "Length of payload (has to be same as on the server)")
    ("certificate-key", po::value<std::string>(&key)->default_value(key),
	    "Client certificate to use")
    ("insecure", po::value<std::string>(&insecure)->default_value(insecure)->implicit_value("true"),
            "Use \"old\" legacy NRPE.")
  ("payload-length,l", po::value<unsigned int>(&length)->default_value(1024),
	    "Length of payload (has to be same as on both the server and client)")
    ("arguments", po::value<std::string>(&arguments)->default_value(arguments)->implicit_value("safe"),
	    "Allow arguments. false=don't allow, safe=allow non escape chars, all=allow all arguments.")
    ("verify", po::value<std::string>(&verify)->default_value(verify)->implicit_value("peer-cert"),
	    "If we should validate that the client has a valid certificate. (none or peer-cert)")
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
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }

    if (insecure == "true" && verify != "none") {
      result << "WARNING: Inconsistent insecure option will overwrite verify=" << verify << " with none due to --insecure\n";
      verify = "none";
    }
    if (verify != "none" && ca.empty()) {
      std::stringstream error;
      error << "When using verify mode \"" << verify << "\" you need to specify a CA" << std::endl;
      error << "Perhaps you want --insecure to use legacy mode or perhaps you want --verify=none to disable certificate validation";
      nscapi::protobuf::functions::set_response_bad(*response, error.str());
      return true;
    }

    nscapi::protobuf::functions::settings_query s(get_id());
    result << "Enabling NRPE via SSL from: " << allowed_hosts << " on port " << port << "." << std::endl;
    s.set("/settings/default", "allowed hosts", allowed_hosts);
    s.set(MAIN_MODULES_SECTION, "NRPEServer", "enabled");
    s.set("/settings/NRPE/server", "port", port);
    // `use ssl`, not `ssl`: the server registers the former, so writing `ssl`
    // reported that NRPE was enabled via SSL while leaving a key nothing reads.
    // On a host where an operator had previously set `use ssl = false` the
    // listener then stayed plaintext while this command claimed otherwise.
    s.set("/settings/NRPE/server", "use ssl", "true");
    if (insecure == "true") {
      result << "WARNING: NRPE is currently insecure." << std::endl;
      s.set("/settings/NRPE/server", "insecure", "true");
      s.set("/settings/NRPE/server", "allowed ciphers", "ALL:!MD5:@STRENGTH:@SECLEVEL=0");
      s.set("/settings/NRPE/server", "ssl options", "");
      s.set("/settings/NRPE/server", "verify mode", "");
      s.set("/settings/NRPE/server", "ca", "");
      s.set("/settings/NRPE/server", "certificate", "");
      s.set("/settings/NRPE/server", "certificate key", "");
    } else {
      if (verify == "peer") {
        result << "WARNING: Setting verify to peer means we also allow connections without certificates." << std::endl;
      }
      if (verify == "peer-cert") {
        result << "NRPE is currently reasonably secure and will require client certificates." << std::endl;
        result << "The clients need to have a certificate issued from " << get_core()->expand_path(ca) << std::endl;
      } else {
        result << "WARNING: NRPE is not secure, while we have proper encryption there is no authentication expect for only accepting traffic from "
               << allowed_hosts << "." << std::endl;
      }
      if (key.empty())
        result << "Traffic is encrypted using " << get_core()->expand_path(cert) << "." << std::endl;
      else
        result << "Traffic is encrypted using " << get_core()->expand_path(cert) << " and " << get_core()->expand_path(key) << "." << std::endl;

      // A certificate generated here is written by root under sudo while the
      // packaged Linux service runs as `nsclient`: hand it to the owner of the
      // state directory, the service account, or the listener cannot load it.
      std::list<std::string> messages;
      socket_helpers::validate_certificate(get_core()->expand_path(cert), messages, get_core()->expand_path("${data-path}"));
      for (const auto &e : messages) {
        result << "Certificate validation: " << e << std::endl;
      }

      s.set("/settings/NRPE/server", "insecure", "false");
      // Same string as the module's own secure default. !aNULL covers both
      // families of anonymous suites (ADH is the finite-field half, AECDH the
      // elliptic-curve one); !ADH stays for readers who look for it.
      s.set("/settings/NRPE/server", "allowed ciphers", "ALL:!aNULL:!ADH:!LOW:!EXP:!MD5:@STRENGTH");
      s.set("/settings/NRPE/server", "ssl options", "no-sslv2,no-sslv3");
      s.set("/settings/NRPE/server", "verify mode", verify);
      s.set("/settings/NRPE/server", "ca", ca);
      s.set("/settings/NRPE/server", "certificate", cert);
      s.set("/settings/NRPE/server", "certificate key", key);
    }
    if (arguments == "all" || arguments == "unsafe") {
      result << "UNSAFE Arguments are allowed." << std::endl;
      s.set(path, "allow arguments", "true");
      s.set(path, "allow nasty characters", "true");
    } else if (arguments == "safe" || arguments == "true") {
      result << "SAFE Arguments are allowed." << std::endl;
      s.set(path, "allow arguments", "true");
      s.set(path, "allow nasty characters", "false");
    } else {
      result << "Arguments are NOT allowed." << std::endl;
      s.set(path, "allow arguments", "false");
      s.set(path, "allow nasty characters", "false");
    }
    s.set(path, "payload length", str::xtos(length));
    if (length != 1024) result << "WARNING: NRPE is using non standard payload length " << length << " it is better to use NRPE version 3." << std::endl;
    s.save();
    get_core()->settings_query(s.request(), s.response());
    if (!s.validate_response()) {
      nscapi::protobuf::functions::set_response_bad(*response, s.get_response_error());
      return true;
    }
    nscapi::protobuf::functions::set_response_good(*response, result.str());
    return true;
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response, "Failed to install the NRPE server");
    return true;
  }
}

bool NRPEClient::make_cert(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) const {
  namespace po = boost::program_options;
  namespace pf = nscapi::protobuf::functions;
  po::options_description desc;
  std::string cert, key;
  const std::string path = "/settings/NRPE/server";
  bool force = false;
  bool if_missing = false;
#ifdef USE_SSL
  int days = socket_helpers::default_certificate_days;
#else
  int days = 3650;
#endif
  int renew_within = -1;

  pf::settings_query q(get_id());
  q.get(path, "certificate", "${certificate-path}/certificate.pem");
  q.get(path, "certificate key", "");

  get_core()->settings_query(q.request(), q.response());
  if (!q.validate_response()) {
    nscapi::protobuf::functions::set_response_bad(*response, q.get_response_error());
    return true;
  }
  std::list<pf::settings_query::key_values> values = q.get_query_key_response();
  for (const pf::settings_query::key_values &val : values) {
    if (val.matches(path, "certificate"))
      cert = val.get_string();
    else if (val.matches(path, "certificate key"))
      key = val.get_string();
  }

  // clang-format off
  desc.add_options()
    ("help", "Show help.")
    ("certificate", po::value<std::string>(&cert)->default_value(cert),
	    "The certificate file to generate (default: the NRPE server's `certificate`).")
    ("certificate-key", po::value<std::string>(&key)->default_value(key),
	    "The NRPE server's separate key file, if it has one. A generated key goes into the certificate file, so nothing is generated while this file exists.")
    ("force", po::bool_switch(&force),
	    "Overwrite existing certificates.")
    ("if-missing", po::value<bool>(&if_missing)->implicit_value(true)->default_value(false),
	    "Succeed, keeping it, when the certificate already exists (for install scripts).")
    ("days", po::value<int>(&days)->default_value(days),
	    "How many days the generated certificate is valid (1-36500).")
    ("renew-within", po::value<int>(&renew_within),
	    "Generate the certificate when it is missing, or replace it when it expires within this many days. Only a certificate NSClient++ "
	    "generated is replaced. Exits 2 when it wrote a certificate (restart the service to use it), 0 when nothing needed doing.")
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
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return true;
    }

    const bool renew = vm.count("renew-within") > 0;
    if (days < 1 || days > 36500) {
      nscapi::protobuf::functions::set_response_bad(*response, "--days must be between 1 and 36500, not " + std::to_string(days));
      return true;
    }
    if (renew) {
      if (force) {
        nscapi::protobuf::functions::set_response_bad(*response,
                                                      "--renew-within and --force do not go together: --force replaces the certificate whatever its date");
        return true;
      }
      // A window as long as the certificate's validity would replace it on
      // every run - and a scheduled renewal restarts the service each time.
      if (renew_within < 0 || renew_within >= days) {
        nscapi::protobuf::functions::set_response_bad(*response, "--renew-within must be at least 0 and shorter than the validity (--days " +
                                                                     std::to_string(days) + "), not " + std::to_string(renew_within));
        return true;
      }
    }

    // These come from a settings query and the command line, neither of which
    // went through a path_key's per-key catch, so a mistyped token would throw
    // straight out of a CLI command. Answer the operator instead of aborting
    // with whatever the caller makes of the exception.
    std::string owner_reference;
    try {
      cert = get_core()->expand_path(cert);
      key = get_core()->expand_path(key);
      owner_reference = get_core()->expand_path("${data-path}");
    } catch (const std::exception &e) {
      nscapi::protobuf::functions::set_response_bad(*response, std::string("Failed to resolve the certificate path: ") + utf8::utf8_from_native(e.what()));
      return true;
    }

    // What was done to a certificate that is already there, before deciding
    // whether to keep it; prefixed to the answer either way.
    std::string kept_note;
    if (!force && (boost::filesystem::exists(cert) || boost::filesystem::exists(key))) {
      // A certificate an earlier `sudo nscp nrpe make-cert` generated is still
      // root's and readable by root only, so the packaged service cannot load
      // it - and it is what stops this command from generating a usable one.
      // Hand that file over rather than leave the host broken. Only a file
      // nobody but the caller can read: a certificate the operator installed
      // readable (root:root 0644, key elsewhere) works as it is, and giving it
      // to the service account would only let the service rewrite it.
      if (socket_helpers::is_private_to_caller(cert)) {
        std::string error;
        switch (socket_helpers::adopt_file_owner(cert, owner_reference, error)) {
          case socket_helpers::owner_handoff::handed_over:
            kept_note = cert + " already exists, kept and handed to " + socket_helpers::service_account_name(owner_reference) + ".";
            break;
          case socket_helpers::owner_handoff::failed: {
            const std::string hint = socket_helpers::service_repair_hint(cert, owner_reference, false);
            nscapi::protobuf::functions::set_response_bad(*response,
                                                          cert + " already exists, but could not be handed over: " + error + ". Fix it with: " + hint);
            return true;
          }
          case socket_helpers::owner_handoff::not_needed:
            break;
        }
      }
      if (!renew) {
        if (!kept_note.empty()) {
          nscapi::protobuf::functions::set_response_good(*response, kept_note);
          return true;
        }
        if (if_missing) {
          nscapi::protobuf::functions::set_response_good(*response, "Certificate already exists, kept.");
          return true;
        }
        nscapi::protobuf::functions::set_response_bad(*response, "Certificate already exists, wont overwrite");
        return true;
      }
#ifdef USE_SSL
      const std::string prefix = kept_note.empty() ? "" : kept_note + " ";
      // Renewal decides from the certificate itself, and replaces only what it
      // could have written: one file, holding NSClient++'s own self-signed
      // certificate and its key.
      if (!boost::filesystem::exists(cert)) {
        nscapi::protobuf::functions::set_response_bad(*response, "Not renewed: " + cert + " is missing but the key " + key +
                                                                     " is there. Remove the key, or point --certificate-key elsewhere, to generate one.");
        return true;
      }
      if (!key.empty() && key != cert) {
        nscapi::protobuf::functions::set_response_good(*response, prefix + cert + " kept: it has a separate key (" + key +
                                                                      "), so it is not a certificate NSClient++ generated. Replace it from its issuer.");
        return true;
      }
      std::string error;
      const boost::optional<socket_helpers::peer_certificate> details = socket_helpers::certificate_file_details(cert, error);
      if (!details) {
        nscapi::protobuf::functions::set_response_bad(*response, "Not renewed: " + error);
        return true;
      }
      if (!socket_helpers::is_generated_certificate(details.value()) || details.value().is_ca) {
        nscapi::protobuf::functions::set_response_good(
            *response, prefix + cert + " kept: it is not a certificate NSClient++ generated (" + details.value().subject + "). Replace it from its issuer.");
        return true;
      }
      if (!details.value().expiry_days) {
        nscapi::protobuf::functions::set_response_bad(*response, "Not renewed: could not read the expiry date of " + cert);
        return true;
      }
      const long left = details.value().expiry_days.value();
      if (left > renew_within) {
        nscapi::protobuf::functions::set_response_good(*response, prefix + cert + " kept: it expires in " + std::to_string(left) + " days.");
        return true;
      }
#endif
    }

#ifdef USE_SSL
    const bool replaced = boost::filesystem::exists(cert);
    socket_helpers::write_certs(cert, false, days);
    std::string message = cert + (replaced && renew ? " renewed" : " generated") + " (valid for " + std::to_string(days) + " days)";
    // The same handoff as `nscp nrpe install`: run as root (under sudo, or by
    // the Linux packages' install scripts) the key is written readable by root
    // only, while the packaged service runs as `nsclient` and could not load
    // it. Hand it to the owner of the state directory, the service account.
    // On Windows the key names the service's account as it is written, and
    // when not running as root there is nothing to hand over with: the warning
    // below is what is left.
    std::string error;
    switch (socket_helpers::adopt_file_owner(cert, owner_reference, error)) {
      case socket_helpers::owner_handoff::handed_over:
        message += " and handed to " + socket_helpers::service_account_name(owner_reference) + ".";
        break;
      case socket_helpers::owner_handoff::failed: {
        const std::string hint = socket_helpers::service_repair_hint(cert, owner_reference, false);
        nscapi::protobuf::functions::set_response_bad(*response, message + ", but not handed over: " + error + ". Fix it with: " + hint);
        return true;
      }
      case socket_helpers::owner_handoff::not_needed:
        message += ".";
        break;
    }
    const std::string service_warning = socket_helpers::service_access_warning({cert}, owner_reference);
    if (!service_warning.empty()) message += " WARNING: " + service_warning + ".";
    if (!renew) {
      nscapi::protobuf::functions::set_response_good(*response, message);
      return true;
    }
    // The exit code is the result: 2 tells a scheduled renewal that a
    // certificate was written and the service has to restart to serve it.
    // Nothing else this command answers maps to 2 (a failure is 3).
    message += " Restart the service to use it.";
    if (replaced) message += " Clients that verify it (verify mode = peer-cert) need the new certificate.";
    response->set_result(PB::Common::ResultCode::CRITICAL);
    response->set_message(message);
    if (response->command().empty()) response->set_command("make-cert");
#else
    nscapi::protobuf::functions::set_response_bad(*response, "Certificate generation requires OpenSSL (not compiled in)");
#endif
    return true;
  } catch (...) {
    nscapi::program_options::report_command_exception(desc, request.command(), *response);
    return true;
  }
}
