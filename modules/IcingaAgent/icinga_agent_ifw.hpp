// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// Icinga for Windows plugins (Invoke-IcingaCheck*) answered as NSClient++
// queries.
//
// A service on one of these plugins reaches the agent in one of two shapes,
// depending on what its CheckCommand imports:
//
//   - "PowerShell Base", as the plugins' own Icinga configuration does: the
//     master sends the macros the command line uses, named
//     Icinga<Plugin>_<Type>_<Parameter> (IcingaCheckCPU_Object_Warning), and
//     `ifw_api_command` with the plugin's name;
//   - "ifw-api": it sends `ifw_api_command` and `ifw_api_arguments`, the
//     parameters by name (Warning, Critical) with their values.
//
// Either way the plugin's parameters are recovered by name, and a translation
// per plugin turns them into the query and its arguments. A parameter the
// query has no counterpart for is refused by name rather than dropped, so a
// service never looks checked while part of what it asked for is ignored.

#include <boost/json.hpp>
#include <boost/optional.hpp>
#include <map>
#include <string>
#include <vector>

#include "icinga_agent_translate.hpp"

namespace icinga_agent {

// One parameter of a plugin call: a switch that is set, or one or more values.
struct ifw_parameter {
  bool is_switch = false;
  std::vector<std::string> values;
};

// The parameters by lower-cased name.
typedef std::map<std::string, ifw_parameter> ifw_parameters;

// Whether the command is an Icinga for Windows plugin by its name
// ("Invoke-IcingaCheck...", in any case).
bool is_ifw_plugin(const std::string &command);

// The parameters of a plugin call, from `ifw_api_arguments` when the master
// sent it and from the Icinga<Plugin>_<Type>_<Parameter> macros otherwise.
// Parameters without a value, and switches that are off, are left out.
ifw_parameters read_ifw_parameters(const std::string &command, const boost::json::object &macros);

// The query for a plugin call, or none when there is no translation for that
// plugin. Throws translation_error when the call uses a parameter or a
// threshold that has no counterpart.
boost::optional<translated_command> translate_ifw_plugin(const std::string &command, const boost::json::object &macros);

// The plugins with a translation, lower-cased and sorted.
std::vector<std::string> ifw_translations();

}  // namespace icinga_agent
