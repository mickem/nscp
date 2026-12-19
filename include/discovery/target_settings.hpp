// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>
#include <vector>

// The settings each monitoring system needs on this agent, as one function
// per system: what to answer in, the keys to write out.
//
// Two things write them - the install commands the client modules have had
// for years (`nscp nrpe install`, `nscp nsca install`, `nscp mk install`,
// `nscp op5 install`) and the setup wizard's target step (`nscp setup`,
// discovery/setup.hpp) - and both call these, so the two cannot drift apart.
// Each function writes exactly what its install command wrote before it was
// moved here; the questions, the validation and the sentences a command
// prints stay with the command.
//
// Header only and standard library only, like check_mk_install.hpp: a module
// includes it without linking anything, and it is unit tested without a core
// (libs/discovery/setup_test.cpp).
namespace target_settings {

struct setting {
  std::string path;
  std::string key;
  std::string value;
  // A key, password or token: never echoed in a diff or in JSON.
  bool secret = false;
};
typedef std::vector<setting> settings;

namespace detail {
inline void put(settings &out, const std::string &path, const std::string &key, const std::string &value, const bool secret = false) {
  setting s;
  s.path = path;
  s.key = key;
  s.value = value;
  s.secret = secret;
  out.push_back(s);
}
}  // namespace detail

static const char *const modules_path = "/modules";

// --- NRPE (NRPEServer) ------------------------------------------------------

static const char *const nrpe_server_path = "/settings/NRPE/server";
// The two cipher presets: legacy check_nrpe (anonymous DH, no certificates)
// and the module's own secure default.
static const char *const nrpe_insecure_ciphers = "ALL:!MD5:@STRENGTH:@SECLEVEL=0";
static const char *const nrpe_secure_ciphers = "ALL:!aNULL:!ADH:!LOW:!EXP:!MD5:@STRENGTH";

struct nrpe_server {
  std::string allowed_hosts = "127.0.0.1";
  std::string port = "5666";
  // Legacy NRPE: anonymous ciphers, nothing verified.
  bool insecure = false;
  // none, peer or peer-cert. Not used when insecure.
  std::string verify = "peer-cert";
  std::string ca;
  std::string certificate = "${certificate-path}/certificate.pem";
  std::string certificate_key;
  // false: no arguments. safe (or true): arguments without shell
  // metacharacters. all (or unsafe): any argument.
  std::string arguments = "false";
  std::string payload_length = "1024";
};

inline settings nrpe_server_settings(const nrpe_server &o) {
  settings s;
  const std::string path = nrpe_server_path;
  detail::put(s, "/settings/default", "allowed hosts", o.allowed_hosts);
  detail::put(s, modules_path, "NRPEServer", "enabled");
  detail::put(s, path, "port", o.port);
  // `use ssl`, not `ssl`: the server registers the former, so writing `ssl`
  // left a key nothing reads - and a listener an operator had set to
  // `use ssl = false` stayed plaintext while the command said otherwise.
  detail::put(s, path, "use ssl", "true");
  if (o.insecure) {
    detail::put(s, path, "insecure", "true");
    detail::put(s, path, "allowed ciphers", nrpe_insecure_ciphers);
    detail::put(s, path, "ssl options", "");
    detail::put(s, path, "verify mode", "");
    detail::put(s, path, "ca", "");
    detail::put(s, path, "certificate", "");
    detail::put(s, path, "certificate key", "");
  } else {
    detail::put(s, path, "insecure", "false");
    // Same string as the module's own secure default. !aNULL covers both
    // families of anonymous suites (ADH is the finite-field half, AECDH the
    // elliptic-curve one); !ADH stays for readers who look for it.
    detail::put(s, path, "allowed ciphers", nrpe_secure_ciphers);
    detail::put(s, path, "ssl options", "no-sslv2,no-sslv3");
    detail::put(s, path, "verify mode", o.verify);
    detail::put(s, path, "ca", o.ca);
    detail::put(s, path, "certificate", o.certificate);
    detail::put(s, path, "certificate key", o.certificate_key);
  }
  if (o.arguments == "all" || o.arguments == "unsafe") {
    detail::put(s, path, "allow arguments", "true");
    detail::put(s, path, "allow nasty characters", "true");
  } else if (o.arguments == "safe" || o.arguments == "true") {
    detail::put(s, path, "allow arguments", "true");
    detail::put(s, path, "allow nasty characters", "false");
  } else {
    detail::put(s, path, "allow arguments", "false");
    detail::put(s, path, "allow nasty characters", "false");
  }
  detail::put(s, path, "payload length", o.payload_length);
  return s;
}

// --- NSCA, submitting (NSCAClient) ------------------------------------------

static const char *const nsca_target_path = "/settings/NSCA/client/targets/default";
static const char *const nsca_client_path = "/settings/NSCA/client";

struct nsca_client {
  std::string address;
  // Empty leaves the port alone (5667 unless the daemon's was changed).
  std::string port;
  std::string password;
  std::string encryption = "aes256";
  // Empty leaves the host name alone (`auto`, the computer name).
  std::string hostname;
};

inline settings nsca_client_settings(const nsca_client &o) {
  settings s;
  detail::put(s, modules_path, "NSCAClient", "enabled");
  detail::put(s, nsca_target_path, "address", o.address);
  if (!o.port.empty()) detail::put(s, nsca_target_path, "port", o.port);
  detail::put(s, nsca_target_path, "encryption", o.encryption);
  detail::put(s, nsca_target_path, "password", o.password, true);
  if (!o.hostname.empty()) detail::put(s, nsca_client_path, "hostname", o.hostname);
  return s;
}

// --- NRDP (NRDPClient) ------------------------------------------------------

static const char *const nrdp_target_path = "/settings/NRDP/client/targets/default";
static const char *const nrdp_client_path = "/settings/NRDP/client";

struct nrdp_client {
  // The NRDP url, e.g. https://monitor.example.com/nrdp/.
  std::string address;
  std::string token;
  std::string hostname;
};

inline settings nrdp_client_settings(const nrdp_client &o) {
  settings s;
  detail::put(s, modules_path, "NRDPClient", "enabled");
  detail::put(s, nrdp_target_path, "address", o.address);
  detail::put(s, nrdp_target_path, "token", o.token, true);
  if (!o.hostname.empty()) detail::put(s, nrdp_client_path, "hostname", o.hostname);
  return s;
}

// --- Checkmk (CheckMKServer) ------------------------------------------------

static const char *const checkmk_server_path = "/settings/check_mk/server";
// The modules the default agent dump needs: the listener itself, CheckSystem
// for the check_mk header, mem, ps, services and uptime, and CheckDisk for df.
static const char *const checkmk_modules[] = {"CheckMKServer", "CheckSystem", "CheckDisk"};

struct checkmk_server {
  std::string allowed_hosts;
  std::string port = "6556";
};

inline settings checkmk_server_settings(const checkmk_server &o) {
  settings s;
  for (const char *module : checkmk_modules) detail::put(s, modules_path, module, "enabled");
  detail::put(s, checkmk_server_path, "port", o.port);
  detail::put(s, checkmk_server_path, "allowed hosts", o.allowed_hosts);
  return s;
}

// --- Op5 Monitor (Op5Client) ------------------------------------------------

static const char *const op5_path = "/settings/op5";
static const char *const op5_checks_path = "/settings/op5/checks";

struct op5_client {
  std::string server;
  std::string user;
  std::string password;
  std::string interval;
  // Left alone when empty.
  std::string hostgroups;
  std::string contactgroups;
};

inline settings op5_client_settings(const op5_client &o) {
  settings s;
  detail::put(s, op5_path, "server", o.server);
  detail::put(s, op5_path, "user", o.user);
  detail::put(s, op5_path, "password", o.password, true);
  detail::put(s, op5_path, "interval", o.interval);
  if (!o.hostgroups.empty()) detail::put(s, op5_path, "hostgroups", o.hostgroups);
  if (!o.contactgroups.empty()) detail::put(s, op5_path, "contactgroups", o.contactgroups);
  return s;
}

// --- Icinga 2, as an agent (IcingaAgent) ------------------------------------

static const char *const icinga_agent_path = "/settings/Icinga/agent";
static const char *const icinga_agent_commands_path = "/settings/Icinga/agent/commands";

struct icinga_agent {
  std::string parent_host;
  std::string parent_port = "5665";
  // The parent's endpoint name, which is the common name of its certificate.
  std::string parent_endpoint;
  // Empty leaves it alone (the lower-cased host name).
  std::string endpoint_name;
  // The ticket the parent issued for this endpoint, when it signs by ticket.
  std::string ticket;
};

inline settings icinga_agent_settings(const icinga_agent &o) {
  settings s;
  detail::put(s, modules_path, "IcingaAgent", "enabled");
  detail::put(s, icinga_agent_path, "parent host", o.parent_host);
  detail::put(s, icinga_agent_path, "parent port", o.parent_port);
  detail::put(s, icinga_agent_path, "parent endpoint", o.parent_endpoint);
  if (!o.endpoint_name.empty()) detail::put(s, icinga_agent_path, "endpoint name", o.endpoint_name);
  if (!o.ticket.empty()) detail::put(s, icinga_agent_path, "ticket", o.ticket, true);
  return s;
}

// --- Icinga 2, passive (IcingaClient) ---------------------------------------

static const char *const icinga_target_path = "/settings/icinga/client/targets/default";
static const char *const icinga_client_path = "/settings/icinga/client";

struct icinga_client {
  // The Icinga 2 REST API: a host name, host:port or url (https and 5665
  // where left out).
  std::string address;
  std::string username;
  std::string password;
  std::string hostname;
};

inline settings icinga_client_settings(const icinga_client &o) {
  settings s;
  detail::put(s, modules_path, "IcingaClient", "enabled");
  detail::put(s, icinga_target_path, "address", o.address);
  detail::put(s, icinga_target_path, "username", o.username);
  detail::put(s, icinga_target_path, "password", o.password, true);
  // The host and its services are created in Icinga 2 when they are missing,
  // which is what makes this target need no definitions on the server.
  detail::put(s, icinga_target_path, "ensure objects", "true");
  if (!o.hostname.empty()) detail::put(s, icinga_client_path, "hostname", o.hostname);
  return s;
}

// --- Prometheus (WEBServer) -------------------------------------------------

static const char *const web_server_path = "/settings/WEB/server";
// The built-in role that may read /api/v2/metrics and /api/v2/openmetrics and
// nothing else.
static const char *const web_metrics_role = "metrics";

struct prometheus_scrape {
  std::string user = "prometheus";
  // As it is stored: hashed by the caller (nscp/password_hash.hpp).
  std::string password_hash;
  // Empty leaves the web server's allowed hosts alone.
  std::string allowed_hosts;
};

inline settings prometheus_scrape_settings(const prometheus_scrape &o) {
  settings s;
  const std::string user_path = std::string(web_server_path) + "/users/" + o.user;
  detail::put(s, modules_path, "WEBServer", "enabled");
  if (!o.allowed_hosts.empty()) detail::put(s, web_server_path, "allowed hosts", o.allowed_hosts);
  detail::put(s, user_path, "password", o.password_hash, true);
  detail::put(s, user_path, "role", web_metrics_role);
  return s;
}

// --- Graphite (GraphiteClient) ----------------------------------------------

static const char *const graphite_target_path = "/settings/graphite/client/targets/default";
static const char *const graphite_client_path = "/settings/graphite/client";

struct graphite_client {
  // host or host:port (2003 where left out).
  std::string address;
  std::string hostname;
};

inline settings graphite_client_settings(const graphite_client &o) {
  settings s;
  detail::put(s, modules_path, "GraphiteClient", "enabled");
  detail::put(s, graphite_target_path, "address", o.address);
  if (!o.hostname.empty()) detail::put(s, graphite_client_path, "hostname", o.hostname);
  return s;
}

}  // namespace target_settings
