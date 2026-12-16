// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "SMTPClient.h"

#include <boost/program_options.hpp>
#include <memory>
#include <net/socket/socket_helpers.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/settings/helper.hpp>

#include "smtp_client.hpp"
#include "smtp_handler.hpp"

/**
 * Default c-tor
 * @return
 */
SMTPClient::SMTPClient()
    : handler_(std::make_shared<smtp_client::smtp_client_handler>()), client_("smtp", handler_, std::make_shared<smtp_handler::options_reader_impl>()) {}

/**
 * Default d-tor
 * @return
 */
SMTPClient::~SMTPClient() {}

bool SMTPClient::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode) {
  std::wstring template_string, sender, recipient;
  try {
    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias("SMTP", alias, "client");
    client_.set_path(settings.alias().get_settings_path("targets"));

    // clang-format off
    settings.alias().add_path_to_settings()
      ("SMTP CLIENT SECTION", "Section for SMTP passive check module.")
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
                    "The host name of the monitored computer: the ${host} of a result that does not name a host of its own "
                    "(a schedule without source, a script's simple_submit), and the EHLO name when the target sets no ehlo-hostname.\n"
                    "Set this to auto (default) to use the windows name of the computer.\n\n"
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

        .add_string("channel", sh::string_key(&channel_, "SMTP"), "CHANNEL", "The channel to listen to.");

    settings.register_all();
    settings.notify();

    // Resolve the trusted CA bundle once, the same way CheckNet and CheckNSCP
    // do. ${ca-path} expands to the distribution's own bundle on unix and to
    // the Windows ROOT store the service exports at boot; it is what a target
    // that does not name its own `ca` verifies against.
    handler_->default_ca = get_core()->expand_path("${ca-path}");

    // Expanded from what notify() just stored, so a settings reload re-reads
    // the setting rather than expanding the previous result again. Handed to
    // the handler directly, not through client_.set_sender(): see
    // smtp_client_handler::hostname for why.
    handler_->set_hostname(socket_helpers::expand_hostname(hostname_));

    client_.finalize(nscapi::settings_proxy::create(get_id(), get_core()));

    nscapi::core_helper core(get_core(), get_id());
    core.register_channel(channel_);
  } catch (const nsclient::nsclient_exception &e) {
    NSC_LOG_ERROR_EXR("load", e);
    return false;
  } catch (std::exception &e) {
    NSC_LOG_ERROR_EXR("NSClient API exception: ", e);
    return false;
  } catch (...) {
    NSC_LOG_ERROR_EX("NSClient API exception: ");
    return false;
  }
  return true;
}

void SMTPClient::add_target(std::string key, std::string arg) {
  try {
    client_.add_target(nscapi::settings_proxy::create(get_id(), get_core()), key, arg);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add target: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add target: " + key);
  }
}

void SMTPClient::add_command(std::string key, std::string arg) {
  try {
    nscapi::core_helper core(get_core(), get_id());
    const std::string k = client_.add_command(key, arg);
    if (!k.empty()) core.register_command(k.c_str(), "SMTP relay for: " + key);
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
bool SMTPClient::unloadModule() {
  client_.clear();
  return true;
}

void SMTPClient::query_fallback(const PB::Commands::QueryRequestMessage &request_message, PB::Commands::QueryResponseMessage &response_message) {
  client_.do_query(request_message, response_message);
}

namespace {
// Whether a command line names the `test` verb: `nscp smtp test`, which
// arrives either as the command or as the first argument of an unnamed one.
// Everything else on the command line is a submission, as it always was.
bool is_test_verb(const PB::Commands::ExecuteRequestMessage::Request &request) {
  if (request.command() == "test") return true;
  return request.command().empty() && request.arguments_size() > 0 && request.arguments(0) == "test";
}
}  // namespace

bool SMTPClient::commandLineExec(const int target_mode, const PB::Commands::ExecuteRequestMessage &request, PB::Commands::ExecuteResponseMessage &response) {
  if (target_mode != NSCAPI::target_module) return false;
  if (request.payload_size() == 1 && is_test_verb(request.payload(0))) {
    send_test(request.payload(0), response.add_payload());
    return true;
  }
  return client_.do_exec(request, response, "_submit");
}

// `nscp smtp test [--target name]`: one sample alert through a configured
// target, by the path a scheduled check's result takes - the target's own
// address, credentials, recipients and templates, and nothing from the
// command line that could stand in for them. It answers the question a new
// setup has: does a mail arrive, and what does it look like.
void SMTPClient::send_test(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  namespace po = boost::program_options;
  response->set_command("test");
  std::string target;
  po::options_description desc("Send a sample alert through a configured target, to see that mail arrives and what it looks like");
  // clang-format off
  desc.add_options()
    ("help", "Show this help.")
    ("target", po::value<std::string>(&target)->default_value("default"), "The target to send through: a section under the targets path.")
    ;
  // clang-format on
  std::vector<std::string> args(request.arguments().begin(), request.arguments().end());
  if (request.command().empty() && !args.empty()) args.erase(args.begin());
  try {
    po::variables_map vm;
    po::store(po::command_line_parser(args).options(desc).run(), vm);
    po::notify(vm);
    if (vm.count("help") != 0) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return;
    }
  } catch (const std::exception &e) {
    nscapi::protobuf::functions::set_response_bad(*response, std::string(e.what()) + "\n" + nscapi::program_options::help(desc));
    return;
  }
  // get_target() answers an unknown name with the default target, which is
  // right for a submission and wrong here: the mail would arrive, from a
  // target other than the one being tested.
  if (!client_.find_target(target)) {
    nscapi::protobuf::functions::set_response_bad(*response, "There is no target called '" + target + "'");
    return;
  }

  PB::Commands::SubmitRequestMessage submit;
  submit.mutable_header()->set_recipient_id(target);
  submit.add_payload()->CopyFrom(smtp_client::sample_result());
  PB::Commands::SubmitResponseMessage result;
  client_.do_submit(submit, result);

  const client::destination_container d = client_.get_target(target);
  const std::string where = d.get_string_data("recipient") + " through " + d.address.host + ":" + d.address.get_port_string("587");
  if (result.payload_size() == 0) {
    nscapi::protobuf::functions::set_response_bad(*response, "The test mail to " + where + " was not sent: the target produced no answer");
    return;
  }
  const auto &outcome = result.payload(0).result();
  if (outcome.code() == PB::Common::Result::STATUS_OK) {
    nscapi::protobuf::functions::set_response_good(*response, "Test mail sent to " + where);
  } else {
    nscapi::protobuf::functions::set_response_bad(*response, "The test mail to " + where + " was not sent: " + outcome.message());
  }
}

void SMTPClient::handleNotification(const std::string &, const PB::Commands::SubmitRequestMessage &request_message,
                                    PB::Commands::SubmitResponseMessage *response_message) {
  client_.do_submit(request_message, *response_message);
}
