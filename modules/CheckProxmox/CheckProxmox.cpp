// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckProxmox.h"

#include <boost/algorithm/string/trim.hpp>
#include <boost/asio/ip/host_name.hpp>
#include <memory>
#include <mutex>
#include <net/http/client.hpp>
#include <net/socket/socket_helpers.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>

#include "check_proxmox.hpp"
#include "check_proxmox_nodes.hpp"
#include "check_proxmox_storage.hpp"
#include "check_proxmox_vms.hpp"
#include "pve_discovery.hpp"
#include "pve_facts.hpp"

namespace sh = nscapi::settings_helper;

// The real transport: HTTPS to whichever endpoint the failover client asks
// for, with the API token. Everything about where the request goes and what
// it carries comes from the resolved target, never from the check request.
//
// One client serves every request of a check invocation: the TLS context
// (the CA bundle) is built once, and each request - to the same node or, on
// failover, to the next - reconnects through it.
pve_checks::fetcher CheckProxmox::make_api_fetcher(const pve_checks::target &target) {
  if (socket_helpers::client_verify_mode_disables_verification(target.verify_mode) && first_warning_for(target.addresses())) {
    NSC_LOG_WARNING("CheckProxmox: `verify mode = " + target.verify_mode + "` under [/settings/proxmox] sends the API token '" + target.token_id + "' to " +
                    target.addresses() +
                    " without verifying the server certificate: anyone on the path can collect it. Point `ca` at the cluster CA "
                    "(/etc/pve/pve-root-ca.pem) instead. This is logged once per endpoint list while the service runs.");
  }
  http::http_client_options options("https", target.tls_version, target.verify_mode, target.ca);
  // resolve_target and the checks refuse a non-positive timeout: 0 here
  // would mean no deadline at all.
  options.timeout_seconds_ = static_cast<unsigned int>(target.timeout);
  options.max_response_bytes_ = target.max_response_bytes;
  std::shared_ptr<http::simple_client> client;
  try {
    client = std::make_shared<http::simple_client>(options);
  } catch (const socket_helpers::socket_exception &e) {
    // what() is the caller-safe half; the OpenSSL reason is only in the
    // detail, so it has to be logged here or it is lost.
    if (e.has_detail()) NSC_LOG_ERROR_STD(e.detail());
    throw;
  }
  const std::string authorization = target.authorization();
  return [client, authorization](const pve_checks::endpoint &where, const std::string &api_path) -> std::string {
    http::request rq("GET", where.host_header(), where.request_path(api_path));
    rq.add_header("Accept", "application/json");
    rq.add_header("User-Agent", "NSClient++ CheckProxmox");
    rq.add_header("Authorization", authorization);
    // fetch(), not execute(): execute() throws on any non-2xx, folding a 403
    // into the same failure as an unreachable node. fetch() hands back the
    // status so the check can say what to fix.
    http::response resp;
    try {
      resp = client->fetch(where.host, where.port, rq);
    } catch (const socket_helpers::socket_exception &e) {
      if (e.has_detail()) NSC_LOG_ERROR_STD(e.detail());
      throw;
    }
    if (!resp.is_2xx()) {
      // pveproxy writes the reason into the status line; it comes with its
      // leading space and trailing carriage return.
      std::string reason = resp.status_message_;
      boost::algorithm::trim(reason);
      throw pve_checks::pve_http_error(resp.status_code_, reason, resp.payload_);
    }
    return resp.payload_;
  };
}

// Bounded: a settings reload can point the module at new endpoints, and a
// warning repeated after a wrap beats a set that only grows.
bool CheckProxmox::first_warning_for(const std::string &key) {
  static constexpr std::size_t kMaxRemembered = 64;
  std::lock_guard<std::mutex> guard(warned_mutex_);
  if (warned_targets_.size() >= kMaxRemembered) warned_targets_.clear();
  return warned_targets_.insert(key).second;
}

bool CheckProxmox::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode) {
  try {
    sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
    settings.set_alias(alias, "proxmox");

    // Bound to a fresh struct rather than the live one: checks read the
    // current snapshot on their own threads while this runs, and it is
    // swapped in whole once notify() has filled it.
    pve_checks::settings fresh;
    // clang-format off
    settings.alias().add_key_to_settings()
      .add_string("url", sh::string_key(&fresh.url, "https://localhost:8006"),
        "API URL", "The Proxmox VE API, e.g. https://pve1.example.com:8006. Give several, comma separated, and they are tried in order until one answers: every node of a cluster serves the whole cluster's API, so an agent watching a cluster from outside does not go blind when one node is down. https only (port 8006 unless given). Which server the agent talks to is an operator decision: a check request cannot choose another one.")
      .add_string("token id", sh::string_key(&fresh.token_id, ""),
        "API TOKEN ID", "The API token to authenticate with, as user@realm!tokenid (e.g. nscp@pve!monitoring) - what `pveum user token add` prints as full-tokenid. Read-only access is enough: the PVEAuditor role on /.")
      .add_password("token secret", sh::string_key(&fresh.token_secret, ""),
        "API TOKEN SECRET", "The secret of the API token (the UUID `pveum user token add` prints once). Prefer `token file` to keep it out of the configuration.")
      .add_string("token file", sh::path_key(&fresh.token_file, ""),
        "API TOKEN SECRET FILE", "Path to a file holding only the token secret, read at check time so a rotated secret works without a reload. Takes precedence over `token secret`.")
      .add_string("node", sh::string_key(&fresh.node, ""),
        "NODE", "Which nodes' guests the checks look at. Empty: this host when it is one of the cluster's nodes (an agent on a PVE node watches its own guests), otherwise every node. * for every node, or a comma separated list of node names.")
      .add_string("ca", sh::path_key(&fresh.ca, "${ca-path}"),
        "CERTIFICATE AUTHORITY", "CA bundle (a PEM file or a hashed directory) used to verify the API certificate. Defaults to the trusted system store, which does not know a cluster's own CA: point it at /etc/pve/pve-root-ca.pem (copied from any node) unless the nodes carry a publicly trusted (ACME) certificate.")
      .add_string("verify mode", sh::string_key(&fresh.verify_mode, "peer"),
        "TLS PEER VERIFY MODE", "Comma separated list of options: none, peer (or certificate), peer-cert, fail-if-no-cert (or fail-if-no-peer-cert, client-certificate). The default verifies the certificate chain and the host name; none disables verification and sends the API token to an unverified peer.")
      .add_string("tls version", sh::string_key(&fresh.tls_version, "tlsv1.2+"),
        "TLS VERSION", "Minimum TLS protocol version accepted: tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+ (the default: TLS 1.2 and 1.3), tlsv1.3.", true)
      .add_int("timeout", sh::int_key(&fresh.timeout, 10),
        "TIMEOUT", "Timeout in seconds for each network step of an API request: the connect, the TLS handshake and each read. A node that is down costs up to this much before the next url is tried. Must be positive: the checks refuse 0 or less rather than wait forever.", true)
      .add_int("max response size", sh::int_key(&fresh.max_response_mb, 16),
        "MAX RESPONSE SIZE", "Largest API response the agent will buffer, in megabytes; 0 removes the cap.", true)
      ;
    // clang-format on

    bool facts_cluster = false;
    bool facts_vms = false;
    bool facts_containers = false;
    // clang-format off
    settings.alias().add_key_to_settings("facts")
      .add_bool(pve_facts::id_cluster, sh::bool_key(&facts_cluster, false),
        "PROXMOX VE FACTS",
        "Collect the cluster record of the `proxmox` fact set: the Proxmox VE version and release, whether the node is clustered, the cluster "
        "name and the nodes in scope (the `node` setting). Not quorum or which nodes are online: that is monitoring, and it lives in "
        "check_proxmox. One GET /version and one GET /cluster/status per facts round, to the configured urls with the configured token. "
        "Nothing is collected while this is off.")
      .add_bool(pve_facts::id_vms, sh::bool_key(&facts_vms, false),
        "PROXMOX VE VM FACTS",
        "Collect the `proxmox.vms` fact set: one record per QEMU virtual machine on the nodes in scope (the `node` setting), templates included "
        "- its name (the record id, the same value check_proxmox_vms calls `vm`; the VMID is appended when several guests share a name), "
        "VMID, node, vCPUs, memory and disk size, tags, pool, and whether it is a template or HA-managed. Not its state, uptime, load, lock "
        "or HA state: that is monitoring, and it lives in check_proxmox_vms. One GET /cluster/resources?type=vm per facts round (shared with "
        "`proxmox.containers`), plus GET /cluster/status unless `node` is *. The inventory is sent to the fleet server when one is "
        "configured. Nothing is collected while this is off.")
      .add_bool(pve_facts::id_containers, sh::bool_key(&facts_containers, false),
        "PROXMOX VE CONTAINER FACTS",
        "Collect the `proxmox.containers` fact set: one record per LXC container on the nodes in scope, with the same fields and record id "
        "as `proxmox.vms`. Nothing is collected while this is off.")
      ;
    // clang-format on

    settings.register_all();
    settings.notify();
    try {
      fresh.local_hostname = boost::asio::ip::host_name();
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("Failed to read the host name (the `node` setting falls back to every node): ", e);
    }
    defaults_.set(fresh);
    // Which parts of the set fetchFacts builds is configuration, so it is
    // re-read on every load, a reload included: the core drops a set a
    // producer stops returning, and that is what turning it off means.
    facts_cluster_.store(facts_cluster);
    facts_vms_.store(facts_vms);
    facts_containers_.store(facts_containers);
    std::atomic_store(&failover_, std::make_shared<pve_checks::failover_memory>());
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("loading: ", e);
    return false;
  } catch (...) {
    NSC_LOG_ERROR_EX("loading: ");
    return false;
  }
  return true;
}

bool CheckProxmox::unloadModule() { return true; }

void CheckProxmox::fetchFacts(const nscapi::facts::request &request, nscapi::facts::response &response) {
  pve_facts::selection what;
  what.cluster = facts_cluster_.load();
  what.vms = facts_vms_.load();
  what.containers = facts_containers_.load();
  if (!what.any()) return;

  // The startup round runs on the boot thread, and every producer after this
  // one in the round waits for it. An API that is down holds the service
  // start for a timeout per configured url - so, as CheckDocker and
  // CheckHyperV do, the set is claimed at startup and collected on the first
  // scheduled, reload or manual round, which run on their own threads.
  if (request.reason() == "startup") {
    response.error(pve_facts::set_proxmox,
                   "Not collected during startup: the Proxmox VE API is read on the first scheduled round, or now with a manual refresh");
    return;
  }

  // The urls and the token are the configured ones - a facts round has no
  // request to take them from - and every message is redacted the way the
  // checks' are. Fetched whole before anything is published: on any failure
  // the error is named against the set and the core keeps what it holds.
  const std::shared_ptr<const pve_checks::settings> defaults = defaults_.get();
  pve_checks::target target;
  std::string error;
  if (!pve_checks::resolve_target(*defaults, target, error)) return response.error(pve_facts::set_proxmox, error);
  try {
    pve_checks::api_client client(target, make_api_fetcher(target), failover());
    pve_facts::snapshot snap;
    if (!pve_facts::gather(what, client, *defaults, snap, error)) return response.error(pve_facts::set_proxmox, error);
    pve_facts::publish(what, snap, std::time(nullptr), response);
  } catch (const std::exception &e) {
    // make_api_fetcher loads the CA bundle up front and throws on a missing
    // `ca` file, before any request carries the token.
    response.error(pve_facts::set_proxmox, pve_checks::redact(target, "Failed to set up the connection to the Proxmox VE API (" + target.addresses() +
                                                                          "): " + utf8::utf8_from_native(e.what())));
  }
}

void CheckProxmox::fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response) {
  const bool vms = request.probe() == pve_discovery::probe_vms;
  if (!vms && request.probe() != pve_discovery::probe_storages) return;
  // The configured urls, token and scope only: a probe takes no arguments,
  // so it reads what the checks reach, and a failure is the checks' own
  // (redacted) wording.
  const std::shared_ptr<const pve_checks::settings> defaults = defaults_.get();
  pve_checks::target target;
  std::string error;
  if (!pve_checks::resolve_target(*defaults, target, error)) return response.failed(error);
  try {
    pve_checks::api_client client(target, make_api_fetcher(target), failover());
    const bool ok =
        vms ? pve_discovery::describe_guests(client, *defaults, response, error) : pve_discovery::describe_storages(client, *defaults, response, error);
    if (!ok) response.failed(error);
  } catch (const std::exception &e) {
    response.failed(
        pve_checks::redact(target, "Failed to set up the connection to the Proxmox VE API (" + target.addresses() + "): " + utf8::utf8_from_native(e.what())));
  }
}

void CheckProxmox::check_proxmox(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  const std::shared_ptr<const pve_checks::settings> defaults = defaults_.get();
  pve_checks::check_proxmox(*defaults, request, response, api_fetcher_factory(), failover());
}

void CheckProxmox::check_proxmox_vms(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  const std::shared_ptr<const pve_checks::settings> defaults = defaults_.get();
  pve_checks::check_proxmox_vms(*defaults, request, response, api_fetcher_factory(), failover());
}

void CheckProxmox::check_proxmox_nodes(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  const std::shared_ptr<const pve_checks::settings> defaults = defaults_.get();
  pve_checks::check_proxmox_nodes(*defaults, request, response, api_fetcher_factory(), failover());
}

void CheckProxmox::check_proxmox_storage(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  const std::shared_ptr<const pve_checks::settings> defaults = defaults_.get();
  pve_checks::check_proxmox_storage(*defaults, request, response, api_fetcher_factory(), failover());
}
