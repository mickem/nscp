// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "ncpa_controller.hpp"

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/host_name.hpp>
#include <boost/json.hpp>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <chrono>
#include <cstdlib>
#include <list>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <str/utf8.hpp>
#include <str/utils.hpp>
#include <str/xtos.hpp>
#include <utility>

namespace {
// Answered for a wrong or missing token, and for any request while no token is
// configured: one wording for all three, so a caller learns nothing about
// which it was. The log says which.
const char *const kBadCredentials = "Incorrect credentials given.";
const char *const kBlocked = "Too many failed authentication attempts, try again later.";
// What NCPA's /testconnect/ answers a token it does not accept with.
const char *const kBadToken = "Bad token.";

void answer_json(Mongoose::StreamResponse &response, const std::string &body) {
  response.setCodeOk();
  response.setHeader("Content-Type", "application/json");
  response.append(body);
}

std::string join_path(const std::vector<std::string> &path) { return "/api/" + boost::algorithm::join(path, "/"); }
}  // namespace

ncpa_controller::ncpa_controller(ncpa_config config, std::shared_ptr<ncpa_sources> sources, std::shared_ptr<ncpa_auth_state> auth,
                                 std::shared_ptr<ncpa_tree_state> tree)
    : RegexpController(""), config_(std::move(config)), sources_(std::move(sources)), auth_(std::move(auth)), tree_(std::move(tree)) {
  // system/node: NCPA's platform.node(). Read once; the controller is rebuilt
  // on every settings reload.
  try {
    host_name_ = boost::asio::ip::host_name();
  } catch (const std::exception &) {
    host_name_.clear();
  }
  {
    // The limiter outlives this controller (and its settings): only its
    // limits follow the new configuration, the record of who failed stays.
    const std::lock_guard<std::mutex> auth_lock(auth_->mutex);
    auth_->limiter.set_max_failures(config_.auth_max_failures);
    auth_->limiter.set_block_seconds(config_.auth_block_seconds);
  }

  // `/api`, `/api/` and `/api/<anything>`, but not `/apifoo`. The capture is
  // the raw, still percent-encoded path below /api, which is split before it
  // is decoded (see ncpa::split_path). NCPA accepts both verbs, with the
  // parameters in the query string or in a form body. Anything else is not
  // found, as in NCPA, but for /testconnect/, the connection test the XI
  // wizard starts with.
  addRoute("GET", "^/api(?:/(.*))?$", this, &ncpa_controller::api);
  addRoute("POST", "^/api(?:/(.*))?$", this, &ncpa_controller::api);
  addRoute("GET", "^/testconnect/?$", this, &ncpa_controller::testconnect);
  addRoute("POST", "^/testconnect/?$", this, &ncpa_controller::testconnect);
}

bool ncpa_controller::authenticate(const Mongoose::Request &request, const ncpa::form_vector &args, Mongoose::StreamResponse &response,
                                   const char *const refusal) {
  // `allowed hosts` is not checked here: the server refuses those peers as
  // it accepts them (NCPAServer's accept filter), before the handshake.
  const std::string &remote = request.getRemoteIp();
  const std::string given = ncpa::form_value(args, "token");
  // One step per address: the block check, the comparison and the count.
  // With several workers, parallel guesses from one host used to all pass
  // is_blocked() before any of them was counted, getting about twice the
  // documented number of tries per block. The step is serialised per address
  // (see ncpa_auth_state::verify_stripes), not for the listener: verifying a
  // hashed token is a PBKDF2 derivation, and under the one shared lock every
  // poll from every host queued behind every derivation. The shared lock is
  // taken only around the in-memory parts. The log line is only composed
  // under the locks and written after: logging goes through the core and
  // must not serialise every other request behind it.
  std::string failure;
  bool blocked = false;
  {
    const std::lock_guard<std::mutex> address_lock(auth_->verify_lock_for(remote));
    bool verify = false;
    {
      const std::lock_guard<std::mutex> auth_lock(auth_->mutex);
      if (auth_->limiter.is_blocked(remote)) {
        blocked = true;
        failure = "blocked after repeated failed tokens.";
      } else if (accepted_.contains(given)) {
        // A token accepted before: matched on its digest, so a poller pays
        // the derivation on its first request only.
        auth_->limiter.record_success(remote);
        return true;
      } else {
        verify = true;
      }
    }
    if (verify) {
      // The derivation, outside the shared lock.
      const ncpa::token_result result = ncpa::check_token(given, config_.token, config_.backup_token);
      const std::lock_guard<std::mutex> auth_lock(auth_->mutex);
      switch (result) {
        case ncpa::token_result::accepted:
          accepted_.remember(given);
          auth_->limiter.record_success(remote);
          return true;
        case ncpa::token_result::not_configured:
          // Not a guess, so it does not count towards the block: every
          // request fails the same way until the operator sets a token.
          failure = "no token is configured. Set 'token' under /settings/NCPA/server.";
          break;
        case ncpa::token_result::rejected:
          auth_->limiter.record_failure(remote);
          failure = (ncpa::form_has(args, "token") ? std::string("wrong token") : std::string("no token given")) + ".";
          break;
      }
    }
  }
  // Throttled: a host in `allowed hosts` looping wrong tokens would otherwise
  // write a line per request, and a blocked one faster still, since the
  // blocked path is the cheap one.
  std::size_t suppressed = 0;
  if (auth_->refusals.should_log(remote, suppressed)) {
    NSC_LOG_ERROR("NCPA: rejected request from " + remote + ": " + failure +
                  (suppressed == 0 ? std::string() : " " + str::xtos(suppressed) + " more refused since the last report, not logged."));
  }
  answer_json(response, ncpa::error_body(blocked ? kBlocked : refusal));
  return false;
}

void ncpa_controller::api(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  // Caught here rather than left to the HTTP layer: what it does with an
  // escaping exception goes through an error sink only the WEB server
  // installs, so without the WEB server it would be a bare 500 with nothing
  // in the log. The caller gets NCPA's error shape and no internals.
  try {
    handle(request, what, response);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("NCPA: request from " + request.getRemoteIp() + " failed: " + utf8::utf8_from_native(e.what()));
    answer_json(response, ncpa::error_body("Internal error, see the agent log."));
  } catch (...) {
    NSC_LOG_ERROR("NCPA: request from " + request.getRemoteIp() + " failed with an unknown exception");
    answer_json(response, ncpa::error_body("Internal error, see the agent log."));
  }
}

ncpa::form_vector ncpa_controller::request_args(Mongoose::Request &request) {
  // Query string first, then a form body: NCPA reads both (Flask's
  // request.values), and the first value of a key wins.
  ncpa::form_vector args = request.getVariablesVector();
  if (request.getMethod() == "POST") {
    const std::string content_type = boost::algorithm::to_lower_copy(request.readHeader("Content-Type"));
    if (content_type.empty() || boost::algorithm::starts_with(content_type, "application/x-www-form-urlencoded")) {
      const ncpa::form_vector body = Mongoose::Request::parseVariables(request.getData());
      args.insert(args.end(), body.begin(), body.end());
    }
  }
  return args;
}

void ncpa_controller::testconnect(Mongoose::Request &request, boost::smatch & /*what*/, Mongoose::StreamResponse &response) {
  // The same token check, rate limit and log as /api, answered in NCPA's
  // words: {"value": "Success."} or {"error": "Bad token."}.
  try {
    const ncpa::form_vector args = request_args(request);
    if (!authenticate(request, args, response, kBadToken)) return;
    answer_json(response, R"({"value":"Success."})");
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("NCPA: request from " + request.getRemoteIp() + " failed: " + utf8::utf8_from_native(e.what()));
    answer_json(response, ncpa::error_body("Internal error, see the agent log."));
  }
}

void ncpa_controller::handle(Mongoose::Request &request, const boost::smatch &what, Mongoose::StreamResponse &response) {
  const ncpa::form_vector args = request_args(request);
  if (!authenticate(request, args, response, kBadCredentials)) return;

  const std::vector<std::string> path = ncpa::split_path(what.size() > 1 ? what.str(1) : std::string());
  const bool check_mode = ncpa::is_truthy(ncpa::form_value(args, "check"));
  const std::string full_path = join_path(path);

  // Node names are matched as NCPA matches them, case and all; only
  // `plugins` was ever matched loosely here, and stays so.
  if (!path.empty() && boost::algorithm::to_lower_copy(path.front()) == "plugins") {
    plugins(path, args, check_mode, full_path, request.getRemoteIp(), response);
    return;
  }
  tree(path, args, check_mode, full_path, request.getRemoteIp(), response);
}

void ncpa_controller::tree(const std::vector<std::string> &path, const ncpa::form_vector &args, const bool check_mode, const std::string &full_path,
                           const std::string &remote, Mongoose::StreamResponse &response) {
  ncpa::walk_context ctx;
  ctx.opts.warning = ncpa::form_value(args, "warning");
  ctx.opts.critical = ncpa::form_value(args, "critical");
  ctx.opts.unit = ncpa::form_value(args, "unit");
  // The request's own `units` wins over the configured default, as in NCPA.
  ctx.opts.units = ncpa::form_has(args, "units") ? ncpa::form_value(args, "units") : config_.default_units;
  ctx.opts.aggregate = ncpa::form_value(args, "aggregate");
  ctx.opts.title = ncpa::form_value(args, "title");
  ctx.opts.perfdata_label = ncpa::form_value(args, "perfdata_label");
  ctx.opts.delta = ncpa::is_truthy(ncpa::form_value(args, "delta"));
  ctx.deltas = &tree_->deltas;
  // What keys the previous `delta` sample: the path and the caller, so two
  // pollers watching one counter do not consume each other's samples.
  ctx.accessor = boost::algorithm::join(path, "/");
  ctx.remote_addr = remote;

  // The tree is answered by the agent's own checks and facts (ncpa_nodes): a
  // check request hands its thresholds to the check that measures the node.
  ncpa::bound_check check;
  if (check_mode) {
    std::string error;
    if (!ncpa::bind_check(path, ctx.opts, check, error)) {
      answer_json(response, ncpa::check_body(3, error));
      return;
    }
  }
  ncpa::tree_sources src = tree_sources(args);
  src.path = path;
  src.units = ctx.opts.units;
  src.separator_token = boost::uuids::to_string(boost::uuids::random_generator()());
  ncpa::node_ptr root;
  int status = 0;
  if (path.empty()) {
    root = ncpa::build_root(src);
  } else {
    std::string error;
    const ncpa::node_ptr section = ncpa::build_section(path.front(), src, check_mode ? &check : nullptr, status, error);
    if (!error.empty()) {
      // A check that did not answer with its list: its module is not loaded,
      // or its collector is still warming up. A walk leaves that part out; a
      // check judged by it answers with the check's own message.
      NSC_DEBUG_MSG("NCPA: " + full_path + ": " + error);
      if (check_mode && !check.source.empty() && status == 3) {
        answer_json(response, ncpa::check_body(3, "UNKNOWN: " + error));
        return;
      }
    }
    root = std::make_shared<ncpa::parent_node>("root");
    if (section) std::static_pointer_cast<ncpa::parent_node>(root)->add(section);
  }

  std::string failed;
  std::vector<std::string> seen;
  const ncpa::node_ptr node = ncpa::resolve(root, path, failed, &seen);
  if (!node) {
    // The root built here holds the one section asked for: a top-level name
    // that is no section is held against all of them, as NCPA does.
    if (path.size() > 0 && failed == path.front() && seen.empty()) seen = ncpa::root_section_names();
    const std::string hint = ncpa::missing_node_hint(failed, seen);
    answer_json(response, check_mode ? ncpa::missing_node_check_body("node", failed, hint) : ncpa::missing_node_body(full_path, "node", failed, hint));
    return;
  }

  if (check_mode) {
    ctx.opts.status = status;
    const ncpa::check_result result = node->run_check(ctx, ncpa::render_options());
    answer_json(response, ncpa::check_body(result.returncode, result.stdout_text));
    return;
  }

  boost::json::object body = node->walk(ctx);
  if (path.empty()) {
    // The root lists the plugins node with the rest of the tree, where NCPA
    // has it: after interface.
    boost::json::array names;
    for (const std::string &name : exposed_plugins()) names.emplace_back(name);
    boost::json::object ordered;
    for (const std::string &name : ncpa::root_section_names()) {
      if (name == "plugins") {
        ordered["plugins"] = std::move(names);
        continue;
      }
      const auto it = body["root"].as_object().find(name);
      if (it != body["root"].as_object().end()) ordered[name] = std::move(it->value());
    }
    body["root"] = std::move(ordered);
  }
  answer_json(response, boost::json::serialize(body));
}

ncpa::tree_sources ncpa_controller::tree_sources(const ncpa::form_vector &args) const {
  ncpa::tree_sources src;
  // services and processes are filtered by the request's own parameters.
  src.params.assign(args.begin(), args.end());
  const std::shared_ptr<ncpa_sources> sources = sources_;
  src.run = [sources](const ncpa::query &q, std::string &message) {
    std::string perf;
    return sources->run_query(q.command, q.arguments, message, perf);
  };
  src.os = [sources]() {
    ncpa::os_facts os = ncpa::parse_os_facts(sources->get_facts("os"));
#ifdef WIN32
    // Set by Windows for every process, and what NCPA serves.
    const char *processor = std::getenv("PROCESSOR_IDENTIFIER");
    if (processor != nullptr) os.processor = processor;
#endif
    return os;
  };
  src.volumes = [sources]() { return ncpa::parse_volume_facts(sources->get_facts("storage.volumes")); };
  src.host_name = host_name_;
  src.options = config_.tree;
  src.now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
  return src;
}

std::vector<std::string> ncpa_controller::exposed_plugins() const {
  std::vector<std::string> names;
  for (const ncpa_sources::query_info &q : sources_->list_queries()) {
    if (config_.plugins.allows(q.name, q.module)) names.push_back(q.name);
  }
  std::sort(names.begin(), names.end());
  names.erase(std::unique(names.begin(), names.end()), names.end());
  return names;
}

void ncpa_controller::plugins(const std::vector<std::string> &path, const ncpa::form_vector &args, const bool check_mode, const std::string &full_path,
                              const std::string &remote, Mongoose::StreamResponse &response) {
  if (path.size() == 1) {
    // Listing the plugin directory is a walk even with check=1 set, as in NCPA.
    answer_json(response, ncpa::list_body("plugins", exposed_plugins()));
    return;
  }

  const std::string &name = path[1];
  // A query that is not exposed answers exactly like one that does not exist,
  // so the plugins node cannot be used to map what else is registered.
  ncpa_sources::query_info info;
  if (!sources_->describe_query(name, info) || !config_.plugins.allows(name, info.module)) {
    NSC_DEBUG_MSG("NCPA: " + remote + " asked for plugin '" + name + "', which is not registered or not exposed by 'plugins = " + config_.plugins.to_string() +
                  "'.");
    answer_json(response, check_mode ? ncpa::missing_node_check_body("plugin", name) : ncpa::missing_node_body(full_path, "plugin", name));
    return;
  }

  // The arguments are every `args=` value and then the path segments after
  // the name - NCPA's order - joined with spaces and split again (see
  // ncpa::split_args for why the second split is needed).
  std::vector<std::string> raw = ncpa::form_values(args, "args");
  raw.insert(raw.end(), path.begin() + 2, path.end());
  const std::vector<std::string> tokens = ncpa::split_args(boost::algorithm::join(raw, " "));
  const std::list<std::string> arguments(tokens.begin(), tokens.end());

  if (!arguments.empty() && !config_.allow_arguments) {
    NSC_LOG_WARNING("NCPA: refused plugin '" + name + "' from " + remote +
                    ": the request carried arguments and 'allow arguments' is false under /settings/NCPA/server.");
    answer_json(response, ncpa::check_body(3, "UNKNOWN: Arguments are not allowed (set 'allow arguments = true' under /settings/NCPA/server)."));
    return;
  }

  std::string message, perf;
  const int code = sources_->run_query(name, arguments, message, perf);
  answer_json(response, ncpa::check_body(code, ncpa::nagios_output(message, perf)));
}
