// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "IcingaAgent.h"

#include <config.h>

#include <atomic>
#include <boost/algorithm/string.hpp>
#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/filesystem.hpp>
#include <boost/thread/thread.hpp>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <net/socket/socket_helpers.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/registry.hpp>
#include <nscapi/settings/helper.hpp>
#include <nscapi/settings/proxy.hpp>
#include <str/utf8.hpp>
#include <str/utils.hpp>
#include <str/xtos.hpp>
#include <threads/guarded_io_context.hpp>
#include <threads/guarded_thread.hpp>
#include <vector>

#include "icinga_agent_connection.hpp"
#include "icinga_agent_import_command.hpp"
#include "icinga_agent_json.hpp"
#include "icinga_agent_pki.hpp"
#include "icinga_agent_protocol.hpp"
#include "icinga_agent_retry_log.hpp"

namespace sh = nscapi::settings_helper;
namespace asio = boost::asio;

namespace icinga_agent {

// A parent as the settings name it, before it is checked.
struct parent_setting {
  std::string host;
  std::string port;
  std::string endpoint;
  std::string fingerprint;
};

struct agent_config {
  // The parents the agent keeps a connection to at the same time: one, or the
  // two endpoints of an HA zone (two masters, or two satellites). Icinga
  // supports no more than two endpoints in a zone. In such a zone each parent
  // runs the checks it is authoritative for, so the agent has to be connected
  // to both: a check scheduled by a parent it is not connected to fails on
  // that parent as "not connected".
  std::vector<connection_config> parents;
  std::string endpoint_name;
  std::string certificate_directory;
  bool allow_arguments = true;
  translation_config translation;
  std::string tls_version = "1.2+";
  std::string allowed_ciphers;
  bool trust_on_first_use = true;
  int threads = 4;
  int reconnect_seconds = 10;
};

// The TLS settings of the agent as the options every socket module uses.
// Only the protocol part: the certificate, key, CA and verify mode depend on
// where the bootstrap stands and are filled in per connection.
inline socket_helpers::connection_info::ssl_opts tls_options(const agent_config &config) {
  socket_helpers::connection_info::ssl_opts opts;
  opts.enabled = true;
  opts.tls_version = config.tls_version;
  opts.allowed_ciphers = config.allowed_ciphers;
  opts.ssl_options = "default-workarounds";
  return opts;
}

// Checks the settings of one parent and turns them into the connection to
// make. Empty when the parent is usable, else why the agent does not
// connect; `label` names the keys in the message (`parent` or `second
// parent`).
inline std::string make_parent(const parent_setting &setting, const std::string &label, connection_config &out) {
  if (setting.host.empty()) return "`" + label + " endpoint` is set but `" + label + " host` is not under /settings/Icinga/agent: not connecting";
  if (setting.endpoint.empty()) {
    return "`" + label +
           " endpoint` is not set under /settings/Icinga/agent: refusing to connect, since any certificate the Icinga CA signed could "
           "then act as the parent";
  }
  if (!socket_helpers::is_valid_peer_principal(setting.endpoint)) {
    return "`" + label + " endpoint` '" + socket_helpers::escape_for_log(setting.endpoint) +
           "' cannot be a permission principal (no ':', '=' or control characters): not connecting";
  }
  out.label = label;
  out.host = setting.host;
  out.port = setting.port.empty() ? "5665" : setting.port;
  out.parent_endpoint = setting.endpoint;
  out.parent_fingerprint.clear();
  if (!setting.fingerprint.empty() && !normalize_fingerprint(setting.fingerprint, out.parent_fingerprint)) {
    return "`" + label + " fingerprint` is not a SHA-256 certificate fingerprint (64 hex digits): not connecting";
  }
  return "";
}

// Owns the two io_contexts: one thread drives the connections to the
// parents, a small pool runs checks (a check blocks its thread until it
// returns).
class agent : public std::enable_shared_from_this<agent> {
 public:
  agent(agent_config config, nscapi::core_wrapper *core, const unsigned int plugin_id)
      : config_(std::move(config)),
        core_(core),
        plugin_id_(plugin_id),
        net_work_(asio::make_work_guard(net_io_)),
        check_work_(asio::make_work_guard(check_io_)),
        paths_(pki_paths::for_endpoint(config_.certificate_directory, config_.endpoint_name)) {
    for (const connection_config &parent : config_.parents) {
      links_.push_back(std::unique_ptr<parent_link>(new parent_link(net_io_, parent)));
    }
    // `this` outlives the function: it is stored in a member.
    config_.translation.is_local_query = [this](const std::string &name) { return has_local_query(name); };
  }

  void start() {
    if (ensure_bootstrap_certificate(paths_, config_.endpoint_name)) {
      NSC_LOG_ERROR("Icinga agent: the certificate and key in " + config_.certificate_directory + " for '" + config_.endpoint_name +
                    "' could not be used together and were replaced with a new self-signed pair; the parent has to sign it again");
    }
    auto self = shared_from_this();
    threads_.push_back(threads::start_guarded_thread(
        "icinga agent connection", [self]() { threads::run_io_context_guarded("icinga agent connection", self->net_io_, NSC_THREAD_REPORTER); },
        NSC_THREAD_REPORTER));
    for (int i = 0; i < config_.threads; ++i) {
      threads_.push_back(threads::start_guarded_thread(
          "icinga agent checks", [self]() { threads::run_io_context_guarded("icinga agent checks", self->check_io_, NSC_THREAD_REPORTER); },
          NSC_THREAD_REPORTER));
    }
    const std::weak_ptr<agent> weak = self;
    for (std::size_t i = 0; i < links_.size(); ++i) {
      asio::post(net_io_, [weak, i]() {
        if (const auto me = weak.lock()) me->connect(i);
      });
    }
  }

  // Only the threads own the agent (through `self` above). Every handler and
  // connection callback holds a weak_ptr instead: a handler still queued when
  // the loops stop would otherwise keep the agent alive from inside the
  // io_context the agent itself owns, and so would the connection through its
  // callbacks.
  void stop() {
    stopping_ = true;
    net_work_.reset();
    check_work_.reset();
    // Long-running checks are not interrupted; stop the loops and wait.
    net_io_.stop();
    check_io_.stop();
    for (auto &t : threads_) {
      if (t && t->joinable()) t->join();
    }
    threads_.clear();
    // The threads are gone, so nothing else touches the connection: close it
    // here rather than in a handler posted to a loop that is being stopped,
    // which may never run and would leave the socket open to the parent.
    for (auto &link : links_) {
      link->reconnect_timer.cancel();
      if (link->conn) link->conn->close("Agent is stopping");
      link->conn.reset();
    }
  }

 private:
  // One parent and everything that belongs to its connection. The TLS
  // context is per parent as well, built afresh on every attempt (the CA may
  // have arrived since); each connection holds on to the one it was made
  // with.
  struct parent_link {
    parent_link(asio::io_context &io, connection_config c) : config(std::move(c)), reconnect_timer(io) {}
    connection_config config;
    asio::steady_timer reconnect_timer;
    std::shared_ptr<asio::ssl::context> ssl;
    std::shared_ptr<connection> conn;
    bool refusal_logged = false;
    // While a parent is down every retry fails the same way: only the first
    // failure is an error, then a reminder now and then (retry_log).
    icinga_agent::retry_log retries;
    // Whether the current connection presents a certificate the Icinga CA
    // signed, rather than the self-signed bootstrap one.
    bool presents_signed = false;
  };

  void connect(const std::size_t index) {
    if (stopping_) return;
    parent_link &link = *links_[index];
    connection_config &target = link.config;
    // Said with every message about the connection, so the log tells two
    // parents apart.
    const std::string parent = " (parent '" + target.parent_endpoint + "')";
    try {
      // The context is built the way the other socket modules build theirs,
      // from the same options and the same `tls version` / `allowed ciphers`
      // vocabulary (socket_helpers::connection_info::ssl_opts).
      socket_helpers::connection_info::ssl_opts opts = tls_options(config_);
      opts.certificate = paths_.certificate;
      opts.certificate_key = paths_.key;
      if (boost::filesystem::exists(paths_.ca)) {
        opts.ca_path = paths_.ca;
        opts.verify_mode = "peer";
        target.verify_parent = true;
      } else if (!target.parent_fingerprint.empty()) {
        // No CA yet, but the parent's certificate is pinned, as with
        // `icinga2 node setup --trustedcert`: the connection checks the
        // fingerprint after the handshake and counts as verified.
        NSC_LOG_MESSAGE("Icinga agent: no CA at " + paths_.ca + " yet, verifying the parent by its pinned fingerprint" + parent);
        opts.verify_mode = "none";
        target.verify_parent = false;
      } else if (!config_.trust_on_first_use || other_parent_pinned(index)) {
        // Checked on every attempt, so a ca.crt put in place later is picked
        // up without a restart; said once, not every ten seconds. When the
        // other parent is pinned this one is not trusted on first use either:
        // the CA an unverified parent hands over would verify both, so it
        // would undo the other parent's pin.
        if (!link.refusal_logged) {
          if (config_.trust_on_first_use) {
            NSC_LOG_ERROR("Icinga agent: no CA at " + paths_.ca +
                          " and no fingerprint pinned for this parent, while the other parent is pinned: not connecting" + parent +
                          ". A CA taken from this parent unverified would undo that pin; set `" + target.label +
                          " fingerprint` too, or copy the master's ca.crt there.");
          } else {
            NSC_LOG_ERROR("Icinga agent: no CA at " + paths_.ca +
                          " and no fingerprint pinned for this parent, and `trust on first use` is off: not connecting" + parent +
                          ". Copy the master's ca.crt there, or pin its certificate.");
          }
          link.refusal_logged = true;
        }
        schedule_reconnect(index);
        return;
      } else {
        // Trust on first use, like `icinga2 node setup` without
        // `--trustedcert`: until the master has handed us its CA we cannot
        // verify it. The CA comes with the signed certificate; from then on
        // the parent is verified. Nothing but the certificate exchange happens
        // on such a connection: execute() refuses checks until the parent is
        // verified.
        NSC_LOG_ERROR("Icinga agent: no CA at " + paths_.ca + " yet, the parent's certificate is NOT verified on this connection; no checks run until it is" +
                      parent);
        if (!target.ticket.empty()) {
          NSC_LOG_ERROR("Icinga agent: the `ticket` is sent over this unverified connection, to whoever answers at " + target.host + ":" + target.port +
                        ". Anyone holding it can have the master sign a certificate for '" + config_.endpoint_name + "'. Install the master's ca.crt or set `" +
                        target.label + " fingerprint` to verify the parent first.");
        }
        opts.verify_mode = "none";
        target.verify_parent = false;
      }
      auto ssl = std::make_shared<asio::ssl::context>(socket_helpers::tls_method_parser(opts.tls_version));
      ssl->set_options(opts.get_ctx_opts());
      std::list<std::string> errors;
      opts.configure_ssl_context(*ssl, errors);
      if (!errors.empty()) throw std::runtime_error(boost::algorithm::join(errors, "; "));
      link.ssl = ssl;
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Icinga agent: failed to set up TLS: ") + e.what() + parent);
      schedule_reconnect(index);
      return;
    }
    link.presents_signed = is_signed(paths_.certificate);
    if (!link.presents_signed) {
      NSC_LOG_MESSAGE("Icinga agent: connecting with a self-signed certificate for '" + config_.endpoint_name + "' to request a signed one" +
                      (target.ticket.empty() ? " (no ticket: sign it on the master with `icinga2 ca sign`)" : ""));
    }
    const std::weak_ptr<agent> weak = shared_from_this();
    connection::callbacks cb;
    cb.log_info = [](const std::string &m) { NSC_LOG_MESSAGE("Icinga agent: " + m); };
    cb.log_error = [](const std::string &m) { NSC_LOG_ERROR("Icinga agent: " + m); };
    cb.log_debug = [](const std::string &m) { NSC_DEBUG_MSG("Icinga agent: " + m); };
    // Both run on the connection thread, which owns the links.
    cb.attempt_failed = [weak, index](const std::string &m) {
      const auto me = weak.lock();
      if (!me) {
        NSC_LOG_ERROR("Icinga agent: " + m);
        return;
      }
      auto &retries = me->links_[index]->retries;
      const auto now = icinga_agent::retry_log::clock::now();
      const std::string every = str::xtos(me->config_.reconnect_seconds) + "s";
      switch (retries.failed(now)) {
        case icinga_agent::retry_log::level::error:
          NSC_LOG_ERROR("Icinga agent: " + m + " (retrying every " + every + ")");
          break;
        case icinga_agent::retry_log::level::reminder:
          NSC_LOG_WARNING("Icinga agent: " + m + " (still failing after " + icinga_agent::retry_log::format(retries.down_for(now)) + ", " +
                          str::xtos(retries.attempts()) + " attempts, retrying every " + every + ")");
          break;
        case icinga_agent::retry_log::level::quiet:
          NSC_DEBUG_MSG("Icinga agent: " + m + " (still failing, retrying every " + every + ")");
          break;
      }
    };
    cb.established = [weak, index]() {
      const auto me = weak.lock();
      if (!me) return;
      auto &link = *me->links_[index];
      if (link.retries.failing()) {
        NSC_LOG_MESSAGE("Icinga agent: " + link.config.host + ":" + link.config.port + " is reachable again, after " +
                        icinga_agent::retry_log::format(link.retries.down_for(icinga_agent::retry_log::clock::now())) + " and " +
                        str::xtos(link.retries.attempts()) + " failed attempts");
      }
      link.retries.succeeded();
    };
    cb.execute = [weak](std::shared_ptr<connection> conn, const boost::json::value &params) {
      const auto me = weak.lock();
      if (!me) return;
      asio::post(me->check_io_, [weak, conn, params]() {
        if (const auto agent = weak.lock()) agent->execute(conn, params);
      });
    };
    cb.update_certificate = [weak, index](const boost::json::value &params) {
      const auto me = weak.lock();
      return me && me->update_certificate(params, index);
    };
    cb.closed = [weak, index]() {
      const auto me = weak.lock();
      if (!me) return;
      asio::post(me->net_io_, [weak, index]() {
        if (const auto agent = weak.lock()) agent->schedule_reconnect(index);
      });
    };
    link.conn = std::make_shared<connection>(net_io_, link.ssl, target, std::move(cb));
    link.conn->start();
  }

  // Whether another parent is pinned by its fingerprint.
  bool other_parent_pinned(const std::size_t index) const {
    for (std::size_t i = 0; i < links_.size(); ++i) {
      if (i != index && !links_[i]->config.parent_fingerprint.empty()) return true;
    }
    return false;
  }

  void schedule_reconnect(const std::size_t index) {
    if (stopping_) return;
    asio::steady_timer &timer = links_[index]->reconnect_timer;
    timer.expires_after(std::chrono::seconds(config_.reconnect_seconds));
    const std::weak_ptr<agent> weak = shared_from_this();
    timer.async_wait([weak, index](const boost::system::error_code &ec) {
      if (ec) return;
      if (const auto me = weak.lock()) me->connect(index);
    });
  }

  // True when a certificate was stored and the connection it came on should
  // reconnect with it. The other parent's connection is closed too, but only
  // while it still presents the self-signed bootstrap certificate or has not
  // verified its parent: no check runs on it then. A connection that presents a signed certificate -
  // a renewal - keeps running its checks, and takes the new certificate on
  // its next reconnect (or with the renewal its own parent sends it).
  bool update_certificate(const boost::json::value &params, const std::size_t from) {
    try {
      const auto &obj = params.as_object();
      const auto cert = obj.find("cert");
      const auto ca = obj.find("ca");
      if (cert == obj.end() || !cert->value().is_string()) {
        NSC_LOG_ERROR("Icinga agent: pki::UpdateCertificate without a certificate");
        return false;
      }
      store_signed_certificate(paths_, config_.endpoint_name, json_util::to_text(cert->value()),
                               ca != obj.end() && ca->value().is_string() ? json_util::to_text(ca->value()) : std::string());
      NSC_LOG_MESSAGE("Icinga agent: stored the certificate signed by the Icinga CA in " + paths_.certificate);
      for (std::size_t i = 0; i < links_.size(); ++i) {
        if (i != from && links_[i]->conn && (!links_[i]->presents_signed || !links_[i]->conn->parent_verified())) {
          links_[i]->conn->close("Received a signed certificate from another parent, reconnecting with it");
        }
      }
      return true;
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Icinga agent: failed to store the signed certificate: ") + e.what());
      return false;
    }
  }

  static double now() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }

  void execute(const std::shared_ptr<connection> &conn, const boost::json::value &params) {
    const query_request req = parse_execute_command(params, config_.translation);
    check_result result;
    result.check_source = config_.endpoint_name;
    result.execution_start = now();
    result.command_line = req.query;
    for (const auto &a : req.arguments) result.command_line += " " + a;
    if (!conn->parent_verified()) {
      result.exit_status = 3;
      result.output = "UNKNOWN: the agent has not verified this parent against the Icinga CA yet and runs no checks for it";
    } else if (!req.error.empty()) {
      result.exit_status = 3;
      result.output = "UNKNOWN: " + req.error;
    } else if (!config_.allow_arguments && !req.arguments.empty() && !req.fixed_arguments) {
      result.exit_status = 3;
      result.output = "UNKNOWN: arguments are not allowed on this agent (see /settings/Icinga/agent/allow arguments)";
    } else {
      try {
        nscapi::core_helper ch(core_, static_cast<int>(plugin_id_));
        std::string message, perf;
        // The verified parent's CN is the principal: the core permission
        // policy sees `IcingaAgent:<parent>`, as NRPE does with a client
        // certificate (docs/docs/concepts/permissions.md).
        result.exit_status = ch.simple_query_as(conn->parent_name(), req.query, req.arguments, message, perf, nscapi::protobuf::functions::no_truncation);
        result.output = message;
        result.perfdata = perf;
      } catch (const std::exception &e) {
        result.exit_status = 3;
        result.output = std::string("UNKNOWN: ") + e.what();
      }
    }
    result.execution_end = now();
    NSC_DEBUG_MSG("Icinga agent: " + req.host + (req.service.empty() ? "" : "!" + req.service) + " ran '" + result.command_line + "' -> " +
                  str::xtos(result.exit_status));
    conn->send(make_check_result(req.host, req.service, result));
  }

  // Whether another module has registered a query or an alias under `name`.
  // Asked once a minute per name at most: the answer changes only when a
  // module loads or a script registers a command.
  bool has_local_query(const std::string &name) {
    const auto now = std::chrono::steady_clock::now();
    {
      const std::lock_guard<std::mutex> lock(local_queries_mutex_);
      const auto cached = local_queries_.find(name);
      if (cached != local_queries_.end() && now - cached->second.second < std::chrono::seconds(60)) return cached->second.first;
    }
    bool found = false;
    try {
      PB::Registry::RegistryRequestMessage request;
      PB::Registry::RegistryRequestMessage::Request *payload = request.add_payload();
      payload->mutable_inventory()->set_name(name);
      payload->mutable_inventory()->set_fetch_all(false);
      payload->mutable_inventory()->add_type(PB::Registry::ItemType::QUERY);
      payload->mutable_inventory()->add_type(PB::Registry::ItemType::QUERY_ALIAS);
      std::string buffer;
      core_->registry_query(request.SerializeAsString(), buffer);
      PB::Registry::RegistryResponseMessage response;
      response.ParseFromString(buffer);
      for (const auto &r : response.payload()) {
        for (const auto &item : r.inventory()) {
          if (boost::iequals(item.name(), name)) found = true;
        }
      }
    } catch (const std::exception &e) {
      NSC_DEBUG_MSG(std::string("Icinga agent: could not look up the query '") + name + "': " + e.what());
    }
    if (found) NSC_DEBUG_MSG("Icinga agent: '" + name + "' is a query on this agent; it runs as that, not as the built-in translation");
    const std::lock_guard<std::mutex> lock(local_queries_mutex_);
    local_queries_[name] = std::make_pair(found, now);
    return found;
  }

  agent_config config_;
  std::mutex local_queries_mutex_;
  std::map<std::string, std::pair<bool, std::chrono::steady_clock::time_point>> local_queries_;
  nscapi::core_wrapper *core_;
  unsigned int plugin_id_;
  asio::io_context net_io_;
  asio::io_context check_io_;
  asio::executor_work_guard<asio::io_context::executor_type> net_work_;
  asio::executor_work_guard<asio::io_context::executor_type> check_work_;
  pki_paths paths_;
  // Touched only on the connection thread, and by stop() once it is gone.
  std::vector<std::unique_ptr<parent_link>> links_;
  std::list<std::shared_ptr<boost::thread>> threads_;
  // Set by stop() on the caller's thread, read on the connection thread.
  std::atomic<bool> stopping_{false};
};

}  // namespace icinga_agent

IcingaAgent::IcingaAgent() = default;
IcingaAgent::~IcingaAgent() {
  try {
    stop();
  } catch (...) {
  }
}

void IcingaAgent::stop() {
  if (agent_) agent_->stop();
  agent_.reset();
}

bool IcingaAgent::loadModuleEx(std::string alias, const NSCAPI::moduleLoadMode mode) {
  stop();

  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
  settings.set_alias("Icinga", std::move(alias), "agent");

  icinga_agent::agent_config config;
  icinga_agent::connection_config connection;
  icinga_agent::parent_setting first, second;
  std::string default_name = boost::to_lower_copy(asio::ip::host_name());

  // clang-format off
  settings.alias().add_path_to_settings()
    ("Icinga agent", "Native Icinga 2 agent: connect to an Icinga 2 parent over the cluster protocol and run the checks it schedules.")
    ("commands", sh::fun_values_path([&config](auto key, auto value) {
        try {
          icinga_agent::command_alias alias;
          str::utils::parse_alias_command(value, alias.query, alias.arguments);
          if (alias.query.empty()) throw std::invalid_argument("no query");
          config.translation.aliases[key] = alias;
        } catch (const std::exception &e) {
          NSC_LOG_ERROR("Icinga agent: refusing the command alias '" + key + "': " + utf8::utf8_from_native(e.what()));
        }
      }),
      "Icinga command aliases",
      "Icinga check commands this agent answers as an NSClient++ query: `<Icinga command> = <query> <argument>...`. "
      "An argument may use the macros the master sends with the check, as the command's own arguments do on the master "
      "(`disk-windows = check_drivesize drive=$disk_win_path$`): an argument whose macro has no value is left out, "
      "and one that is a single list macro becomes one argument per element. "
      "An alias here takes precedence over the built-in translation of the same command (see `translate commands`). "
      "Commands that import `ifw-api` name their own query and are not looked up here.",
      "ICINGA COMMAND", "The NSClient++ query and arguments to run for this Icinga check command")
  ;
  // clang-format on
  settings.alias()
      .add_key_to_settings()
      .add_string("parent host", sh::string_key(&first.host), "PARENT HOST",
                  "Address of the Icinga 2 master or satellite to connect to. Empty (the default) leaves the agent disabled.")
      .add_string("parent port", sh::string_key(&first.port, "5665"), "PARENT PORT", "The parent's cluster port.")
      .add_string("parent endpoint", sh::string_key(&first.endpoint), "PARENT ENDPOINT",
                  "The parent's endpoint name, the CN of its certificate. Required: a parent presenting any other certificate is refused, even one "
                  "the Icinga CA signed. It is also the principal checks run as, so the permission policy sees `IcingaAgent:<parent endpoint>`.")
      .add_string("endpoint name", sh::string_key(&config.endpoint_name, default_name), "ENDPOINT NAME",
                  "This agent's endpoint name, the CN of its certificate. Must match the Endpoint object on the master. Defaults to the "
                  "lower-cased host name.")
      .add_string("second parent host", sh::string_key(&second.host), "SECOND PARENT HOST",
                  "Address of the other endpoint in the parent zone, when that zone has two: two masters, or two satellites. The agent keeps "
                  "a connection to both parents at the same time, as the Icinga agent does: each of them runs the checks it is responsible "
                  "for, and a check scheduled by a parent the agent is not connected to fails on that parent. Empty (the default): one parent.")
      .add_string("second parent port", sh::string_key(&second.port, "5665"), "SECOND PARENT PORT", "The second parent's cluster port.")
      .add_string("second parent endpoint", sh::string_key(&second.endpoint), "SECOND PARENT ENDPOINT",
                  "The second parent's endpoint name, the CN of its certificate. Required with `second parent host`, for the same reason as "
                  "`parent endpoint`. Checks it schedules run as `IcingaAgent:<second parent endpoint>`: a permission policy rule for "
                  "`IcingaAgent` alone covers both parents, one for `IcingaAgent:<parent endpoint>` only the first.")
      .add_string("second parent fingerprint", sh::string_key(&second.fingerprint), "SECOND PARENT FINGERPRINT",
                  "SHA-256 fingerprint of the second parent's certificate, pinning it on the first connection the way `parent fingerprint` "
                  "pins the first parent. Each parent has a certificate of its own, so each has its own pin. Empty (the default): no pin.")
      .add_password("ticket", sh::string_key(&connection.ticket), "TICKET",
                    "A ticket from `icinga2 pki ticket --cn <endpoint name>` on the master. With it the master signs the agent's certificate "
                    "right away; without it the request waits for `icinga2 ca sign` on the master. Treat it as a password: it does not expire, "
                    "and whoever holds it can have the master sign a certificate for this endpoint name. The agent sends it to the parent on "
                    "every connect, so on a first connection that is not verified (no `ca.crt`, no `parent fingerprint`) it goes to whoever "
                    "answers at `parent host` - and at `second parent host`, when there are two parents.")
      .add_string("parent fingerprint", sh::string_key(&first.fingerprint), "PARENT FINGERPRINT",
                  "SHA-256 fingerprint of the parent's certificate, as `openssl x509 -noout -fingerprint -sha256 -in <cert>` prints it "
                  "(colons and the `SHA256 Fingerprint=` prefix are optional). Pins the parent on the first connection, before the agent has "
                  "the Icinga CA - the equivalent of `icinga2 node setup --trustedcert`. Once the CA is stored the parent is verified against "
                  "it instead, so a renewed parent certificate keeps working. Empty (the default): no pin.")
      .add_bool("trust on first use", sh::bool_key(&config.trust_on_first_use, true), "TRUST ON FIRST USE",
                "Whether the agent may make its first connection without being able to verify the parent: no `ca.crt` in the certificate "
                "directory yet and no `parent fingerprint`. Only the certificate exchange happens on such a connection, never a check - but "
                "the exchange includes the `ticket`, and the CA the agent trusts from then on is the one that peer sends. "
                "True (the default) is how `icinga2 node setup` behaves without `--trustedcert`; set it to false to require the CA or the "
                "pin up front.")
      .add_string("certificate directory", sh::path_key(&config.certificate_directory, "${certificate-path}/icinga"), "CERTIFICATE DIRECTORY",
                  "Where the agent keeps <endpoint name>.crt, <endpoint name>.key and ca.crt. Generated on first start.")
      .add_bool("allow arguments", sh::bool_key(&config.allow_arguments, true), "ALLOW ARGUMENTS",
                "Whether the parent may pass arguments to the checks it runs. True (the default) because Icinga CheckCommands carry their "
                "thresholds as arguments; false runs only argument-less queries and aliases defined on the agent. Which queries the parent may "
                "run at all is the permission policy's job (/settings/permissions).")
      .add_bool("translate commands", sh::bool_key(&config.translation.builtin, true), "TRANSLATE ICINGA COMMANDS",
                "Whether the agent answers the Windows check commands of the Icinga Template Library under their Icinga names: "
                "`disk-windows`, `load-windows`, `memory-windows`, `swap-windows`, `service-windows`, `procs-windows`, `uptime-windows`, "
                "`users-windows`, `network-windows`, `perfmon-windows`, `update-windows`, `ping-windows` and the `nscp-local` commands. "
                "The master sends such a command with the variables the service set (`disk_win_warn`, `disk_win_path`, ...); the agent "
                "turns them into the matching query and its `-w` / `-c`, so a host that ran the Icinga 2 agent keeps its services "
                "unchanged. True (the default); false runs only `ifw-api` commands, the aliases under `commands` and queries called "
                "by their own name.")
      .add_string("tls version", sh::string_key(&config.tls_version, "1.2+"), "TLS VERSION",
                  "Which TLS versions the agent negotiates with its parent, in the same vocabulary as the other servers and clients: an exact "
                  "version (1.0, 1.1, 1.2, 1.3), a trailing + for that version or later, or `any`. The default, 1.2+, is what Icinga 2 accepts "
                  "out of the box.")
      .add_string("allowed ciphers", sh::string_key(&config.allowed_ciphers), "ALLOWED CIPHERS",
                  "OpenSSL cipher list for TLS 1.2 and earlier. Empty (the default) leaves the library's own selection in place. TLS 1.3 "
                  "suites are not affected by it.")
      .add_int("threads", sh::int_key(&config.threads, 4), "WORKER THREADS", "How many checks run at the same time.")
      .add_int("certificate request interval", sh::int_key(&connection.certificate_request_interval, 24 * 60 * 60), "CERTIFICATE REQUEST INTERVAL",
               "Seconds between requests for a renewed certificate on an open connection; one is also sent on every connect. The parent only "
               "issues a new certificate within 30 days of the current one expiring (or when its CA is newer than the agent's), so the default, "
               "a day like the Icinga agent's, renews in time on a connection that stays up for months. 0 asks only on connect.");

  settings.register_all();
  settings.notify();
  certificate_directory_ = config.certificate_directory;

  if (mode != NSCAPI::normalStart && mode != NSCAPI::reloadStart) return true;
  if (first.host.empty()) {
    if (!second.host.empty()) {
      NSC_LOG_ERROR("Icinga agent: `second parent host` is set but `parent host` is not under /settings/Icinga/agent: not connecting");
    } else {
      NSC_LOG_MESSAGE("Icinga agent: no parent host configured under /settings/Icinga/agent, not connecting");
    }
    return true;
  }
  connection.agent_version = std::string("NSClient++/") + STRPRODUCTVER;
  {
    const std::string error = icinga_agent::make_parent(first, "parent", connection);
    if (!error.empty()) {
      NSC_LOG_ERROR("Icinga agent: " + error);
      return true;
    }
    config.parents.push_back(connection);
  }
  if (second.host.empty() && second.endpoint.empty() && !second.fingerprint.empty()) {
    NSC_LOG_ERROR(
        "Icinga agent: `second parent fingerprint` is set but there is no second parent (no `second parent host` or `second parent "
        "endpoint`): the pin is not used");
  }
  if (!second.host.empty() || !second.endpoint.empty()) {
    const std::string error = icinga_agent::make_parent(second, "second parent", connection);
    if (!error.empty()) {
      NSC_LOG_ERROR("Icinga agent: " + error);
      return true;
    }
    if (connection.parent_endpoint == config.parents.front().parent_endpoint) {
      NSC_LOG_ERROR("Icinga agent: `second parent endpoint` is the same as `parent endpoint` ('" + connection.parent_endpoint +
                    "'): an Icinga endpoint is one parent. Clear the second parent, or name the other endpoint of the zone: not connecting");
      return true;
    }
    config.parents.push_back(connection);
  }
  {
    // Refuse a bad `tls version` or `allowed ciphers` here, once, rather than
    // on every reconnect attempt.
    try {
      const socket_helpers::connection_info::ssl_opts opts = icinga_agent::tls_options(config);
      asio::ssl::context probe(socket_helpers::tls_method_parser(opts.tls_version));
      std::list<std::string> errors;
      opts.configure_ssl_context(probe, errors);
      if (!errors.empty()) throw std::runtime_error(boost::algorithm::join(errors, "; "));
    } catch (const std::exception &e) {
      NSC_LOG_ERROR(std::string("Icinga agent: invalid TLS settings under /settings/Icinga/agent: ") + e.what() + ": not connecting");
      return true;
    }
  }
  if (config.threads < 1) config.threads = 1;
  try {
    agent_ = std::make_shared<icinga_agent::agent>(config, get_core(), get_id());
    agent_->start();
  } catch (const std::exception &e) {
    NSC_LOG_ERROR(std::string("Icinga agent: failed to start: ") + e.what());
    agent_.reset();
  }
  return true;
}

void IcingaAgent::prepareShutdown() {
  try {
    stop();
  } catch (...) {
    NSC_LOG_ERROR_EX("prepare_shutdown");
  }
}

bool IcingaAgent::unloadModule() {
  try {
    stop();
  } catch (...) {
    NSC_LOG_ERROR_EX("unload");
    return false;
  }
  return true;
}

bool IcingaAgent::commandLineExec(const int target_mode, const PB::Commands::ExecuteRequestMessage::Request &request,
                                  PB::Commands::ExecuteResponseMessage::Response *response, const PB::Commands::ExecuteRequestMessage &) {
  // Only what was sent to this module (`nscp icinga-agent ...`). An exec
  // offered to every module is somebody else's to answer.
  if (target_mode != NSCAPI::target_module) return false;
  if (request.arguments_size() > 0 && request.arguments(0) == "import") {
    return icinga_agent::run_import_command(get_core(), get_id(), certificate_directory_, request, response);
  }
  nscapi::protobuf::functions::set_response_bad(*response, "Usage: nscp icinga-agent import --help");
  return true;
}
