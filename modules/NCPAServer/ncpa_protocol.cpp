// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "ncpa_protocol.hpp"

#include <Helpers.h>

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <boost/json.hpp>
#include <nscp/password_hash.hpp>
#include <nscp/sha256.hpp>
#include <str/constant_time.hpp>
#include <str/utils.hpp>

namespace json = boost::json;

namespace ncpa {

const char *const kScriptsModule = "CheckExternalScripts";

std::vector<std::string> split_path(const std::string &raw) {
  std::vector<std::string> out;
  std::size_t start = 0;
  while (start <= raw.size()) {
    std::size_t end = raw.find('/', start);
    if (end == std::string::npos) end = raw.size();
    if (end > start) out.push_back(Mongoose::Helpers::url_decode(raw.substr(start, end - start), false));
    start = end + 1;
  }
  return out;
}

std::string form_value(const form_vector &form, const std::string &key, const std::string &fallback) {
  for (const auto &e : form) {
    if (e.first == key) return e.second;
  }
  return fallback;
}

bool form_has(const form_vector &form, const std::string &key) {
  return std::any_of(form.begin(), form.end(), [&key](const form_vector::value_type &e) { return e.first == key; });
}

std::vector<std::string> form_values(const form_vector &form, const std::string &key) {
  std::vector<std::string> out;
  for (const auto &e : form) {
    if (e.first == key) out.push_back(e.second);
  }
  return out;
}

std::vector<std::string> split_args(const std::string &value) {
  std::vector<std::string> out;
  str::utils::parse_prompt_command(value, out, false);
  return out;
}

token_result check_token(const std::string &given, const std::string &primary, const std::string &backup) {
  if (primary.empty()) return token_result::not_configured;
  // An empty token never matches: not a clear-text value (which would have
  // to be empty too, and then nothing is configured) and not a hash.
  if (given.empty()) return token_result::rejected;
  // verify_password takes either form: a stored hash (PBKDF2, ~100k rounds)
  // or a clear-text value (compared in constant time). The backup is only
  // tried when the primary did not match, so a poller sending the primary
  // pays for one derivation and not two; the time taken then says which
  // token matched, which is something the caller knows already.
  if (password_hash::verify_password(given, primary)) return token_result::accepted;
  if (!backup.empty() && password_hash::verify_password(given, backup)) return token_result::accepted;
  return token_result::rejected;
}

bool accepted_tokens::contains(const std::string &given) const {
  if (given.empty() || digests_.empty()) return false;
  const std::string digest = web_digest::sha256_hex(given);
  if (digest.empty()) return false;
  // Every digest is compared, so the time taken does not say which one matched.
  bool found = false;
  for (const std::string &known : digests_) found |= str::constant_time_eq(digest, known);
  return found;
}

void accepted_tokens::remember(const std::string &given) {
  // Two tokens exist (primary and backup), so a third distinct value cannot
  // have been accepted; the cap only bounds what a bug upstream could add.
  if (given.empty() || digests_.size() >= 2 || contains(given)) return;
  const std::string digest = web_digest::sha256_hex(given);
  if (!digest.empty()) digests_.push_back(digest);
}

bool plugin_policy::parse(const std::string &value, plugin_policy &out, std::string &error) {
  const std::string trimmed = boost::algorithm::trim_copy(value);
  const std::string lower = boost::algorithm::to_lower_copy(trimmed);
  out = plugin_policy();
  if (lower == "any" || lower == "*") {
    out.mode = mode_type::any;
    return true;
  }
  if (lower == "scripts") {
    out.mode = mode_type::scripts;
    return true;
  }
  out.mode = mode_type::list;
  std::vector<std::string> parts;
  boost::algorithm::split(parts, lower, boost::algorithm::is_any_of(","));
  for (std::string &p : parts) {
    boost::algorithm::trim(p);
    if (!p.empty()) out.names.insert(p);
  }
  if (out.names.empty()) {
    error = "'plugins' is empty: expected 'any', 'scripts' or a comma-separated list of query names";
    return false;
  }
  return true;
}

bool plugin_policy::allows(const std::string &name, const std::string &module) const {
  switch (mode) {
    case mode_type::any:
      return true;
    case mode_type::scripts:
      return boost::algorithm::iequals(module, kScriptsModule);
    case mode_type::list:
      return names.count(boost::algorithm::to_lower_copy(name)) > 0;
  }
  return false;
}

std::string plugin_policy::to_string() const {
  switch (mode) {
    case mode_type::any:
      return "any";
    case mode_type::scripts:
      return "scripts";
    case mode_type::list:
      return boost::algorithm::join(names, ",");
  }
  return "";
}

std::string nagios_output(const std::string &message, const std::string &perf) {
  std::string text = perf.empty() ? message : message + "|" + perf;
  boost::algorithm::replace_all(text, "\r\n", "\n");
  boost::algorithm::replace_all(text, "\r", "\n");
  boost::algorithm::trim(text);
  return text;
}

bool is_truthy(const std::string &value) {
  const std::string v = boost::algorithm::to_lower_copy(boost::algorithm::trim_copy(value));
  return !(v.empty() || v == "0" || v == "false" || v == "no" || v == "off");
}

std::string error_body(const std::string &message) {
  json::object o;
  o["error"] = message;
  return json::serialize(o);
}

std::string check_body(const int returncode, const std::string &stdout_text) {
  json::object o;
  o["returncode"] = returncode;
  o["stdout"] = stdout_text;
  return json::serialize(o);
}

std::string list_body(const std::string &node, const std::vector<std::string> &names) {
  json::array a;
  for (const std::string &n : names) a.emplace_back(n);
  json::object o;
  o[node] = a;
  return json::serialize(o);
}

std::string missing_node_hint(const std::string &failed, const std::vector<std::string> &seen) {
  const std::string *hint = nullptr;
  for (const std::string &name : seen) {
    if (failed.find(name) != std::string::npos || name.find(failed) != std::string::npos) hint = &name;
  }
  return hint == nullptr ? std::string() : "You may be trying to access the '" + *hint + "' node.";
}

std::string missing_node_body(const std::string &full_path, const std::string &node_type, const std::string &name, const std::string &hint) {
  json::object inner;
  inner["path"] = full_path;
  inner["code"] = 100;
  inner["message"] = "The " + node_type + " requested does not exist." + (hint.empty() ? "" : " " + hint);
  inner[node_type] = name;
  json::object o;
  o["error"] = inner;
  return json::serialize(o);
}

std::string missing_node_check_body(const std::string &node_type, const std::string &name, const std::string &hint) {
  std::string text = "UNKNOWN: The " + node_type + " (" + name + ") requested does not exist." + (hint.empty() ? "" : " " + hint);
  // A '|' would start the performance data on the Nagios side.
  boost::algorithm::replace_all(text, "|", "/");
  return check_body(3, text);
}

}  // namespace ncpa
