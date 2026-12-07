// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <algorithm>
#include <boost/thread/locks.hpp>
#include <boost/thread/mutex.hpp>
#include <map>
#include <nscapi/protobuf/command.hpp>
#include <string>
#include <vector>

namespace nsclient {
namespace core {

// The module commands a loaded module has declared: the verbs behind
// `nscp <module> <verb> ...`.
//
// A module declares them under "cli" in its module.json and the generated
// glue registers each one when the module loads (registry type EXEC). For a
// module that has registered verbs the core, not the module, works out which
// verb a request names, answers `help` and an unknown verb from the
// declarations, and hands the module a request that always has the verb in
// `command` and only the verb's own arguments in `arguments`.
//
// A module that registers nothing is not in here and keeps the old exec
// contract untouched: it is handed the request as it arrived and decides for
// itself what it means.
class exec_registry {
 public:
  struct verb {
    std::string name;
    std::string description;
  };

  void register_verb(const unsigned int plugin_id, const std::string &name, const std::string &description) {
    if (name.empty()) return;
    const boost::unique_lock<boost::mutex> lock(mutex_);
    verbs_[plugin_id][name] = description;
  }

  void unregister_verb(const unsigned int plugin_id, const std::string &name) {
    const boost::unique_lock<boost::mutex> lock(mutex_);
    const auto it = verbs_.find(plugin_id);
    if (it == verbs_.end()) return;
    it->second.erase(name);
    if (it->second.empty()) verbs_.erase(it);
  }

  void remove_plugin(const unsigned int plugin_id) {
    const boost::unique_lock<boost::mutex> lock(mutex_);
    verbs_.erase(plugin_id);
  }

  void remove_all() {
    const boost::unique_lock<boost::mutex> lock(mutex_);
    verbs_.clear();
  }

  // The verbs of one module, by name. Empty for a module that declared none.
  std::vector<verb> list(const unsigned int plugin_id) const {
    const boost::unique_lock<boost::mutex> lock(mutex_);
    std::vector<verb> ret;
    const auto it = verbs_.find(plugin_id);
    if (it == verbs_.end()) return ret;
    ret.reserve(it->second.size());
    for (const auto &v : it->second) ret.push_back(verb{v.first, v.second});
    return ret;
  }

  // Every plugin id that has declared at least one verb.
  std::vector<unsigned int> plugins() const {
    const boost::unique_lock<boost::mutex> lock(mutex_);
    std::vector<unsigned int> ret;
    ret.reserve(verbs_.size());
    for (const auto &p : verbs_) ret.push_back(p.first);
    return ret;
  }

  // What the core does with one request payload aimed at a module that has
  // declared verbs.
  enum class route {
    dispatch,  // hand it to the module; the payload now names the verb
    help,      // answer the verb list, the caller asked for it
    unknown,   // answer the verb list as an error, the verb is not declared
    ignored    // not for this module: a broadcast naming something else
  };

  static bool has_verb(const std::vector<verb> &verbs, const std::string &name) {
    for (const verb &v : verbs) {
      if (v.name == name) return true;
    }
    return false;
  }

  // Work out which verb `payload` names and rewrite it to the one shape a
  // module is handed: the verb in `command`, the verb's arguments after it.
  //
  // The verb arrives in `command` (`nscp client --module X --exec verb`, a
  // module calling another) or as the first argument with no command
  // (`nscp x verb ...`), and until now every module told the two apart for
  // itself. `targeted` says the caller named this module; a broadcast (`any`,
  // `all`) reaches a module only for a verb it declared, spelled in `command`
  // - never because its first argument happens to match one.
  static route resolve(const std::vector<verb> &verbs, const bool targeted, PB::Commands::ExecuteRequestMessage::Request &payload) {
    if (has_verb(verbs, payload.command())) return route::dispatch;
    if (!targeted) return route::ignored;
    if (payload.command().empty()) {
      if (payload.arguments_size() == 0) return route::help;
      const std::string first = payload.arguments(0);
      if (first == "help" || first == "--help") return route::help;
      if (has_verb(verbs, first)) {
        payload.set_command(first);
        payload.mutable_arguments()->erase(payload.mutable_arguments()->begin());
        return route::dispatch;
      }
      // Leave the name the caller used in `command` for the error text.
      payload.set_command(first);
      return route::unknown;
    }
    if (payload.command() == "help") return route::help;
    return route::unknown;
  }

  // The verb list as `nscp <module>` prints it.
  static std::string render(const std::string &module, const std::vector<verb> &verbs) {
    std::string::size_type width = 0;
    for (const verb &v : verbs) width = (std::max)(width, v.name.size());
    std::string out = "Commands for " + module + ":\n";
    for (const verb &v : verbs) {
      out += "  " + v.name;
      if (!v.description.empty()) out += std::string(width - v.name.size() + 2, ' ') + v.description;
      out += "\n";
    }
    out += "Add --help after a command for its options.";
    return out;
  }

 private:
  mutable boost::mutex mutex_;
  std::map<unsigned int, std::map<std::string, std::string> > verbs_;
};

}  // namespace core
}  // namespace nsclient
