// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckProxmox.h"

#include <boost/algorithm/string/trim.hpp>
#include <boost/asio/ip/host_name.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <net/http/client.hpp>
#include <net/socket/socket_helpers.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_metrics_level.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <stdexcept>
#include <string>
#include <vector>

#include "check_proxmox.hpp"
#include "check_proxmox_nodes.hpp"
#include "check_proxmox_storage.hpp"
#include "check_proxmox_vms.hpp"
#include "pve_discovery.hpp"
#include "pve_facts.hpp"

namespace sh = nscapi::settings_helper;

namespace {
const int kDefaultMetricsInterval = 60;
const int kMinMetricsInterval = 10;
// The last good walk is published for this many intervals after it.
const int kStaleAfterIntervals = 3;

// One key per child bundle of `proxmox` ([/settings/proxmox/metrics]), named
// after the bundle. The summary rules live in pve_metrics.
// clang-format off
const nscapi::metrics_level::section_key metrics_sections[] = {
  {"cluster", "CLUSTER METRICS",
   "Level for proxmox.cluster: quorum, node counts, the version and the guest counts per type. The section is already the cluster as a whole, "
   "so summary publishes it in full."},
  {"node", "NODE METRICS",
   "Level for proxmox.node, one set of rows per node in scope, plus proxmox.node.total.{cpus,cpu,memory_used,memory_total,rootfs_used,rootfs_total}: "
   "the nodes added up, each family over the nodes that publish it (cpus over every node that reports a count, the rest over the online "
   "nodes, which are the ones that report usage), with cpu recomputed as the busy share of those nodes' CPUs. Every node's root file system "
   "is its own, so nothing is counted twice. No online or uptime total. The total is published at full and at summary; summary keeps only it "
   "and drops the per-node rows. It is left out when a node is itself named total."},
  {"guest", "GUEST METRICS",
   "Level for proxmox.guest, one set of rows per VM and container in scope, plus proxmox.guest.total.{vcpus,memory_max,disk_max,memory_used}: "
   "what is allocated to every guest in scope, templates excluded and those past the 2500 published one by one included, and the memory "
   "the guests that report usage use. No state, running, cpu or uptime total. The total is published at full and at summary; summary keeps "
   "only it and drops the per-guest rows."},
  {"storage", "STORAGE METRICS",
   "Level for proxmox.storage, one set of rows per storage (a shared one once, a node-local one per node). There is no total: two storages "
   "can be the same space (a ZFS pool behind both `local` and `local-zfs` reports its free space to each, and two storage ids can point at "
   "one export), so a sum would count it twice. Summary publishes the section in full."},
};
// clang-format on
}  // namespace

// The real transport: HTTPS to whichever endpoint the failover client asks
// for, with the API token. Everything about where the request goes and what
// it carries comes from the resolved target, never from the check request.
//
// One client serves every request of a check invocation: the TLS context
// (the CA bundle) is built once, and each request - to the same node or, on
// failover, to the next - reconnects through it.
pve_checks::fetcher CheckProxmox::make_api_fetcher(const pve_checks::target &target, const std::string &user_agent) {
  if (socket_helpers::client_verify_mode_disables_verification(target.verify_mode) && first_warning_for(target.addresses())) {
    NSC_LOG_WARNING(pve_checks::redact(target, "CheckProxmox: `verify mode = " + target.verify_mode + "` under [/settings/proxmox] sends the API token '" +
                                                   target.token_id + "' to " + target.addresses() +
                                                   " without verifying the server certificate: anyone on the path can collect it. Point `ca` at the "
                                                   "cluster CA (/etc/pve/pve-root-ca.pem), or at the system CA bundle for a publicly trusted "
                                                   "certificate, instead. This is logged once per endpoint list while the "
                                                   "service runs."));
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
    if (e.has_detail()) NSC_LOG_ERROR_STD(pve_checks::transport_log_line(target, e.detail()));
    throw;
  }
  const std::string authorization = target.authorization();
  const pve_checks::target redact_with = target;
  return [client, authorization, user_agent, redact_with](const pve_checks::endpoint &where, const std::string &api_path) -> std::string {
    http::request rq("GET", where.host_header(), where.request_path(api_path));
    rq.add_header("Accept", "application/json");
    rq.add_header("User-Agent", user_agent);
    rq.add_header("Authorization", authorization);
    // fetch_strict(), not execute(): execute() throws on any non-2xx, folding
    // a 403 into the same failure as an unreachable node; fetch_strict()
    // hands back the status so the check can say what to fix. Not fetch()
    // either: it returns a body cut short by a stall or a dropped connection
    // as if it were the whole answer. fetch_strict() checks the framing
    // (Content-Length, the last chunk) and throws incomplete_response, which
    // fails over to the next url.
    http::response resp;
    try {
      resp = client->fetch_strict(where.host, where.port, rq);
    } catch (const http::incomplete_response &e) {
      throw pve_checks::pve_incomplete_answer(e.reason());
    } catch (const http::response_too_large &e) {
      throw pve_checks::pve_response_too_large(e.reason());
    } catch (const socket_helpers::socket_exception &e) {
      if (e.has_detail()) NSC_LOG_ERROR_STD(pve_checks::transport_log_line(redact_with, e.detail()));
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
    int metrics_interval = kDefaultMetricsInterval;
    bool metrics_enabled = false;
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
        "CERTIFICATE AUTHORITY", "CA bundle (a PEM file or a hashed directory) used to verify the API certificate. Left out, it is ${ca-path}: the system CA bundle (on Linux the distribution's, /etc/ssl/certs/ca-certificates.crt on Debian and Proxmox VE; on Windows the agent's export of the trusted root store), which verifies a publicly trusted (ACME) certificate but not the one Proxmox VE generates, signed by the cluster's own CA: for that, point it at /etc/pve/pve-root-ca.pem (copied from any node). An empty value trusts nothing: every connection then fails verification.")
      .add_string("verify mode", sh::string_key(&fresh.verify_mode, "peer"),
        "TLS PEER VERIFY MODE", "Comma separated list of options: none, peer (or certificate), peer-cert, fail-if-no-cert (or fail-if-no-peer-cert, client-certificate). The default verifies the certificate chain and the host name; none disables verification and sends the API token to an unverified peer.")
      .add_string("tls version", sh::string_key(&fresh.tls_version, "tlsv1.2+"),
        "TLS VERSION", "Minimum TLS protocol version accepted: tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+ (the default: TLS 1.2 and 1.3), tlsv1.3.", true)
      .add_int("timeout", sh::int_key(&fresh.timeout, 10),
        "TIMEOUT", "Timeout in seconds for each network step of an API request: the connect, the TLS handshake and each read. A node that is down costs up to this much before the next url is tried. Must be positive: the checks refuse 0 or less rather than wait forever.", true)
      .add_int("max response size", sh::int_key(&fresh.max_response_mb, 16),
        "MAX RESPONSE SIZE", "Largest API response the agent will buffer, in megabytes; 0 removes the cap. A larger answer is reported as UNKNOWN naming this setting, and the next url is not tried: every node would send the same.", true)
      .add_bool("metrics", sh::bool_key(&metrics_enabled, false),
        "PUBLISH METRICS", "Publish the `proxmox` metrics (cluster quorum, and the state and usage of every node, guest and storage in scope) to the agent's metrics consumers: /api/v2/metrics, /api/v2/openmetrics, the web UI and any metrics submitter. The core collects every module's metrics on every `metrics interval` under [/settings/core] whether or not anything reads them, so while this is on the module walks the API every `metrics interval` below, on a thread of its own, for as long as the agent runs. Nothing is polled while this is off.")
      .add_int("metrics interval", sh::int_key(&metrics_interval, kDefaultMetricsInterval),
        "METRICS INTERVAL", "Seconds between two walks of the API for the `proxmox` metrics (five GETs: /version, /cluster/status and /cluster/resources for the nodes, guests and storage), while `metrics` is on. At least 10. The metrics publish the last walk; when walks fail they keep publishing it for up to three intervals, then only `proxmox.up` (0) and `proxmox.last_success_age`.", true)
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
        "- its name (the record id, the same value check_proxmox_vms calls `vm`; the VMID is appended when several guests share a name, and to a guest named exactly like such an id, until every id is unique), "
        "VMID, node, vCPUs, memory and disk size, tags, pool, whether it is a template or HA-managed, and its SMBIOS UUID (`smbios_uuid`, "
        "the key that joins the record to the agent running inside the guest). Not its state, uptime, load, lock "
        "or HA state: that is monitoring, and it lives in check_proxmox_vms. One GET /cluster/resources?type=vm per facts round (shared with "
        "`proxmox.containers`), plus GET /cluster/status unless `node` is *, plus GET /nodes/{node}/qemu/{vmid}/config for the UUID: at most "
        "32 per round, each VM read once a day (and on a manual refresh), never for a template or a guest on an offline node. The inventory "
        "is sent to the fleet server when one is configured. Nothing is collected while this is off.")
      .add_bool(pve_facts::id_containers, sh::bool_key(&facts_containers, false),
        "PROXMOX VE CONTAINER FACTS",
        "Collect the `proxmox.containers` fact set: one record per LXC container on the nodes in scope, with the same fields and record id "
        "as `proxmox.vms`. Nothing is collected while this is off.")
      ;
    // clang-format on

    nscapi::metrics_level::settings_values metrics_levels;
    {
      sh::settings_keys_easy_init keys = settings.alias().add_key_to_settings("metrics");
      keys.add_string("default", sh::string_key(&metrics_levels.default_value, "full"), nscapi::metrics_level::default_key_title(),
                      nscapi::metrics_level::default_key_description("per node, per guest") +
                          " Applies while `metrics` under [/settings/proxmox] is on; the API is walked at every level, off included, so to stop the "
                          "walks turn `metrics` off.");
      for (const nscapi::metrics_level::section_key &section : metrics_sections) {
        keys.add_string(section.key, sh::string_key(&metrics_levels.sections[section.key], ""), section.title,
                        std::string(section.description) + " Empty (the default) inherits 'default'.");
      }
    }

    settings.register_all();
    settings.notify();

    // Re-read on every load, a reload included, and swapped whole - before the
    // early return below, so turning `metrics` off and on again never leaves
    // an older level in force.
    std::vector<std::string> metrics_errors;
    metrics_levels_.set(nscapi::metrics_level::make_policy(metrics_levels, settings.alias().get_settings_path("metrics"), metrics_errors));
    for (const std::string &e : metrics_errors) NSC_LOG_ERROR(e);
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
    // A reload may point the module at another cluster, where the same VMIDs
    // are other VMs.
    uuid_cache_.clear();
    std::atomic_store(&failover_, std::make_shared<pve_checks::failover_memory>());

    // Off (the default) or turned off by this reload: the old refresher, if
    // any, is stopped and none replaces it, so fetchMetrics publishes nothing
    // and no thread polls the API.
    if (!metrics_enabled) {
      stop_metrics();
      return true;
    }
    if (metrics_interval < kMinMetricsInterval) {
      NSC_LOG_ERROR("CheckProxmox: `metrics interval` under [/settings/proxmox] is " + std::to_string(metrics_interval) + "s; using the minimum, " +
                    std::to_string(kMinMetricsInterval) + "s");
      metrics_interval = kMinMetricsInterval;
    }
    // A reload replaces the refresher rather than re-tuning it: the new one
    // starts on the next fetchMetrics with the new interval, and nothing the
    // old one read (another url, another scope) is published after this.
    // The old one is stopped outside the lock: fetchMetrics only ever holds
    // it for a pointer copy.
    auto next = std::make_shared<pve_metrics_refresher>(
        std::chrono::seconds(metrics_interval),
        [this](pve_metrics::snapshot &out, std::string &error, const std::function<bool()> &stopping) { return walk_for_metrics(out, error, stopping); },
        NSC_THREAD_REPORTER,
        [](const bool problem, const std::string &message) {
          if (problem) {
            NSC_LOG_ERROR(message);
          } else {
            NSC_LOG_MESSAGE(message);
          }
        });
    std::shared_ptr<pve_metrics_refresher> old;
    {
      std::lock_guard<std::mutex> guard(metrics_mutex_);
      old.swap(metrics_);
      metrics_ = next;
    }
    if (old) old->stop();
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("loading: ", e);
    return false;
  } catch (...) {
    NSC_LOG_ERROR_EX("loading: ");
    return false;
  }
  return true;
}

bool CheckProxmox::unloadModule() {
  stop_metrics();
  return true;
}

std::shared_ptr<pve_metrics_refresher> CheckProxmox::metrics_refresher() {
  std::lock_guard<std::mutex> guard(metrics_mutex_);
  return metrics_;
}

void CheckProxmox::stop_metrics() {
  std::shared_ptr<pve_metrics_refresher> old;
  {
    std::lock_guard<std::mutex> guard(metrics_mutex_);
    old.swap(metrics_);
  }
  if (old) old->stop();
}

// One walk, on the refresher's thread. The configured urls, token and scope,
// read afresh every walk; every message is redacted the way the checks' are.
bool CheckProxmox::walk_for_metrics(pve_metrics::snapshot &out, std::string &error, const std::function<bool()> &stopping) {
  const std::shared_ptr<const pve_checks::settings> defaults = defaults_.get();
  pve_checks::target target;
  if (!pve_checks::resolve_target(*defaults, target, error)) return false;
  try {
    const pve_checks::fetcher inner = make_api_fetcher(target, "NSClient++ CheckProxmox metrics");
    // Checked before every request, and before every url a request fails
    // over to: a stop waits for the request in progress, not for the walk.
    const pve_checks::fetcher fetch = [inner, stopping](const pve_checks::endpoint &where, const std::string &api_path) -> std::string {
      if (stopping()) throw std::runtime_error("stopping");
      return inner(where, api_path);
    };
    pve_checks::api_client client(target, fetch, failover());
    return pve_metrics::gather(client, *defaults, out, error);
  } catch (const std::exception &e) {
    error = pve_checks::redact(target, "Failed to set up the connection to the Proxmox VE API (" + target.addresses() + "): " + utf8::utf8_from_native(e.what()));
    return false;
  }
}

// The core's one metrics thread calls this for every module on every
// metrics interval, whether or not anything reads the result: it takes the
// last snapshot and never waits on the API. With `metrics` off there is no
// refresher and nothing is published. The first call starts the refresher,
// so before its first walk has finished nothing is published (not
// even `up`, which would claim a failure that has not happened) - unless that
// walk is still not done after the stale window, which is a failure.
void CheckProxmox::fetchMetrics(PB::Metrics::MetricsMessage::Response *response) {
  const std::shared_ptr<pve_metrics_refresher> refresher = metrics_refresher();
  if (!refresher) return;
  refresher->ensure_started();
  // Two failed walks in a row are tolerated without a gap in the series; a
  // third means the numbers no longer describe the cluster, so they go and
  // only `up` (0) and the age remain. The same window turns `up` to 0 when
  // walks stop finishing at all (a hung walk, a dead thread).
  const std::chrono::seconds stale_after = refresher->interval() * kStaleAfterIntervals;
  // Held until publish() is done: the publication points into the status's
  // snapshot, and this copy is what keeps that snapshot alive when the
  // refresher finishes its next walk and replaces its own.
  const pve_metrics_refresher::status status = refresher->get();
  const pve_metrics::publication what = pve_metrics_refresher::publication_of(status, std::chrono::steady_clock::now(), stale_after);
  // The level only decides what is published: the walk above goes on at off.
  if (!what.silent) pve_metrics::publish(what, response, *metrics_levels_.get());
}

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
    // The guest-to-VM join key: one config request per VM, bounded and
    // cached (see pve_facts.hpp). It never fails the set.
    if (what.vms) pve_facts::resolve_smbios_uuids(client, snap, uuid_cache_, std::time(nullptr), request.reason() == "manual");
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
