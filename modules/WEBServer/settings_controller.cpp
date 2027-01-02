// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "settings_controller.hpp"

#include <Helpers.h>

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <boost/json.hpp>
#include <boost/regex.hpp>
#include <nscapi/protobuf/settings.hpp>
#include <str/utf8.hpp>
#include <utility>
#include <vector>

namespace json = boost::json;

namespace {
// The settings path a route captured. Neither HTTP backend decodes the request
// target, so the capture holds what the client sent: a section with a space
// arrives as /settings/external%20scripts/alias and matched nothing in the
// store. Decoded as a path, not as a form: '+' stays '+'. Only the settings
// routes decode, since a settings path is data the store looks up, while other
// routes (static files, scripts) have their own rules about what a path may hold.
//
// Decoding is also the one way bytes a JSON body could never carry reach the
// store: %FF is not UTF-8, which a protobuf string field refuses (the core then
// reads a truncated request), and %00 or %0A is no part of any section name.
// Those are answered 400 here instead of travelling on.
bool settings_path(const boost::smatch &what, std::string &path, Mongoose::StreamResponse &response) {
  path = Mongoose::Helpers::url_decode(what.str(1), false);
  const bool has_control = std::any_of(path.begin(), path.end(), [](const char c) {
    const auto u = static_cast<unsigned char>(c);
    return u < 0x20 || u == 0x7f;
  });
  if (has_control || !utf8::is_valid(path)) {
    response.setCodeBadRequest("Invalid settings path: not UTF-8, or it holds a control character");
    return false;
  }
  return true;
}
}  // namespace

settings_controller::settings_controller(const int version, std::shared_ptr<session_manager_interface> session, const nscapi::core_wrapper *core,
                                         unsigned int plugin_id)
    : RegexpController(version == 1 ? "/api/v1/settings" : "/api/v2/settings"), session(std::move(session)), core(core), plugin_id(plugin_id) {
  addRoute("GET", "/descriptions(.*)$", this, &settings_controller::get_desc);
  addRoute("POST", "/command$", this, &settings_controller::command);
  addRoute("GET", "/status$", this, &settings_controller::status);
  addRoute("GET", "/diff$", this, &settings_controller::diff);
  addRoute("GET", "/problems$", this, &settings_controller::problems);
  addRoute("GET", "(.*)$", this, &settings_controller::get);
  addRoute("PUT", "(.*)$", this, &settings_controller::put);
  addRoute("DELETE", "(.*)$", this, &settings_controller::del);
}

void settings_controller::get(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("settings.get", request, response)) return;

  if (!validate_arguments(1, what, response)) {
    return;
  }

  std::string path;
  if (!settings_path(what, path, response)) return;

  PB::Settings::SettingsRequestMessage rm;
  PB::Settings::SettingsRequestMessage::Request *payload = rm.add_payload();
  payload->mutable_query()->mutable_node()->set_path(path);
  payload->mutable_query()->set_recursive(true);
  payload->mutable_query()->set_include_keys(true);
  // REST read: mask values for keys registered sensitive, matching /diff.
  payload->mutable_query()->set_redact_sensitive(true);
  payload->set_plugin_id(plugin_id);

  std::string str_response;
  core->settings_query(rm.SerializeAsString(), str_response);
  PB::Settings::SettingsResponseMessage pb_response;
  pb_response.ParseFromString(str_response);

  if (pb_response.payload_size() != 1) {
    response.setCodeServerError("Failed to fetch keys");
    return;
  }

  const PB::Settings::SettingsResponseMessage::Response rKeys = pb_response.payload(0);
  if (!rKeys.has_query()) {
    response.setCodeServerError("Key not found: " + path);
    return;
  }

  json::array node;
  for (const PB::Settings::Node &s : rKeys.query().nodes()) {
    json::object rs;
    rs["path"] = s.path();
    rs["key"] = s.key();
    rs["value"] = s.value();
    node.push_back(rs);
  }

  response.append(json::serialize(node));
}

void settings_controller::get_desc(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("settings.get", request, response)) return;

  if (!validate_arguments(1, what, response)) {
    return;
  }

  std::string path;
  if (!settings_path(what, path, response)) return;

  PB::Settings::SettingsRequestMessage rm_fetch_paths;
  PB::Settings::SettingsRequestMessage::Request *payload_1 = rm_fetch_paths.add_payload();
  payload_1->mutable_inventory()->mutable_node()->set_path(path);
  payload_1->mutable_inventory()->set_recursive_fetch(request.get_bool("recursive", true));
  payload_1->mutable_inventory()->set_fetch_paths(true);
  payload_1->mutable_inventory()->set_fetch_keys(true);
  payload_1->mutable_inventory()->set_fetch_samples(request.get_bool("samples", false));
  payload_1->mutable_inventory()->set_redact_sensitive(true);
  payload_1->set_plugin_id(plugin_id);

  std::string str_response_1;
  core->settings_query(rm_fetch_paths.SerializeAsString(), str_response_1);
  PB::Settings::SettingsResponseMessage pb_response_1;
  pb_response_1.ParseFromString(str_response_1);

  if (pb_response_1.payload_size() != 1) {
    response.setCodeServerError("Failed to fetch keys");
    return;
  }

  const PB::Settings::SettingsResponseMessage::Response rKeys_1 = pb_response_1.payload(0);
  if (rKeys_1.inventory_size() == 0) {
    response.setCodeNotFound("Key not found: " + path);
    return;
  }
  typedef std::map<std::string, std::string> values_type;
  values_type values;

  if (true) {
    PB::Settings::SettingsRequestMessage rm_fetch_keys;
    PB::Settings::SettingsRequestMessage::Request *payload_2 = rm_fetch_keys.add_payload();
    payload_2->mutable_query()->mutable_node()->set_path(path);
    payload_2->mutable_query()->set_recursive(true);
    payload_2->mutable_query()->set_include_keys(true);
    payload_2->mutable_query()->set_redact_sensitive(true);
    payload_2->set_plugin_id(plugin_id);

    std::string str_response_2;
    core->settings_query(rm_fetch_keys.SerializeAsString(), str_response_2);
    PB::Settings::SettingsResponseMessage pb_response_2;
    pb_response_2.ParseFromString(str_response_2);

    if (pb_response_2.payload_size() != 1) {
      response.setCodeServerError("Failed to fetch keys");
      return;
    }

    const PB::Settings::SettingsResponseMessage::Response rKeys_2 = pb_response_2.payload(0);
    if (!rKeys_2.has_query()) {
      response.setCodeNotFound("Key not found: " + path);
      return;
    }

    for (const PB::Settings::Node &s : rKeys_2.query().nodes()) {
      if (!s.value().empty()) {
        values[s.path() + "$$$" + s.key()] = s.value();
      }
    }
  }

  json::array node;
  for (const PB::Settings::SettingsResponseMessage::Response::Inventory &s : rKeys_1.inventory()) {
    json::object rs;
    rs["path"] = s.node().path();
    rs["key"] = s.node().key();
    if (!s.info().overridden_by().empty()) {
      // The environment variable the value comes from, when one overrides the
      // store: such a key cannot be changed here. It need not be in the store
      // at all, so the listing above may not have it; the inventory read it
      // by name.
      rs["value"] = s.node().value();
      rs["overridden_by"] = s.info().overridden_by();
    } else if (values.size() > 0) {
      values_type::const_iterator cit = values.find(s.node().path() + "$$$" + s.node().key());
      if (cit != values.end()) {
        rs["value"] = cit->second;
      } else {
        rs["value"] = s.info().default_value();
      }
    }
    rs["type"] = s.info().type();
    rs["title"] = s.info().title();
    rs["icon"] = s.info().icon();
    rs["description"] = s.info().description();
    rs["is_advanced_key"] = s.info().advanced();
    rs["is_sample_key"] = s.info().sample();
    rs["is_template_key"] = s.info().is_template();
    rs["is_object"] = s.info().subkey();
    rs["sample_usage"] = s.info().sample_usage();
    rs["default_value"] = s.info().default_value();

    json::array plugins;
    for (const ::std::string &p : s.info().plugin()) {
      plugins.push_back(json::value(p));
    }
    rs["plugins"] = plugins;

    node.push_back(rs);
  }

  response.append(json::serialize(node));
}

namespace {
// `mode` controls what an "empty value" means when the request leaves it out:
//   - update: leaving value empty maps to "remove this key" (the settings core
//             treats an empty value as the key not being set). Callers that
//             want to write an empty string explicitly can do so.
//   - remove: value is ignored - we always send empty so the core deletes.
enum class write_mode { update, remove };

// Translate one JSON object into one Update payload on `srm`. Returns true
// when the entry is well-formed; on failure the caller has already written
// an error to `response`.
bool append_settings_entry(const json::object &o, const std::string &default_path, write_mode mode, PB::Settings::SettingsRequestMessage &srm,
                           Mongoose::StreamResponse &response) {
  std::string current_path;
  if (auto *p = o.if_contains("path")) {
    if (auto *s = p->if_string()) current_path.assign(s->c_str(), s->size());
  }
  if (current_path.empty()) current_path = default_path;

  std::string key;
  if (auto *k = o.if_contains("key")) {
    if (auto *s = k->if_string()) key.assign(s->c_str(), s->size());
  }
  // `key` is optional for DELETE (empty key means "remove the whole path"),
  // and required for any update because the update payload otherwise
  // implicitly removes a path the caller did not name.
  if (mode == write_mode::update && key.empty()) {
    response.setCodeBadRequest("Key is required");
    return false;
  }
  // Same safety net as the query-string DELETE path: reject "delete with no
  // target" so a stray empty entry in a batch does not silently fail (or,
  // worse, ask the core to drop the root).
  if (mode == write_mode::remove && current_path.empty() && key.empty()) {
    response.setCodeBadRequest("DELETE entry requires either a path or a key");
    return false;
  }

  std::string value;
  if (mode == write_mode::update) {
    if (auto *v = o.if_contains("value")) {
      if (auto *s = v->if_string()) value.assign(s->c_str(), s->size());
    }
  }

  PB::Settings::SettingsRequestMessage::Request *payload = srm.add_payload();
  PB::Settings::Node *node = payload->mutable_update()->mutable_node();
  node->set_path(current_path);
  node->set_key(key);
  node->set_value(value);
  return true;
}

// Drives the JSON body parsing for both PUT and DELETE - the only difference
// between the two is how the absence of a value/key field is interpreted.
bool process_settings_payload(const json::value &root, const std::string &default_path, write_mode mode, int &count_out,
                              PB::Settings::SettingsRequestMessage &srm, Mongoose::StreamResponse &response) {
  count_out = 0;
  if (root.is_array()) {
    for (const auto &v : root.as_array()) {
      if (!v.is_object()) {
        response.setCodeBadRequest("Expected an object in the array");
        return false;
      }
      if (!append_settings_entry(v.as_object(), default_path, mode, srm, response)) return false;
      ++count_out;
    }
  } else if (root.is_object()) {
    if (!append_settings_entry(root.as_object(), default_path, mode, srm, response)) return false;
    ++count_out;
  } else {
    response.setCodeBadRequest("Expected an object or an array of objects");
    return false;
  }
  return true;
}
}  // namespace

namespace {
// Send updates to the core and see that every one of them was made; answers
// with the reason and returns false otherwise.
//
// The core reports a write that failed as a message on a result that still
// says OK (settings_query_handler::parse), so the message is what tells a
// failure from a success.
bool apply_updates(const nscapi::core_wrapper *core, const PB::Settings::SettingsRequestMessage &request, Mongoose::StreamResponse &response) {
  if (request.payload_size() == 0) return true;
  std::string str_response;
  core->settings_query(request.SerializeAsString(), str_response);
  PB::Settings::SettingsResponseMessage pb_response;
  if (!pb_response.ParseFromString(str_response) || pb_response.payload_size() != request.payload_size()) {
    response.setCodeServerError("Failed to update the settings");
    return false;
  }
  for (const PB::Settings::SettingsResponseMessage::Response &r : pb_response.payload()) {
    if (r.result().code() != PB::Common::Result_StatusCodeType_STATUS_OK || !r.result().message().empty()) {
      response.setCodeServerError(r.result().message().empty() ? "Failed to update the settings" : r.result().message());
      return false;
    }
  }
  return true;
}
}  // namespace

void settings_controller::put(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("settings.put", request, response)) return;
  if (!validate_arguments(1, what, response)) {
    return;
  }
  std::string path;
  if (!settings_path(what, path, response)) return;

  try {
    auto root = json::parse(request.getData());
    PB::Settings::SettingsRequestMessage srm;

    int keys = 0;
    if (!process_settings_payload(root, path, write_mode::update, keys, srm, response)) {
      return;
    }

    if (!apply_updates(core, srm, response)) return;

    json::object node;
    node["status"] = "success";
    node["keys"] = keys;
    response.append(json::serialize(node));

  } catch (const std::exception &e) {
    NSC_LOG_ERROR("Failed to parse JSON: " + std::string(e.what()));
    response.setCodeBadRequest("Problems parsing JSON");
  }
}

namespace {
// Result of expanding a single user-supplied "remove this path" entry into
// the concrete keys/paths that have to be deleted. The settings core's
// remove_path is non-recursive (it only drops the section that exactly
// matches the path) which is why a plain `DELETE /api/v2/settings/foo`
// otherwise leaves keys under `foo/bar` orphaned.
struct delete_target {
  std::string path;
  std::string key;  // empty means "remove the path itself"
};

// Issue a single recursive query against the settings core. `include_keys`
// flips between "list every key in the subtree" and "list every sub-path".
bool query_subtree(const nscapi::core_wrapper *core, unsigned int plugin_id, const std::string &path, bool include_keys, std::vector<PB::Settings::Node> &out) {
  PB::Settings::SettingsRequestMessage rm;
  auto *payload = rm.add_payload();
  payload->mutable_query()->mutable_node()->set_path(path);
  payload->mutable_query()->set_recursive(true);
  payload->mutable_query()->set_include_keys(include_keys);
  payload->set_plugin_id(plugin_id);

  std::string raw;
  if (!core->settings_query(rm.SerializeAsString(), raw)) return false;
  PB::Settings::SettingsResponseMessage pb;
  if (!pb.ParseFromString(raw)) return false;
  if (pb.payload_size() != 1 || !pb.payload(0).has_query()) return false;
  for (const auto &n : pb.payload(0).query().nodes()) out.push_back(n);
  return true;
}

// Expand a path-level delete (key is empty) into the full set of leaf-level
// removals the core can actually carry out. Two queries are required because
// recurse_find emits keys *or* paths but never both:
//   - include_keys=true  -> every (path, key) tuple in the subtree
//   - include_keys=false -> every sub-path under the base
// Sub-paths come back deepest-first so that when the core later flushes the
// delete cache the parent does not get re-created by a child save.
void expand_recursive_path_delete(const nscapi::core_wrapper *core, unsigned int plugin_id, const std::string &path, std::vector<delete_target> &out) {
  std::vector<PB::Settings::Node> keys;
  query_subtree(core, plugin_id, path, /*include_keys=*/true, keys);
  for (const auto &n : keys) {
    if (!n.key().empty()) out.push_back({n.path(), n.key()});
  }

  std::vector<PB::Settings::Node> paths;
  query_subtree(core, plugin_id, path, /*include_keys=*/false, paths);
  // Deepest-first - more slashes => deeper. Stable sort keeps query order
  // for ties, which matters for tests that snapshot the request stream.
  std::stable_sort(paths.begin(), paths.end(), [](const PB::Settings::Node &a, const PB::Settings::Node &b) {
    return std::count(a.path().begin(), a.path().end(), '/') > std::count(b.path().begin(), b.path().end(), '/');
  });
  for (const auto &n : paths) {
    out.push_back({n.path(), ""});
  }
  out.push_back({path, ""});
}

void emit_target(const delete_target &t, PB::Settings::SettingsRequestMessage &srm) {
  PB::Settings::SettingsRequestMessage::Request *payload = srm.add_payload();
  PB::Settings::Node *node = payload->mutable_update()->mutable_node();
  node->set_path(t.path);
  node->set_key(t.key);
  // Value left empty - the core treats an empty value as "remove".
}
}  // namespace

// DELETE /api/vN/settings/<path>
//   Form A: query-string driven       -> ?key=<name>             (remove key)
//                                     -> (no key)                 (remove path)
//   Form B: single-object body        -> {"key":"…"} optionally with "path"
//   Form C: array body for batch      -> [{"path":"…","key":"…"}, …]
//
// All three drop down to the same parse_update path inside the core: an
// empty value plus a non-empty key removes the key; an empty key removes the
// entire path. We never let "delete without a key" happen by accident -
// callers must POST an array entry without a key, or omit `?key=` AND send
// no body at all, before we will remove a path.
//
// Path-level deletes are recursive by default: every key in every sub-path
// under the target is removed, then every sub-path itself, then the target.
// Pass `?recursive=false` to keep the legacy "drop only this section's
// direct keys" behaviour.
void settings_controller::del(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("settings.delete", request, response)) return;
  if (!validate_arguments(1, what, response)) {
    return;
  }
  std::string path;
  if (!settings_path(what, path, response)) return;
  const std::string body = request.getData();
  const bool recursive = request.get_bool("recursive", true);

  // Step 1: collect the user's request as a flat list of targets. Body
  // shapes (single object / array) and the query-string shape both end up
  // here so step 2 can treat them uniformly.
  std::vector<delete_target> targets;
  if (body.empty()) {
    const std::string key = request.get("key", "");
    if (path.empty() && key.empty()) {
      response.setCodeBadRequest("DELETE requires a path; pass ?key= to remove a single key");
      return;
    }
    targets.push_back({path, key});
  } else {
    try {
      auto root = json::parse(body);
      // Reuse the PUT/array parsing by funnelling through a temporary
      // request so we get the same validation errors. The result message
      // only carries the (path, key) tuples - the empty value the helper
      // sets is exactly what we want for delete.
      PB::Settings::SettingsRequestMessage tmp;
      int count = 0;
      if (!process_settings_payload(root, path, write_mode::remove, count, tmp, response)) {
        return;
      }
      targets.reserve(static_cast<std::size_t>(count));
      for (const auto &p : tmp.payload()) {
        targets.push_back({p.update().node().path(), p.update().node().key()});
      }
    } catch (const std::exception &e) {
      NSC_LOG_ERROR("Failed to parse JSON: " + std::string(e.what()));
      response.setCodeBadRequest("Problems parsing JSON");
      return;
    }
  }

  // Step 2: turn the user-facing targets into the concrete payload list
  // the core will execute. Path-level entries (empty key) get expanded into
  // every key + sub-path beneath them when recursion is on.
  PB::Settings::SettingsRequestMessage srm;
  std::vector<delete_target> expanded;
  for (const delete_target &t : targets) {
    if (t.key.empty() && recursive && !t.path.empty()) {
      expand_recursive_path_delete(core, plugin_id, t.path, expanded);
    } else {
      expanded.push_back(t);
    }
  }
  for (const delete_target &t : expanded) emit_target(t, srm);

  if (!apply_updates(core, srm, response)) return;

  json::object node;
  node["status"] = "success";
  node["keys"] = static_cast<int>(expanded.size());
  node["recursive"] = recursive;
  response.append(json::serialize(node));
}

namespace {
// The settings status, which is also where the core says how many reloads it
// has run and how the last one went.
bool fetch_status(const nscapi::core_wrapper *core, const unsigned int plugin_id, PB::Settings::SettingsResponseMessage::Response::Status &status) {
  PB::Settings::SettingsRequestMessage rm;
  PB::Settings::SettingsRequestMessage::Request *payload = rm.add_payload();
  payload->mutable_status();
  payload->set_plugin_id(plugin_id);

  std::string str_response;
  core->settings_query(rm.SerializeAsString(), str_response);

  PB::Settings::SettingsResponseMessage pb_response;
  pb_response.ParseFromString(str_response);
  if (pb_response.payload_size() != 1 || !pb_response.payload(0).has_status()) return false;
  status = pb_response.payload(0).status();
  return true;
}
}  // namespace

void settings_controller::command(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  // `save` alone also answers to settings.save: it writes out what is already
  // in memory, which only a caller allowed to change it put there (a
  // settings.put holder, or a modules.enable/disable holder enabling a
  // module). That lets a role persist its module changes without
  // settings.put, which writes any key, users and roles included. The store
  // is saved as a whole, so this also writes out what somebody else changed
  // and had not saved yet: the grant is documented as that, not as "save my
  // own change".
  if (!session->is_logged_in(session_manager_interface::grant_options{"settings.put", "settings.save"}, request, response)) return;
  try {
    auto root = json::parse(request.getData());
    json::object o = root.as_object();
    auto command = o["command"].as_string();
    if (command != "save" && !session->can("settings.put", response)) return;

    json::object node;
    if (command == "reload") {
      if (!session->is_logged_in("settings.put", request, response)) return;
      if (!core->reload("delayed,service")) {
        response.setCodeServerError("500 Query failed");
        return;
      }
      // The reload is only queued: it runs on the core's scheduler, after
      // this request has been answered, and it reloads this module too. So
      // the caller is told what to wait for instead of how it went: its
      // reload has been applied once GET /status reports a reload.generation
      // that has reached this number. Read after asking, so a reload somebody
      // else asked for in between only makes the caller wait for that one as
      // well.
      PB::Settings::SettingsResponseMessage::Response::Status status;
      if (fetch_status(core, plugin_id, status)) {
        node["reload_generation"] = status.reload_requested();
      }
    } else {
      PB::Settings::SettingsRequestMessage srm;
      PB::Settings::SettingsRequestMessage::Request *payload = srm.add_payload();
      if (command == "load") {
        payload->mutable_control()->set_command(PB::Settings::Command::LOAD);
      } else if (command == "save") {
        payload->mutable_control()->set_command(PB::Settings::Command::SAVE);
      } else {
        response.setCodeNotFound("Unknown command: " + static_cast<std::string>(command.data()));
        return;
      }
      std::string str_response;
      core->settings_query(srm.SerializeAsString(), str_response);

      PB::Settings::SettingsResponseMessage pb_response;
      pb_response.ParseFromString(str_response);
      if (pb_response.payload_size() != 1) {
        response.setCodeServerError("Failed to " + static_cast<std::string>(command.data()) + " the settings");
        return;
      }
      // A store the agent may read but not write is not a failure of this
      // request so much as a state of the host, and what the caller needs
      // is what to do about it: 409 with the file that refused, the reason
      // and - when the core could stage the configuration instead - where it
      // is and the command that installs it. GET .../status reports the same
      // state as `writable`, so a client can know before it asks.
      if (pb_response.payload(0).has_control() && pb_response.payload(0).control().read_only()) {
        const PB::Settings::SettingsResponseMessage::Response::Control &control = pb_response.payload(0).control();
        json::object refused;
        refused["status"] = "read-only";
        refused["message"] = pb_response.payload(0).result().message();
        refused["file"] = control.file();
        refused["reason"] = control.reason();
        if (!control.pending_file().empty()) {
          refused["pending_file"] = control.pending_file();
          refused["apply_command"] = "nscp settings --apply-pending";
        }
        refused["enable_command"] = "nscp settings --service-writable on";
        response.setCode(409, "Conflict");
        // Said explicitly: only a 200 is taken for JSON by default, and the
        // client has to read this answer to tell it from a failure.
        response.get_headers()["Content-Type"] = "application/json";
        response.append(json::serialize(refused));
        return;
      }
      // A store that could not be written or read reports it as a message
      // on a result that still says OK (settings_query_handler::parse), so
      // the message is what tells a failure from a success.
      const PB::Common::Result &result = pb_response.payload(0).result();
      if (result.code() != PB::Common::Result_StatusCodeType_STATUS_OK || !result.message().empty()) {
        response.setCodeServerError(result.message().empty() ? "Failed to " + static_cast<std::string>(command.data()) + " the settings" : result.message());
        return;
      }
    }
    node["status"] = "success";
    response.append(json::serialize(node));
  } catch (const std::exception &e) {
    NSC_LOG_ERROR("Failed to parse JSON: " + std::string(e.what()));
    response.setCodeBadRequest("Problems parsing JSON");
  }
}

void settings_controller::status(Mongoose::Request &request, boost::smatch &what, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("settings.get", request, response)) return;

  PB::Settings::SettingsResponseMessage::Response::Status status;
  if (!fetch_status(core, plugin_id, status)) {
    response.setCodeNotFound("Failed to get status");
    return;
  }

  json::object node;
  node["context"] = status.context();
  node["type"] = status.type();
  node["has_changed"] = status.has_changed();
  // Whether `save` can work: false on a host where the agent may read its
  // configuration and not write it, with the file and the reason. `pending`
  // is a configuration an earlier save staged that nobody has installed yet.
  node["writable"] = !status.read_only();
  if (status.read_only()) {
    json::object read_only;
    read_only["file"] = status.read_only_file();
    read_only["reason"] = status.read_only_reason();
    read_only["enable_command"] = "nscp settings --service-writable on";
    node["read_only"] = read_only;
  }
  if (!status.pending_file().empty()) {
    json::object pending;
    pending["file"] = status.pending_file();
    pending["apply_command"] = "nscp settings --apply-pending";
    node["pending"] = pending;
  }
  // What a client that asked for a reload polls: `generation` counts the
  // reloads that have finished, and the rest is how the last one went.
  json::object reload;
  reload["generation"] = status.reload_generation();
  reload["requested"] = status.reload_requested();
  reload["finished"] = status.reload_finished();
  reload["scope"] = status.reload_scope();
  reload["success"] = !status.reload_failed();
  json::array failed, raced;
  for (const std::string &module : status.reload_failed_modules()) failed.push_back(json::value(module));
  for (const std::string &module : status.reload_raced_modules()) raced.push_back(json::value(module));
  reload["failed"] = failed;
  reload["raced"] = raced;
  node["reload"] = reload;
  response.append(json::serialize(node));
}

namespace {
const char *change_type_to_string(PB::Settings::SettingsResponseMessage::Response::Diff::ChangeType t) {
  switch (t) {
    case PB::Settings::SettingsResponseMessage::Response::Diff::ADDED:
      return "added";
    case PB::Settings::SettingsResponseMessage::Response::Diff::REMOVED:
      return "removed";
    case PB::Settings::SettingsResponseMessage::Response::Diff::PATH_ADDED:
      return "path_added";
    case PB::Settings::SettingsResponseMessage::Response::Diff::PATH_REMOVED:
      return "path_removed";
    case PB::Settings::SettingsResponseMessage::Response::Diff::MODIFIED:
    default:
      return "modified";
  }
}
}  // namespace

void settings_controller::diff(Mongoose::Request &request, boost::smatch & /*what*/, Mongoose::StreamResponse &response) {
  if (!session->is_logged_in("settings.get", request, response)) return;

  PB::Settings::SettingsRequestMessage rm;
  PB::Settings::SettingsRequestMessage::Request *payload = rm.add_payload();
  PB::Settings::SettingsRequestMessage::Request::Diff *diff = payload->mutable_diff();
  std::string path_filter = request.get("path", "");
  if (!path_filter.empty()) {
    diff->mutable_node()->set_path(path_filter);
  }
  diff->set_recursive(request.get_bool("recursive", true));
  payload->set_plugin_id(plugin_id);

  std::string str_response;
  if (!core->settings_query(rm.SerializeAsString(), str_response)) {
    response.setCodeServerError("Failed to fetch settings diff");
    return;
  }
  PB::Settings::SettingsResponseMessage pb_response;
  pb_response.ParseFromString(str_response);

  if (pb_response.payload_size() != 1) {
    response.setCodeServerError("Failed to fetch settings diff");
    return;
  }

  const PB::Settings::SettingsResponseMessage::Response &resp = pb_response.payload(0);
  if (!resp.has_diff()) {
    response.setCodeServerError("Diff missing from response");
    return;
  }

  json::array entries;
  for (const auto &e : resp.diff().entries()) {
    json::object o;
    o["path"] = e.path();
    o["key"] = e.key();
    o["old_value"] = e.old_value();
    o["new_value"] = e.new_value();
    o["change_type"] = change_type_to_string(e.change_type());
    o["is_sensitive"] = e.is_sensitive();
    entries.push_back(o);
  }
  json::object out;
  out["entries"] = entries;
  out["count"] = static_cast<int>(entries.size());
  response.append(json::serialize(out));
}

namespace {
const char *kind_to_string(PB::Settings::SettingsResponseMessage::Response::Validate::Kind k) {
  switch (k) {
    case PB::Settings::SettingsResponseMessage::Response::Validate::ORPHAN_KEY:
      return "orphan_key";
    case PB::Settings::SettingsResponseMessage::Response::Validate::RELATIVE_PATH:
      return "relative_path";
    case PB::Settings::SettingsResponseMessage::Response::Validate::UNKNOWN_PATH:
      return "unknown_path";
    case PB::Settings::SettingsResponseMessage::Response::Validate::UNKNOWN_KEY:
      return "unknown_key";
    case PB::Settings::SettingsResponseMessage::Response::Validate::UNUSED_PATH:
      return "unused_path";
    case PB::Settings::SettingsResponseMessage::Response::Validate::UNUSED_KEY:
    default:
      return "unused_key";
  }
}
}  // namespace

// Sections and keys in the saved configuration that nothing reads - the same
// report `nscp settings --validate` prints and the startup log summarises.
//
// Any logged-in caller gets an answer: the web UI polls this from every page,
// and it treats a 403 as an expired session, so a role without settings.get
// would be logged out of the UI by its own banner. Such a caller gets an empty
// report marked `restricted` instead.
void settings_controller::problems(Mongoose::Request &request, boost::smatch & /*what*/, Mongoose::StreamResponse &response) {
  std::string matched;
  if (!session->is_logged_in(session_manager_interface::grant_options{"settings.get", "login.get"}, request, response, &matched)) return;
  if (matched != "settings.get") {
    json::object out;
    out["problems"] = json::array();
    out["count"] = 0;
    out["warnings"] = 0;
    out["restricted"] = true;
    response.append(json::serialize(out));
    return;
  }

  PB::Settings::SettingsRequestMessage rm;
  PB::Settings::SettingsRequestMessage::Request *payload = rm.add_payload();
  payload->mutable_validate();
  payload->set_plugin_id(plugin_id);

  std::string str_response;
  if (!core->settings_query(rm.SerializeAsString(), str_response)) {
    response.setCodeServerError("Failed to validate settings");
    return;
  }
  PB::Settings::SettingsResponseMessage pb_response;
  pb_response.ParseFromString(str_response);
  // parse() reports a failed action as STATUS_OK with a message, so the
  // message is what tells a report from an error.
  const std::string message = pb_response.payload_size() == 1 ? pb_response.payload(0).result().message() : "";
  if (pb_response.payload_size() != 1 || !message.empty() || !pb_response.payload(0).has_validate()) {
    response.setCodeServerError(message.empty() ? "Failed to validate settings" : message);
    return;
  }

  json::array problems;
  int warnings = 0;
  for (const auto &f : pb_response.payload(0).validate().findings()) {
    const bool is_warning = f.severity() == PB::Settings::SettingsResponseMessage::Response::Validate::WARNING;
    if (is_warning) ++warnings;
    json::object o;
    o["kind"] = kind_to_string(f.kind());
    o["severity"] = is_warning ? "warning" : "info";
    o["source"] = f.source();
    o["path"] = f.path();
    o["key"] = f.key();
    o["suggestion"] = f.suggestion();
    o["message"] = f.message();
    problems.push_back(o);
  }
  json::object out;
  out["problems"] = problems;
  out["count"] = static_cast<int>(problems.size());
  out["warnings"] = warnings;
  out["restricted"] = false;
  response.append(json::serialize(out));
}
