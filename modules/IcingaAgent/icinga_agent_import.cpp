// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "icinga_agent_import.hpp"

#include <algorithm>
#include <regex>
#include <utility>

namespace icinga_agent {

std::string strip_icinga_comments(const std::string &text) {
  std::string out;
  out.reserve(text.size());
  std::size_t i = 0;
  while (i < text.size()) {
    const char c = text[i];
    if (c == '"') {
      // A string, to its closing quote; a backslash escapes the next character.
      out += c;
      ++i;
      while (i < text.size()) {
        out += text[i];
        if (text[i] == '\\' && i + 1 < text.size()) {
          out += text[++i];
        } else if (text[i] == '"') {
          break;
        }
        ++i;
      }
      ++i;
    } else if (c == '#' || (c == '/' && i + 1 < text.size() && text[i + 1] == '/')) {
      while (i < text.size() && text[i] != '\n') ++i;
    } else if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
      const std::size_t end = text.find("*/", i + 2);
      i = end == std::string::npos ? text.size() : end + 2;
      out += ' ';
    } else {
      out += c;
      ++i;
    }
  }
  return out;
}

std::string parse_node_name(const std::string &constants_conf) {
  static const std::regex pattern("const\\s+NodeName\\s*=\\s*\"([^\"]*)\"");
  const std::string text = strip_icinga_comments(constants_conf);
  std::smatch match;
  return std::regex_search(text, match, pattern) ? match[1].str() : std::string();
}

std::vector<icinga_endpoint> parse_endpoints(const std::string &zones_conf) {
  // An Endpoint's body holds attributes only, so it ends at the first brace.
  static const std::regex object("object\\s+Endpoint\\s+(?:\"([^\"]*)\"|([A-Za-z_][A-Za-z0-9_]*))\\s*\\{([^}]*)\\}");
  static const std::regex host("(?:^|[\\s;{])host\\s*=\\s*\"([^\"]*)\"");
  static const std::regex port("(?:^|[\\s;{])port\\s*=\\s*\"?([0-9]+)\"?");
  const std::string text = strip_icinga_comments(zones_conf);
  std::vector<icinga_endpoint> endpoints;
  for (std::sregex_iterator it(text.begin(), text.end(), object), end; it != end; ++it) {
    icinga_endpoint endpoint;
    endpoint.name = (*it)[1].str();
    endpoint.is_node_name = (*it)[2].str() == "NodeName";
    const std::string body = (*it)[3].str();
    std::smatch match;
    if (std::regex_search(body, match, host)) endpoint.host = match[1].str();
    if (std::regex_search(body, match, port)) endpoint.port = match[1].str();
    endpoints.push_back(endpoint);
  }
  return endpoints;
}

std::vector<icinga_endpoint> parent_endpoints(const std::vector<icinga_endpoint> &endpoints, const std::string &node_name) {
  std::vector<icinga_endpoint> parents;
  for (const icinga_endpoint &endpoint : endpoints) {
    if (endpoint.is_node_name || endpoint.name.empty() || endpoint.name == node_name) continue;
    parents.push_back(endpoint);
  }
  return parents;
}

std::vector<icinga_zone> parse_zones(const std::string &zones_conf) {
  // Like an Endpoint, a Zone's body holds no braces: `endpoints` is a list.
  static const std::regex object("object\\s+Zone\\s+(?:\"([^\"]*)\"|([A-Za-z_][A-Za-z0-9_]*))\\s*\\{([^}]*)\\}");
  static const std::regex endpoints("(?:^|[\\s;{])endpoints\\s*=\\s*\\[([^\\]]*)\\]");
  static const std::regex item("\"([^\"]*)\"|([A-Za-z_][A-Za-z0-9_]*)");
  static const std::regex parent("(?:^|[\\s;{])parent\\s*=\\s*\"([^\"]*)\"");
  const std::string text = strip_icinga_comments(zones_conf);
  std::vector<icinga_zone> zones;
  for (std::sregex_iterator it(text.begin(), text.end(), object), end; it != end; ++it) {
    icinga_zone zone;
    zone.name = (*it)[1].str();
    zone.is_zone_name = (*it)[2].str() == "ZoneName";
    const std::string body = (*it)[3].str();
    std::smatch match;
    if (std::regex_search(body, match, endpoints)) {
      const std::string list = match[1].str();
      for (std::sregex_iterator e(list.begin(), list.end(), item), e_end; e != e_end; ++e) {
        if ((*e)[1].matched) {
          zone.endpoints.push_back((*e)[1].str());
        } else if ((*e)[2].str() == "NodeName") {
          zone.has_node_name = true;
        }
      }
    }
    if (std::regex_search(body, match, parent)) zone.parent = match[1].str();
    zones.push_back(zone);
  }
  return zones;
}

std::vector<std::string> parent_zone_endpoints(const std::vector<icinga_zone> &zones, const std::string &node_name) {
  std::string parent;
  for (const icinga_zone &zone : zones) {
    const bool own = zone.is_zone_name || zone.has_node_name || (!node_name.empty() && zone.name == node_name) ||
                     (!node_name.empty() && std::find(zone.endpoints.begin(), zone.endpoints.end(), node_name) != zone.endpoints.end());
    if (own && !zone.parent.empty()) {
      parent = zone.parent;
      break;
    }
  }
  std::vector<std::string> names;
  if (parent.empty()) return names;
  for (const icinga_zone &zone : zones) {
    if (zone.name != parent) continue;
    for (const std::string &name : zone.endpoints) {
      if (name != node_name) names.push_back(name);
    }
  }
  return names;
}

std::string resolve_endpoint_name(const import_options &options, const std::string &constants_conf, const std::vector<std::string> &key_names) {
  if (!options.endpoint_name.empty()) return options.endpoint_name;
  const std::string node_name = parse_node_name(constants_conf);
  if (!node_name.empty()) return node_name;
  if (key_names.size() == 1 && !key_names.front().empty()) return key_names.front();
  throw import_error(
      "Cannot tell this agent's name: no NodeName in constants.conf and not exactly one .key among the certificates. "
      "Give --endpoint-name (and --from, if the Icinga 2 agent is installed elsewhere).");
}

namespace {

std::string names_of(const std::vector<icinga_endpoint> &endpoints) {
  std::string names;
  for (const icinga_endpoint &endpoint : endpoints) names += (names.empty() ? "" : ", ") + endpoint.name;
  return names;
}

// `name` as zones.conf describes it, or just the name when it is not there.
icinga_endpoint find_endpoint(const std::vector<icinga_endpoint> &parents, const std::string &name) {
  for (const icinga_endpoint &candidate : parents) {
    if (candidate.name == name) return candidate;
  }
  icinga_endpoint endpoint;
  endpoint.name = name;
  return endpoint;
}

parent_plan to_plan(icinga_endpoint endpoint, const std::string &host, const std::string &port, const std::string &host_option) {
  if (!host.empty()) endpoint.host = host;
  if (!port.empty()) endpoint.port = port;
  if (endpoint.host.empty()) {
    throw import_error("The Endpoint '" + endpoint.name +
                       "' has no host in zones.conf: the parent connected to the Icinga agent. NSClient++ connects out, so give " + host_option +
                       ", and make sure this host can reach it on port 5665.");
  }
  parent_plan plan;
  plan.endpoint = endpoint.name;
  plan.host = endpoint.host;
  plan.port = endpoint.port;
  return plan;
}

}  // namespace

import_plan plan_import(const import_options &options, const std::string &endpoint_name, const std::string &zones_conf) {
  const std::vector<icinga_endpoint> parents = parent_endpoints(parse_endpoints(zones_conf), endpoint_name);
  const std::vector<std::string> zone = parent_zone_endpoints(parse_zones(zones_conf), endpoint_name);
  if (options.single_parent && (!options.second_parent_endpoint.empty() || !options.second_parent_host.empty() || !options.second_parent_port.empty())) {
    throw import_error("--single-parent and the --second-parent options contradict each other: give one or the other.");
  }
  icinga_endpoint first, second;
  // Whether the user named the second parent, or the import found it.
  const bool second_named = !options.second_parent_endpoint.empty();
  if (!options.parent_endpoint.empty()) {
    first = find_endpoint(parents, options.parent_endpoint);
    if (second_named) {
      second = find_endpoint(parents, options.second_parent_endpoint);
    } else if (!options.single_parent && zone.size() == 2 && (zone[0] == first.name || zone[1] == first.name)) {
      // The other endpoint of the parent zone.
      second = find_endpoint(parents, zone[0] == first.name ? zone[1] : zone[0]);
    }
  } else if (second_named) {
    throw import_error("--second-parent-endpoint needs --parent-endpoint: name both parents.");
  } else if (!zone.empty()) {
    if (zone.size() > 2) {
      throw import_error("The Icinga agent's parent zone has " + std::to_string(zone.size()) +
                         " endpoints. An Icinga zone has at most two, and NSClient++ connects to one or two: choose them with --parent-endpoint "
                         "and --second-parent-endpoint.");
    }
    first = find_endpoint(parents, zone[0]);
    if (zone.size() == 2) {
      second = find_endpoint(parents, zone[1]);
      // The one NSClient++ can reach goes first: a parent zone where one
      // endpoint connected to the agent still gives the agent the other.
      if (options.parent_host.empty() && first.host.empty() && !second.host.empty()) std::swap(first, second);
      if (options.single_parent) second = icinga_endpoint();
    }
  } else if (parents.empty()) {
    throw import_error("No parent Endpoint in zones.conf. Give --parent-endpoint and --parent-host.");
  } else if (parents.size() == 1) {
    first = parents[0];
  } else {
    // Without the zones nothing says these share one: below a satellite,
    // zones.conf lists the satellite and the master.
    throw import_error("zones.conf has " + std::to_string(parents.size()) + " other Endpoints (" + names_of(parents) +
                       ") and no Zone objects that say which are this agent's parents. Choose the parent with --parent-endpoint, and in an "
                       "HA zone the other endpoint with --second-parent-endpoint.");
  }
  if (!second.name.empty() && (second.name == first.name || second.name == endpoint_name)) {
    throw import_error("--second-parent-endpoint '" + second.name + "' is not a second parent: give the other endpoint of the parent zone.");
  }
  import_plan plan;
  plan.endpoint_name = endpoint_name;
  plan.parent = to_plan(first, options.parent_host, options.parent_port, "--parent-host");
  if (!second.name.empty() && !second_named && options.second_parent_host.empty() && second.host.empty()) {
    // Found, not asked for, and nothing to connect to: one parent rather
    // than no import.
    plan.notes.push_back("The parent zone's other endpoint '" + second.name + "' has no host in zones.conf: it connected to the Icinga agent, and " +
                         "NSClient++ only connects out. Connecting to '" + first.name + "' only, so checks '" + second.name +
                         "' schedules fail there as not connected. Give --second-parent-host to connect to both.");
    second = icinga_endpoint();
  }
  if (second.name.empty() && (!options.second_parent_host.empty() || !options.second_parent_port.empty())) {
    throw import_error("--second-parent-host and --second-parent-port need a second parent: give --second-parent-endpoint.");
  }
  if (!second.name.empty()) plan.second = to_plan(second, options.second_parent_host, options.second_parent_port, "--second-parent-host");
  return plan;
}

}  // namespace icinga_agent
