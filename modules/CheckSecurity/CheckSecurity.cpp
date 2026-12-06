// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckSecurity.h"

#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_plugin_wrapper.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>

#include "check_activation.hpp"
#include "check_antivirus.hpp"
#include "check_bitlocker.hpp"
#include "check_certificate.hpp"
#include "check_defender.hpp"
#include "check_file_security.hpp"
#include "check_firewall.hpp"
#include "check_firewall_rules.hpp"
#include "check_group_members.hpp"
#include "check_local_accounts.hpp"
#include "check_nla.hpp"
#include "check_secureboot.hpp"
#include "check_users.hpp"

namespace sh = nscapi::settings_helper;

CheckSecurity::CheckSecurity() : file_access_("file", "files", "/settings/security") {}

bool CheckSecurity::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode) {
  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
  settings.set_alias("security", alias);

  // A reload calls this again on the live module and the predefined entries
  // below are appended, so drop them or every reload doubles the list. The
  // mode and the allow list are replaced by their callbacks and stay in force
  // meanwhile, so a check arriving mid-reload is not let through an open gate.
  file_access_.reset();

  // clang-format off
  settings.alias().add_path_to_settings()
    ("files", sh::fun_values_path([this](const auto& key, const auto& value) { file_access_.add_predefined(key, value); }),
      "PREDEFINED PATHS", "Files and folders check_file_security may inspect by name, as <name> = <path>.\n"
      "A name defined here can be used as path=<name> (or file=<name>) in any access mode, and is the only thing accepted "
      "when 'file access' is set to predefined.")
    ;

  settings.alias().add_key_to_settings()
    .add_string("file access", sh::string_fun_key([this](const auto& value) { file_access_.set_mode(value); }, "any"),
        "FILE ACCESS MODE",
        "Which paths a caller may ask check_file_security to inspect: any (the default - any path the caller names), allowed (only paths matching "
        "'allowed files') or predefined (only names defined in the [/settings/security/files] section).\n"
        "The check does not return file contents, but it reports the owner, permissions, size and timestamps of a path and, with max-depth, lists "
        "whole directory trees, so on a host where callers may pass arguments (NRPE with 'allow arguments', or the REST API) this decides how much of "
        "the filesystem the check can describe. A restricted mode covers service= as well: the program a service runs has to be allowed like any "
        "other path. check_certificate is not affected. See the 'Restricting what a check may read' section of the documentation.")
    .add_string("allowed files", sh::string_fun_key([this](const auto& value) { file_access_.set_allow_list(value); }, ""),
        "ALLOWED PATHS",
        "Comma separated list of paths check_file_security may inspect when 'file access' is set to allowed.\n"
        "An entry naming a directory (or a path which does not exist yet) allows it and everything beneath it at any depth; an entry naming an existing "
        "file is that single file; an entry containing * or ? is a wildcard matched against the whole path, where * and ? do not cross a directory "
        "separator and ** does. Paths are resolved (`..` is flattened and symbolic links and junctions are followed) before they are matched, so a link "
        "planted inside an allowed directory does not widen it.")
    ;
  // clang-format on

  settings.register_all();
  settings.notify();

  if (!file_access_.get_config_error().empty()) NSC_LOG_ERROR_STD(file_access_.get_config_error());
  return true;
}

bool CheckSecurity::unloadModule() { return true; }

void CheckSecurity::check_certificate(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_certificate_command::check(request, response);
}

void CheckSecurity::check_firewall(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_firewall_command::check(request, response);
}

void CheckSecurity::check_firewall_rules(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_firewall_rules_command::check(request, response);
}

void CheckSecurity::check_users(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_users_command::check(request, response);
}

void CheckSecurity::check_nla(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_nla_command::check(request, response);
}

void CheckSecurity::check_antivirus(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_antivirus_command::check(request, response);
}

void CheckSecurity::check_bitlocker(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_bitlocker_command::check(request, response);
}

void CheckSecurity::check_secureboot(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_secureboot_command::check(request, response);
}

void CheckSecurity::check_defender(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_defender_command::check(request, response);
}

void CheckSecurity::check_local_accounts(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_local_accounts_command::check(request, response);
}

void CheckSecurity::check_group_members(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_group_members_command::check(request, response);
}

void CheckSecurity::check_activation(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_activation_command::check(request, response);
}

void CheckSecurity::check_file_security(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  check_file_security_command::check(request, response, file_access_);
}
