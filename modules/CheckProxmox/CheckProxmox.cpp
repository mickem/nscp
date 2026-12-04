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

    settings.register_all();
    settings.notify();
    try {
      fresh.local_hostname = boost::asio::ip::host_name();
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("Failed to read the host name (the `node` setting falls back to every node): ", e);
    }
    defaults_.set(fresh);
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
