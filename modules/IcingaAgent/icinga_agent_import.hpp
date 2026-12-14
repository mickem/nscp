// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// What `nscp icinga-agent import` reads out of an Icinga 2 agent's own
// configuration, so NSClient++ can take its place as the same endpoint:
// the agent's name from constants.conf and its parent from zones.conf.
//
// Not an Icinga DSL parser: it reads the two files the node wizard writes,
// and anything it cannot make out is left for the command line to say.

#include <stdexcept>
#include <string>
#include <vector>

namespace icinga_agent {

struct icinga_endpoint {
  std::string name;           // empty when the object is named by a constant
  bool is_node_name = false;  // `object Endpoint NodeName`: the agent itself
  std::string host;           // empty: the agent does not connect to it
  std::string port;           // empty: Icinga's default, 5665
};

// The text without `//`, `#` and `/* */` comments. Quoted strings are kept
// as they are, comment characters included.
std::string strip_icinga_comments(const std::string &text);

// `const NodeName = "..."` in constants.conf; empty when it is not set (the
// node wizard leaves it commented out when the name is the host's FQDN).
std::string parse_node_name(const std::string &constants_conf);

// Every `object Endpoint` in zones.conf, in the order written.
std::vector<icinga_endpoint> parse_endpoints(const std::string &zones_conf);

// The endpoints that are not the agent itself. Not necessarily its parents:
// a zones.conf below a satellite lists the master too.
std::vector<icinga_endpoint> parent_endpoints(const std::vector<icinga_endpoint> &endpoints, const std::string &node_name);

struct icinga_zone {
  std::string name;           // empty when the object is named by a constant
  bool is_zone_name = false;  // `object Zone ZoneName`: the agent's own zone
  std::vector<std::string> endpoints;
  bool has_node_name = false;  // `NodeName` among the endpoints
  std::string parent;
};

// Every `object Zone` in zones.conf, in the order written.
std::vector<icinga_zone> parse_zones(const std::string &zones_conf);

// The endpoint names of the agent's parent zone - the zone named as `parent`
// by the agent's own zone - without the agent itself. Empty when zones.conf
// does not say: no zone for the agent, no parent, or a parent zone that is
// not described there.
std::vector<std::string> parent_zone_endpoints(const std::vector<icinga_zone> &zones, const std::string &node_name);

// The import cannot go ahead as asked; the message names the option that
// settles it.
struct import_error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// What the command line said; empty where it said nothing.
struct import_options {
  std::string endpoint_name;
  std::string parent_endpoint;
  std::string parent_host;
  std::string parent_port;
  std::string second_parent_endpoint;
  std::string second_parent_host;
  std::string second_parent_port;
  bool single_parent = false;  // never add a second parent on its own
};

struct parent_plan {
  std::string endpoint;
  std::string host;
  std::string port;  // empty: leave the setting at its default, 5665
};

// Who the agent is and who it reports to: one parent, or the two endpoints
// of an HA parent zone (`second` has an empty endpoint when there is one).
struct import_plan {
  std::string endpoint_name;
  parent_plan parent;
  parent_plan second;
  // What the import decided on its own that the user should know: a second
  // parent it left out, and why.
  std::vector<std::string> notes;
  bool has_second() const { return !second.endpoint.empty(); }
};

// This agent's name: the option, else NodeName in constants.conf, else the
// name of the only key among the certificates (`key_names`, without ".key").
// Throws import_error when none of them says.
std::string resolve_endpoint_name(const import_options &options, const std::string &constants_conf, const std::vector<std::string> &key_names);

// The parents to connect to. Without --parent-endpoint they are the
// endpoints of the agent's parent zone as the Zone objects in zones.conf
// describe it: one, or the two of an HA zone. Without Zone objects to go by
// only a single other Endpoint is taken as the parent; two are not assumed to
// share a zone. --parent-endpoint names the first; the second is then
// --second-parent-endpoint, else the other endpoint of the parent zone when
// the first is one of its two. --single-parent never adds a second.
//
// A named endpoint's host and port are still taken from zones.conf when it is
// there; options win over the file. A second parent the import found on its
// own and cannot connect to (no host: it connected to the Icinga agent) is
// left out with a note. Throws import_error when there is no parent, more
// than two to choose from, or a parent the user named, or the first one,
// without an address to connect to.
import_plan plan_import(const import_options &options, const std::string &endpoint_name, const std::string &zones_conf);

}  // namespace icinga_agent
