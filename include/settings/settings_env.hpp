// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/optional.hpp>
#include <map>
#include <memory>
#include <string>

namespace settings {

// A settings key whose value comes from the environment instead of the store:
// the variable that supplies it, and what it says.
struct env_override {
  std::string variable;
  std::string value;
};

// Settings overridden from the process environment.
//
// A key under /settings that is read by name is looked up here first, under a
// variable named after it: `allowed hosts` in [/settings/NRPE/server] is
// NSCP_SETTINGS_NRPE_SERVER_ALLOWED_HOSTS. The mapping only ever goes from a
// key to a name. That direction loses nothing; the other one cannot tell a
// space from a slash or a dash, so a variable is never turned back into a key
// and cannot add an entry to a section that is read by listing it (modules,
// scripts, aliases, targets).
//
// The overlay is read-only and is never written to a store: it sits in front
// of settings_interface::get_string(), and everything that copies a value
// back to disk reads get_stored_string() instead.
class env_overlay {
 public:
  typedef std::map<std::string, std::string> variables_type;

  static const char *prefix() { return "NSCP_SETTINGS_"; }

  // Only /settings and what lies below it. That keeps every name under one
  // prefix (NSCP_BIN and the like can never be taken for a setting), and
  // leaves out the sections that are read by listing their keys or before
  // the overlay could matter: /modules, /includes, /paths, /attachments.
  //
  // Without regard to case, the way the stores read a path.
  static bool is_eligible(const std::string &path) {
    static const std::string root = "/settings";
    if (path.size() < root.size()) return false;
    for (std::size_t i = 0; i < root.size(); ++i) {
      const char c = path[i];
      if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != root[i]) return false;
    }
    return path.size() == root.size() || path[root.size()] == '/';
  }

  // The name `text` contributes to a variable: ASCII letters and digits in
  // upper case, and every run of anything else as one underscore, with none
  // at either end.
  static std::string mangle(const std::string &text) {
    std::string ret;
    ret.reserve(text.size());
    bool gap = false;
    for (const char c : text) {
      const bool upper = c >= 'A' && c <= 'Z';
      const bool lower = c >= 'a' && c <= 'z';
      const bool digit = c >= '0' && c <= '9';
      if (!upper && !lower && !digit) {
        gap = true;
        continue;
      }
      if (gap && !ret.empty()) ret += '_';
      gap = false;
      ret += lower ? static_cast<char>(c - 'a' + 'A') : c;
    }
    return ret;
  }

  // The variable that overrides `key` in `path`; empty when none can.
  static std::string variable_name(const std::string &path, const std::string &key) {
    if (key.empty() || !is_eligible(path)) return "";
    const std::string name = mangle(key);
    if (name.empty()) return "";
    return "NSCP_" + mangle(path) + "_" + name;
  }

  // What every variable for a key in or below `path` starts with; empty when
  // none can.
  static std::string variable_prefix(const std::string &path) {
    if (!is_eligible(path)) return "";
    return "NSCP_" + mangle(path) + "_";
  }

  env_overlay() = default;
  // `variables` is NSCP_SETTINGS_* only, by name; see capture_process_environment().
  explicit env_overlay(variables_type variables) : variables_(std::move(variables)) {}

  bool empty() const { return variables_.empty(); }
  const variables_type &variables() const { return variables_; }

  boost::optional<env_override> find(const std::string &path, const std::string &key) const {
    if (variables_.empty()) return boost::none;
    const std::string name = variable_name(path, key);
    if (name.empty()) return boost::none;
    const variables_type::const_iterator cit = variables_.find(name);
    if (cit == variables_.end()) return boost::none;
    return env_override{cit->first, cit->second};
  }

 private:
  variables_type variables_;
};

// The NSCP_SETTINGS_* variables this process was started with.
//
// Read once, on the first call, and then removed from the environment: a
// variable is how a secret is handed to the agent, and everything the agent
// starts - external scripts above all - inherits its environment. Later calls
// return the same overlay, so a settings core created after the first (a
// second boot in the same process) sees the same overrides.
//
// The removal is why the agent calls this first thing in main(), before it
// has started a thread: changing the environment is not safe against a
// getenv() on another thread.
std::shared_ptr<const env_overlay> capture_process_environment();

}  // namespace settings
