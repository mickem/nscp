// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "op5_client.hpp"

#include <bytes/base64.h>

#include <boost/algorithm/string/classification.hpp>
#include <boost/algorithm/string/split.hpp>
#include <boost/asio.hpp>
#include <boost/chrono/duration.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <boost/json.hpp>
#include <boost/optional.hpp>
#include <net/http/client.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <nscapi/protobuf/functions_status.hpp>
#include <str/format.hpp>
#include <str/utf8.hpp>
#include <str/utils.hpp>
#include <threads/guarded_thread.hpp>

namespace json = boost::json;

op5_client::op5_client(const nscapi::core_wrapper *core, int plugin_id, op5_config config)
    : core_(core), plugin_id_(plugin_id), config_(config), stop_thread_(false) {
  thread_ = threads::start_guarded_thread("op5 client", [this]() { this->thread_proc(); }, NSC_THREAD_REPORTER);
}

// Stop the worker before the members it dereferences go. stop() is otherwise
// only reached from Op5Client::unloadModule, so any path that destroyed the
// client without it (an unloadModule that threw, static teardown at DLL unload
// when the core never called NSUnloadModule, the test fixture) destroyed a
// joinable boost::thread: with the project's Boost defaults that detaches it,
// and thread_proc went on locking mutex_ and reading config_ inside freed
// memory. Idempotent: a second call after unloadModule finds no thread.
op5_client::~op5_client() {
  try {
    stop();
  } catch (...) {
    // Nothing a destructor can do about a failed join.
  }
}

#define HTTP_HDR_AUTH "Authorization"
#define HTTP_HDR_AUTH_BASIC "Basic "

static inline bool is_2xx(const http::response &r) { return r.status_code_ >= 200 && r.status_code_ <= 299; }
static inline bool is_404(const http::response &r) { return r.status_code_ == 404; }
static inline std::string get_error(const http::response &r) {
  if (r.status_code_ == 0) return "Failed to connect to host";
  return str::xtos(r.status_code_) + ": " + r.payload_;
}

static std::string encode_b64(const std::string &input) {
  const size_t req = b64::b64_encode(input.c_str(), input.size(), nullptr, 0);
  std::string result(req, '\0');
  const size_t actual = b64::b64_encode(input.c_str(), input.size(), &result[0], req);
  result.resize(actual);
  return result;
}

// The address to register this host under. Never throws: a host name that
// does not resolve (common in containers) used to throw out of the worker's
// first step and leave the module submitting nothing. Loopback addresses are
// skipped - Debian maps the host name to 127.0.1.1 in /etc/hosts, which is
// useless to the monitor - and the host name itself, which Nagios accepts as
// an address, is the fallback.
std::string get_my_ip() {
  boost::asio::io_context io_service;
  tcp::resolver resolver(io_service);

  std::string h = boost::asio::ip::host_name();
  boost::optional<std::string> firstv4;
  boost::optional<std::string> firstv6;

  boost::system::error_code ec;
  auto endpoints = resolver.resolve(h, "", ec);
  if (ec) {
    return h;
  }

  for (const auto &entry : endpoints) {
    if (entry.endpoint().address().is_loopback()) {
      continue;
    }
    if (entry.endpoint().address().is_v6()) {
      if (!firstv6) {
        firstv6 = entry.endpoint().address().to_string();
      }
    } else {
      if (!firstv4) {
        firstv4 = entry.endpoint().address().to_string();
      }
    }
  }
  if (firstv4) {
    return firstv4.value();
  } else if (firstv6) {
    return firstv6.value();
  }
  return h;
}

http::response op5_client::do_call(const char *verb, const std::string &url, const std::string &payload) {
  std::string base_url;
  std::string auth_header;
  std::string tls_version;
  std::string verify_mode;
  std::string ca;
  {
    boost::unique_lock<boost::timed_mutex> lock(mutex_, boost::defer_lock);
    lock.try_lock_for(boost::chrono::seconds(5));
    if (!lock.owns_lock()) {
      NSC_LOG_ERROR("Failed to read config");
      return http::response();
    }
    base_url = config_.url;
    tls_version = config_.tls_version;
    verify_mode = config_.verify_mode;
    ca = config_.ca;
    const std::string uid = config_.username + ":" + config_.password;
    auth_header = std::string(HTTP_HDR_AUTH_BASIC) + encode_b64(uid);
  }
  const std::string full_url = base_url + url;
  NSC_TRACE_ENABLED() {
    NSC_TRACE_MSG(std::string(verb) + ": " + full_url);
    // Never log the Authorization header value - it is base64(user:password) and trivially reversible.
    NSC_TRACE_MSG(std::string(HTTP_HDR_AUTH) + "=" + std::string(HTTP_HDR_AUTH_BASIC) + "<redacted>");
    if (!payload.empty()) {
      NSC_TRACE_MSG(payload);
    }
  }
  try {
    const http::parsed_url parsed = http::parse_url(full_url);
    http::http_client_options opts(parsed.protocol, tls_version, verify_mode, ca);
    http::request rq(verb, parsed.host, parsed.path, payload);
    rq.add_header(HTTP_HDR_AUTH, auth_header);
    rq.add_header("Accept", "application/json");
    rq.add_header("Content-type", "application/json");
    if (!payload.empty()) {
      rq.add_header("Content-Length", str::xtos(payload.size()));
    }
    http::simple_client c(opts);
    const http::response ret = c.fetch(parsed.host, parsed.port, rq);
    NSC_TRACE_ENABLED() {
      NSC_TRACE_MSG(str::xtos(ret.status_code_) + ": " + ret.payload_);
      NSC_TRACE_MSG("------------------------");
    }
    return ret;
  } catch (const socket_helpers::socket_exception &e) {
    NSC_LOG_ERROR("HTTP call to " + full_url + " failed: " + e.reason());
    return http::response();
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("HTTP call to " + full_url + " failed: " + utf8::utf8_from_native(e.what()));
    return http::response();
  }
}

bool op5_client::has_host(std::string host) {
  const http::response response = do_call("GET", "/api/filter/query?query=[hosts]%20name=\"" + host + "\"", "");
  if (!is_2xx(response)) {
    NSC_LOG_ERROR("Failed to check host: " + host + ": " + get_error(response));
    return false;
  }

  try {
    auto root = json::parse(response.payload_);
    return root.as_array().size() > 0;
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("Failed to parse response: " + utf8::utf8_from_native(e.what()));
    return false;
  }
  return false;
}

std::pair<bool, bool> op5_client::has_service(std::string service, std::string host, std::string &hosts_string) {
  const http::response response = do_call("GET", "/api/config/service/" + service, "");

  if (is_404(response)) {
    return std::pair<bool, bool>(false, false);
  }
  if (!is_2xx(response)) {
    NSC_LOG_ERROR("Failed to check host: " + service + ": " + get_error(response));
    return std::pair<bool, bool>(false, false);
  }

  try {
    auto root = json::parse(response.payload_).as_object();
    std::vector<std::string> hosts;
    hosts_string = root["host_name"].as_string().c_str();
    boost::split(hosts, hosts_string, boost::is_any_of(", "), boost::token_compress_on);
    if (std::find(hosts.begin(), hosts.end(), host) == hosts.end()) {
      return std::pair<bool, bool>(true, false);
    } else {
      return std::pair<bool, bool>(true, true);
    }
  } catch (const std::exception &) {
    NSC_LOG_ERROR("Failed to parse response: " + response.payload_);
    return std::pair<bool, bool>(false, false);
  }
}

bool op5_client::add_host(std::string host, std::string hostgroups, std::string contactgroups) {
  json::object req;
  req["alias"] = host;
  req["host_name"] = host;
  req["address"] = get_my_ip();
  req["active_checks_enabled"] = 0;
  if (!hostgroups.empty()) {
    req["hostgroups"] = hostgroups;
  }
  if (!contactgroups.empty()) {
    req["contact_groups"] = contactgroups;
  }

  const http::response response = do_call("POST", "/api/config/host", json::serialize(req));

  if (!is_2xx(response)) {
    NSC_LOG_ERROR("Failed to add host: " + host + ": " + get_error(response));
    return false;
  }
  return true;
}

bool op5_client::remove_host(std::string host) {
  const http::response response = do_call("DELETE", "/api/config/host/" + host, "");

  if (!is_2xx(response)) {
    NSC_LOG_ERROR("Failed to delete host: " + host + ": " + get_error(response));
    return false;
  }
  return true;
}

bool op5_client::save_config() {
  const http::response response = do_call("POST", "/api/config/change", "");

  if (!is_2xx(response)) {
    NSC_LOG_ERROR("Failed to save configuration: " + get_error(response));
    return false;
  }
  return true;
}

bool op5_client::send_host_check(std::string host, int status_code, std::string msg, std::string &status, bool create_if_missing) {
  json::object req;
  req["host_name"] = host;
  req["status_code"] = status_code;
  req["plugin_output"] = msg;

  const http::response response = do_call("POST", "/api/command/PROCESS_HOST_CHECK_RESULT", json::serialize(req));

  if (!is_2xx(response)) {
    status = "Failed to submit host check to " + host + ": " + get_error(response);
    return false;
  }
  status = "Submitted host status to " + host;
  return true;
}

bool op5_client::send_service_check(std::string host, std::string service, int status_code, std::string msg, std::string &status, bool create_if_missing) {
  json::object req;
  req["host_name"] = host;
  req["service_description"] = service;
  req["status_code"] = status_code;
  req["plugin_output"] = msg;

  const http::response response = do_call("POST", "/api/command/PROCESS_SERVICE_CHECK_RESULT", json::serialize(req));

  if (is_404(response)) {
    if (create_if_missing) {
      add_service(host, service);
      save_config();
      return send_service_check(host, service, status_code, msg, status, false);
    }
    status = "Service " + service + " does not exist on " + host;
    return false;
  }
  if (!is_2xx(response)) {
    status = "Failed to submit " + service + " result: " + host + ": " + get_error(response);
    return false;
  }
  status = "Submitted " + service + " to " + host;
  return true;
}

bool op5_client::add_service(std::string host, std::string service) {
  json::object req;
  req["service_description"] = service;
  req["host_name"] = host;
  req["check_command"] = "bizproc_pas";
  req["active_checks_enabled"] = 0;
  req["freshness_threshold"] = 600;

  const http::response response = do_call("POST", "/api/config/service", json::serialize(req));

  if (!is_2xx(response)) {
    NSC_LOG_ERROR("Failed to add service " + service + " to " + host + ": " + get_error(response));
    return false;
  }
  return true;
}

bool op5_client::add_host_to_service(std::string service, std::string host, std::string &hosts_string) {
  json::object req;
  if (hosts_string.length() > 0) {
    hosts_string += "," + host;
  } else {
    hosts_string = host;
  }
  req["host_name"] = host;

  const http::response response = do_call("PATCH", "/api/config/service/" + service, json::serialize(req));

  if (!is_2xx(response)) {
    NSC_LOG_ERROR("Failed to add service " + service + " to " + host + ": " + get_error(response));
    return false;
  }
  return true;
}

void op5_client::register_host(std::string host, std::string hostgroups, std::string contactgroups) {
  if (!has_host(host)) {
    NSC_TRACE_MSG("Adding host");
    add_host(host, hostgroups, contactgroups);
    NSC_TRACE_MSG("Saving config");
    save_config();
  }
}

void op5_client::deregister_host(std::string host) {
  if (has_host(host)) {
    NSC_TRACE_MSG("Removing host");
    remove_host(host);
    NSC_TRACE_MSG("Saving config");
    save_config();
  }
}

void op5_client::add_check(std::string key, std::string arg) {
  try {
    boost::unique_lock<boost::timed_mutex> lock(mutex_, boost::defer_lock);
    lock.try_lock_for(boost::chrono::seconds(5));
    if (!lock.owns_lock()) {
      NSC_LOG_ERROR("Failed to add check: " + key);
      return;
    }
    config_.checks[key] = arg;
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add check: " + key, e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add check: " + key);
  }
}

void op5_client::stop() {
  if (thread_) {
    stop_thread_ = true;
    thread_->interrupt();
    thread_->join();
  }
  thread_.reset();
}

void op5_client::thread_proc() {
  std::string hostname, hostgroups, contactgroups;
  bool deregister = false;
  unsigned long long interval = 3600;
  {
    // A duration on the steady clock, here and at every other timed lock in
    // this file: the absolute deadline these used to take was on the wall
    // clock, so a clock step backwards made the lock wait for the length of
    // the step - and stop(), joining this thread, waited with it.
    boost::unique_lock<boost::timed_mutex> lock(mutex_, boost::defer_lock);
    lock.try_lock_for(boost::chrono::seconds(5));
    if (!lock.owns_lock()) {
      NSC_LOG_ERROR("Failed to start thread");
      return;
    }
    hostname = config_.hostname;
    hostgroups = config_.hostgroups;
    contactgroups = config_.contactgroups;
    deregister = config_.deregister;
    interval = config_.interval;
  }
  // Outside the loop's try: a throw here used to end the worker before the
  // first result was sent. Registering is best effort - the results below are
  // still worth submitting to a monitor that already knows the host.
  try {
    register_host(hostname, hostgroups, contactgroups);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to register host " + hostname + ": ", e);
  }

  while (true) {
    try {
      NSC_TRACE_MSG("Running op5 checks...");
      std::string status;
      if (!send_a_check("host_check", NSCAPI::query_return_codes::returnOK, "OK", status)) {
        NSC_LOG_ERROR("Failed to submit host ok status: " + status);
      }

      op5_config::check_map copy;
      // Skip this round's checks (copy stays empty) when the config cannot be
      // read, but still fall through to the stop check and the sleep below. A
      // `continue` here jumped past both, and while the lock stayed
      // unobtainable (a stuck logger, say) the thread hot-looped re-sending
      // the host check, with nothing for stop() to interrupt: a timed lock is
      // not an interruption point, so join() waited until the lock came back.
      {
        boost::unique_lock<boost::timed_mutex> lock(mutex_, boost::defer_lock);
        lock.try_lock_for(boost::chrono::seconds(5));
        if (lock.owns_lock()) {
          interval = config_.interval;
          copy = config_.checks;
        } else {
          NSC_LOG_ERROR("Failed to run checks");
        }
      }
      std::string response;
      nscapi::core_helper ch(get_core(), get_id());
      for (op5_config::check_map::value_type &v : copy) {
        std::string command;
        std::string alias = v.second;
        std::list<std::string> arguments;
        str::utils::parse_command(alias, command, arguments);

        if (ch.simple_query(command, arguments, response)) {
          PB::Commands::QueryResponseMessage resp_msg;
          resp_msg.ParseFromString(response);
          for (const PB::Commands::QueryResponseMessage::Response &p : resp_msg.payload()) {
            std::string message = nscapi::protobuf::functions::query_data_to_nagios_string(p, nscapi::protobuf::functions::no_truncation);
            int result = nscapi::protobuf::functions::gbp_to_nagios_status(p.result());
            std::string check_status;
            if (!send_a_check(v.first, result, message, check_status)) {
              NSC_LOG_ERROR("Failed to submit " + v.first + " result: " + check_status);
            }
          }
        } else {
          std::string check_status;
          if (!send_a_check(v.first, NSCAPI::query_return_codes::returnUNKNOWN, "Failed to execute command: " + command, check_status)) {
            NSC_LOG_ERROR("Failed to submit " + v.first + " result: " + check_status);
          }
        }
      }
    } catch (const std::exception &e) {
      NSC_LOG_ERROR_EXR("Failed to submit data: ", e);
    }
    if (stop_thread_) {
      if (deregister) {
        deregister_host(hostname);
      }
      return;
    }
    try {
      boost::this_thread::sleep(boost::posix_time::seconds(interval));
    } catch (const boost::thread_interrupted &) {
      if (stop_thread_) {
        if (deregister) {
          deregister_host(hostname);
        }
        return;
      }
    }
  }
}

bool op5_client::send_a_check(const std::string &alias, int result, std::string message, std::string &status) {
  std::string hostname;
  {
    boost::unique_lock<boost::timed_mutex> lock(mutex_, boost::defer_lock);
    lock.try_lock_for(boost::chrono::seconds(5));
    if (!lock.owns_lock()) {
      status = "failed to fetch host name";
      return false;
    }
    hostname = config_.hostname;
  }

  if (alias == "host_check" || alias.empty()) {
    return send_host_check(hostname, result, message, status);
  } else {
    return send_service_check(hostname, alias, result, message, status);
  }
}
