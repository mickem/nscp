// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// The API client the CheckProxmox commands share: the fetcher contract, URL
// failover across the configured endpoints, the {"data": ...} envelope and
// the stable UNKNOWN error contract (401 names the token setting, 403 the
// privilege to grant; the secret never appears in a message).

#include <atomic>
#include <boost/json.hpp>
#include <cstddef>
#include <functional>
#include <memory>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <stdexcept>
#include <str/utf8.hpp>
#include <string>
#include <utility>
#include <vector>

#include "pve_settings.hpp"

namespace pve_checks {

// An endpoint answered with a non-2xx status. Distinct from a transport
// failure (any other exception out of the fetcher): here the node was
// reached, and the status says why it would not serve the request. pveproxy
// puts the reason in the status line ("Permission check failed (/, Sys.Audit)"),
// so `reason` is kept apart from the body.
class pve_http_error : public std::runtime_error {
  long status_;
  std::string reason_;
  std::string body_;

 public:
  pve_http_error(const long status, std::string reason, std::string body = std::string())
      : std::runtime_error("HTTP " + std::to_string(status) + (reason.empty() ? "" : " " + reason)),
        status_(status),
        reason_(std::move(reason)),
        body_(std::move(body)) {}
  long status() const { return status_; }
  const std::string &reason() const { return reason_; }
  const std::string &body() const { return body_; }
};

// The endpoint was reached but its answer did not arrive in full: it stopped
// sending for longer than `timeout`, or closed the connection before the
// declared length or the last chunk. A partial body is never handed on as the
// node's answer (it would be parsed and reported as invalid JSON, and the
// node remembered as the one that answers); another node may answer in full,
// so it fails over like an endpoint that cannot be reached. what() says how
// far the answer got.
class pve_incomplete_answer : public std::runtime_error {
 public:
  explicit pve_incomplete_answer(const std::string &message) : std::runtime_error(message) {}
};

// The endpoint answered with more than `max response size`. The node did
// answer, and every node of the cluster would send the same: it does not fail
// over, and the message names the setting rather than the network.
class pve_response_too_large : public std::runtime_error {
 public:
  explicit pve_response_too_large(const std::string &message) : std::runtime_error(message) {}
};

// GET `api_path` (below /api2/json, with its query string: "/cluster/resources?type=vm")
// from one endpoint and return the complete body. Throws pve_http_error on a
// non-2xx status, pve_incomplete_answer on an answer cut short,
// pve_response_too_large on one over the cap and some other exception on
// any other transport failure.
typedef std::function<std::string(const endpoint &where, const std::string &api_path)> fetcher;

// Creates the fetcher for a resolved target. Injectable so the checks (and
// their unit tests) never touch the HTTP client; the module wires in the
// real HTTPS transport from CheckProxmox.cpp. A check calls it once and
// issues every request of that invocation through the one fetcher.
typedef std::function<fetcher(const target &)> fetcher_factory;

// Which endpoint answered last, kept by the module across checks so a node
// that is down costs one timeout, not one per check: the next check starts
// at the endpoint that worked.
struct failover_memory {
  std::atomic<std::size_t> preferred{0};
};

// No endpoint served the request. `answered` counts the endpoints that were
// reached but declined with a failover status (502/503/504): when that is
// every one of them, the nodes are up and saying they cannot serve, and
// "failed to connect" would send the reader to the network. `incomplete`
// counts those that were reached but whose answer was cut short.
class pve_unreachable : public std::runtime_error {
  std::size_t tried_;
  std::size_t answered_;
  std::size_t incomplete_;

 public:
  explicit pve_unreachable(const std::string &message, const std::size_t tried = 0, const std::size_t answered = 0, const std::size_t incomplete = 0)
      : std::runtime_error(message), tried_(tried), answered_(answered), incomplete_(incomplete) {}
  std::size_t tried() const { return tried_; }
  std::size_t answered() const { return answered_; }
  std::size_t incomplete() const { return incomplete_; }
};

// A status that says "this node cannot serve you right now" rather than
// answering the question: another node may well answer it.
inline bool is_failover_status(const long status) { return status == 502 || status == 503 || status == 504; }

// The client one check invocation uses: tries the endpoints in order,
// starting with the one that answered last, and moves on when one cannot be
// reached or its answer is cut short. A node that answers in full - with data
// or with an error such as 401 or 403 - has answered: another node of the
// same cluster would say the same. That includes a complete 200 whose body
// is not the JSON expected: every node runs the same pveproxy, so asking the
// next one would only repeat the request, and the parse error is reported
// against the node that sent it.
class api_client {
  const target &target_;
  fetcher fetch_;
  std::shared_ptr<failover_memory> memory_;
  std::size_t current_ = 0;

 public:
  api_client(const target &t, fetcher f, std::shared_ptr<failover_memory> memory = std::shared_ptr<failover_memory>())
      : target_(t), fetch_(std::move(f)), memory_(std::move(memory)) {
    if (memory_ && !target_.endpoints.empty()) current_ = memory_->preferred.load() % target_.endpoints.size();
  }

  const target &get_target() const { return target_; }

  // The endpoint that answered the last request (the first one before any).
  const endpoint &current() const { return target_.endpoints.at(current_); }

  std::string get(const std::string &api_path) {
    const std::size_t n = target_.endpoints.size();
    if (n == 0) throw pve_unreachable("no API url configured");
    std::string failures;
    std::size_t answered = 0;
    std::size_t incomplete = 0;
    for (std::size_t attempt = 0; attempt < n; ++attempt) {
      const std::size_t idx = (current_ + attempt) % n;
      const endpoint &e = target_.endpoints.at(idx);
      try {
        std::string body = fetch_(e, api_path);
        remember(idx);
        return body;
      } catch (const pve_http_error &err) {
        if (!is_failover_status(err.status())) {
          remember(idx);
          throw;
        }
        ++answered;
        failures += (failures.empty() ? "" : "; ") + e.address() + ": " + err.what();
      } catch (const pve_response_too_large &) {
        remember(idx);
        throw;
      } catch (const pve_incomplete_answer &err) {
        ++incomplete;
        failures += (failures.empty() ? "" : "; ") + e.address() + ": " + utf8::utf8_from_native(err.what());
      } catch (const std::exception &err) {
        failures += (failures.empty() ? "" : "; ") + e.address() + ": " + utf8::utf8_from_native(err.what());
      }
    }
    throw pve_unreachable(failures, n, answered, incomplete);
  }

 private:
  void remember(const std::size_t idx) {
    current_ = idx;
    if (memory_) memory_->preferred.store(idx);
  }
};

// --- the error contract -------------------------------------------------------

// Replace the secret (and so the whole Authorization value) wherever it
// might have ended up. Nothing is expected to echo it, but an error text out
// of a proxy or the TLS stack is not ours to vouch for.
inline std::string redact(const target &t, std::string message) {
  if (t.token_secret.size() >= 4) {
    std::string::size_type pos = 0;
    while ((pos = message.find(t.token_secret, pos)) != std::string::npos) {
      message.replace(pos, t.token_secret.size(), "<redacted>");
      pos += 10;
    }
  }
  return message;
}

// The line logged for a transport failure's log-only detail
// (socket_exception::detail(): the OpenSSL reason, the path a CA bundle
// failed to load from). It is kept out of what() because a caller must not
// see it, but the log is read by more people than the configuration, so it
// is redacted like every message: an operator who pasted the secret into
// `ca` (or a TLS stack that echoes a header) must not find it there.
inline std::string transport_log_line(const target &t, const std::string &detail) { return redact(t, "CheckProxmox: " + detail); }

// set_response_bad appends, so a failure raised after post_process() has
// already written the result line would produce a garbled two-line UNKNOWN.
// Drop anything already rendered so the error is the only thing reported.
inline void fail(PB::Commands::QueryResponseMessage::Response *response, const target &t, const std::string &message) {
  response->clear_lines();
  nscapi::protobuf::functions::set_response_bad(*response, redact(t, message));
}
inline void fail(PB::Commands::QueryResponseMessage::Response *response, const std::string &message) {
  response->clear_lines();
  nscapi::protobuf::functions::set_response_bad(*response, message);
}

// One line for a non-2xx answer, actionable and without the credential:
// 401 is the token, 403 is the privilege to grant.
inline std::string describe_http_error(const target &t, const endpoint &where, const std::string &api_path, const pve_http_error &e) {
  const std::string api = "Proxmox VE API at '" + where.address() + "'";
  const std::string request = "GET " + api_path;
  if (e.status() == 401) {
    return api + " rejected the API token '" + t.token_id + "' (" + e.what() + " for " + request + "): the token id or secret is wrong, or the token was " +
           "removed or has expired - check `token id` and " + t.credential;
  }
  if (e.status() == 403) {
    const std::string user = t.token_id.substr(0, t.token_id.find('!'));
    return api + " denied " + request + " (" + e.what() + "): grant the API token '" + t.token_id +
           "' read access, e.g. the PVEAuditor role on / (`pveum acl modify / --users " + user + " --roles PVEAuditor`; a token created with privilege " +
           "separation needs the role itself: `--tokens '" + t.token_id + "'`)";
  }
  return api + " returned " + std::string(e.what()) + " for " + request;
}

// The handshake failing on an untrusted certificate is the first thing
// everyone meets. It has two usual causes, and the error does not say which:
// the CA in `ca` did not sign the certificate (the one Proxmox VE generates
// is signed by the cluster's own CA, an ACME one by a public CA), or the host
// in `url` is not a name the certificate carries (a custom certificate does
// not carry localhost). An empty `ca` loads no CA at all
// (socket_helpers::load_verify_location), so nothing can verify: that is
// named on its own. Only whether `ca` is empty is said, never its value.
inline std::string tls_hint(const std::string &failures, const std::string &ca) {
  const bool untrusted = failures.find("certificate verify failed") != std::string::npos || failures.find("self-signed") != std::string::npos ||
                         failures.find("self signed") != std::string::npos || failures.find("unable to get local issuer") != std::string::npos;
  if (!untrusted) return "";
  const std::string where = std::string("`ca` under ") + settings_path();
  const std::string which = "the cluster CA (/etc/pve/pve-root-ca.pem on any node) for the certificate Proxmox VE generates, or the system CA bundle "
                            "(/etc/ssl/certs/ca-certificates.crt on Debian) for a publicly trusted (ACME) one";
  if (ca.empty() || ca == "none") {
    return " - " + where + " is set empty, which trusts no certificate: point it at " + which + ", or remove the key to use the system CA bundle";
  }
  return " - the certificate must be signed by a CA in " + where + " and carry the host name in `url`: point `ca` at " + which +
         ", and use a name the certificate was issued for in `url` (a custom certificate does not carry localhost)";
}

// The cap is the operator's: say which setting it is and how to lift it.
inline std::string describe_too_large(const target &t, const endpoint &where, const std::string &api_path) {
  const std::size_t mb = t.max_response_bytes / (1024u * 1024u);
  return "The answer of the Proxmox VE API at '" + where.address() + "' to GET " + api_path + " is larger than `max response size` under " +
         settings_path() + " (" + std::to_string(mb) + " MB): raise it, or set 0 to remove the cap";
}

inline std::string describe_unreachable(const target &t, const pve_unreachable &e) {
  const std::string failures = e.what();
  const bool one = t.endpoints.size() == 1;
  const std::string tried = std::to_string(t.endpoints.size()) + " tried";
  if (e.tried() > 0 && e.answered() == e.tried()) {
    // Reached, and every node said it cannot serve right now.
    return (one ? "The Proxmox VE API at '" + t.endpoints.front().address() + "' is unavailable"
                : "Every Proxmox VE API endpoint (" + tried + ") is unavailable") +
           ": " + failures;
  }
  if (e.tried() > 0 && e.incomplete() == e.tried()) {
    // Reached, and every answer stopped part way: the node or the path to it
    // is the problem, not the connection.
    return (one ? "The Proxmox VE API at '" + t.endpoints.front().address() + "' did not answer in full"
                : "No Proxmox VE API endpoint (" + tried + ") answered in full") +
           ": " + failures;
  }
  if (e.answered() > 0 || e.incomplete() > 0) return "No Proxmox VE API endpoint (" + tried + ") could serve the request: " + failures + tls_hint(failures, t.ca);
  const std::string which = one ? "the Proxmox VE API at '" + t.endpoints.front().address() + "'" : "any Proxmox VE API endpoint (" + tried + ")";
  return "Failed to connect to " + which + ": " + failures + tls_hint(failures, t.ca);
}

// Apply a check's `timeout=` to the resolved target. The HTTP client reads 0
// as "no deadline", so a non-positive value is refused rather than passed
// on. False when the response has been failed.
inline bool set_request_timeout(target &t, const int timeout, PB::Commands::QueryResponseMessage::Response *response) {
  if (timeout <= 0) {
    fail(response, "Invalid timeout=" + std::to_string(timeout) + ": give the deadline for each API request in seconds, a positive number");
    return false;
  }
  t.timeout = timeout;
  return true;
}

// Build the check's fetcher. The real factory constructs the TLS client,
// which loads the CA bundle up front, so a missing `ca` file throws here
// rather than on the first request. Reported the way a failed connection
// is. False when the response has been failed.
inline bool open_fetcher(const fetcher_factory &make_fetcher, const target &t, fetcher &out, PB::Commands::QueryResponseMessage::Response *response) {
  try {
    out = make_fetcher(t);
    return true;
  } catch (const std::exception &e) {
    fail(response, t, "Failed to set up the connection to the Proxmox VE API (" + t.addresses() + "): " + utf8::utf8_from_native(e.what()));
    return false;
  }
}

// GET one API path and unwrap the {"data": ...} envelope every PVE answer
// comes in. On failure `error` holds one redacted line (the error contract
// above) and false is returned; the facts and discovery producers, which have
// no check response, use this form.
inline bool fetch_data(api_client &client, const std::string &api_path, boost::json::value &data, std::string &error) {
  const target &t = client.get_target();
  std::string body;
  try {
    body = client.get(api_path);
  } catch (const pve_http_error &e) {
    error = redact(t, describe_http_error(t, client.current(), api_path, e));
    return false;
  } catch (const pve_unreachable &e) {
    error = redact(t, describe_unreachable(t, e));
    return false;
  } catch (const pve_response_too_large &) {
    error = redact(t, describe_too_large(t, client.current(), api_path));
    return false;
  } catch (const std::exception &e) {
    error = redact(t, "Failed to query the Proxmox VE API: " + utf8::utf8_from_native(e.what()));
    return false;
  }
  boost::json::value root;
  try {
    root = boost::json::parse(body);
  } catch (const std::exception &e) {
    error = redact(t, "Failed to parse the answer of the Proxmox VE API at '" + client.current().address() + "' to GET " + api_path + ": " +
                          utf8::utf8_from_native(e.what()));
    return false;
  }
  const boost::json::value *d = root.is_object() ? root.as_object().if_contains("data") : nullptr;
  if (!d) {
    error = redact(t, "Unexpected answer from the Proxmox VE API at '" + client.current().address() + "' to GET " + api_path + ": no \"data\" member");
    return false;
  }
  data = *d;
  return true;
}

// The same for a check: returns false when the response has already been
// failed.
inline bool fetch_data(api_client &client, const std::string &api_path, boost::json::value &data, PB::Commands::QueryResponseMessage::Response *response) {
  std::string error;
  if (fetch_data(client, api_path, data, error)) return true;
  fail(response, client.get_target(), error);
  return false;
}

// --- "must exist" names -------------------------------------------------------

// The bookkeeping behind vm=: only the named guests take part in the check,
// and a name the API did not return is synthesised by the caller so it shows
// up (and trips the default critical) instead of silently disappearing. A
// guest is named by its name or its numeric VMID.
class required_names {
  std::vector<std::string> names_;
  std::vector<bool> seen_;

 public:
  explicit required_names(std::vector<std::string> names) : names_(std::move(names)), seen_(names_.size(), false) {}

  bool empty() const { return names_.empty(); }

  // True when the guest is one of the required names, by name or by VMID;
  // marks every matching entry as seen.
  bool claim(const std::string &name, const std::string &vmid) {
    bool matched = false;
    for (std::size_t i = 0; i < names_.size(); ++i) {
      if ((!name.empty() && names_[i] == name) || (!vmid.empty() && names_[i] == vmid)) {
        seen_[i] = true;
        matched = true;
      }
    }
    return matched;
  }

  template <class F> void for_each_missing(F fn) const {
    for (std::size_t i = 0; i < names_.size(); ++i) {
      if (!seen_[i]) fn(names_[i]);
    }
  }
};

}  // namespace pve_checks
