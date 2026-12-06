// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// This header used to compile only because every consumer happened to include
// <map> and the boost thread headers before it; including it first (as a unit
// test does) failed. Keep it self-contained.
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/core/noncopyable.hpp>
#include <boost/date_time/posix_time/posix_time_types.hpp>
#include <boost/thread/locks.hpp>
#include <boost/thread/shared_mutex.hpp>
#include <boost/thread/thread_time.hpp>
#include <exception>
#include <initializer_list>
#include <list>
#include <map>
#include <memory>
#include <nsclient/logger/logger.hpp>
#include <str/utf8.hpp>
#include <str/xtos.hpp>
#include <string>
#include <vector>

#include "plugins/plugin_interface.hpp"

namespace nsclient {
class commands : boost::noncopyable {
 public:
  class command_exception : public std::exception {
    std::string what_;

   public:
    command_exception(std::string error) throw() : what_(error.c_str()) {}
    virtual ~command_exception() throw() {};

    virtual const char* what() const throw() { return what_.c_str(); }
  };
  struct command_info {
    std::string description;
    unsigned int plugin_id;
    std::string name;
    // The command was declared experimental by its module (module.json): it
    // works, but its options, keywords or output may still change.
    bool experimental = false;
    // For an alternative name registered together with a command: the key of
    // that command. Disabling the command takes its other names with it.
    std::string alias_of;
  };

  typedef std::shared_ptr<core::plugin_interface> plugin_type;
  typedef std::map<unsigned long, plugin_type> plugin_list_type;
  typedef std::map<std::string, command_info> description_list_type;
  typedef std::map<std::string, plugin_type> command_list_type;

 private:
  plugin_list_type plugins_;
  description_list_type descriptions_;
  command_list_type commands_;
  command_list_type aliases_;
  // [/settings/core] disabled checks: lower-case names, `*` and `?` allowed.
  // A name matching one stays registered - so a reload that lifts the entry
  // brings the command back without its module registering it again - but
  // nothing that reads the registry sees it: it does not resolve, is not
  // listed and cannot be described.
  std::vector<std::string> disabled_;
  boost::shared_mutex mutex_;
  logging::log_client_accessor logger_;

 public:
  commands(logging::log_client_accessor logger) : logger_(logger) {}

  void add_plugin(plugin_type plugin) {
    if (!plugin || !plugin->hasCommandHandler()) {
      return;
    }
    boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(30));
    if (!writeLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex: commands::remove_all");
      return;
    }
    plugins_[plugin->get_id()] = plugin;
  }

  void add_plugin(int plugin_id, plugin_type plugin) {
    if (!plugin || !plugin->hasCommandHandler()) {
      return;
    }
    boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(30));
    if (!writeLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex: commands::remove_all");
      return;
    }
    plugins_[plugin_id] = plugin;
  }

  void remove_all() {
    boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(30));
    if (!writeLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex: commands::remove_all");
      return;
    }
    descriptions_.clear();
    commands_.clear();
    aliases_.clear();
    plugins_.clear();
  }

  void remove_plugin(unsigned long id) {
    boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(10));
    if (!writeLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex in remove_plugin for plugin id: " + str::xtos(id));
      return;
    }
    command_list_type::iterator it = commands_.begin();
    while (it != commands_.end()) {
      if ((*it).second->get_id() == id) {
        std::string key = (*it).first;
        command_list_type::iterator to_erase = it;
        ++it;
        commands_.erase(to_erase);
        // The description may since have been overwritten by another plugin
        // registering the same name (register_command/register_alias allow
        // that, they only log): only drop it while it is still ours.
        description_list_type::iterator dit = descriptions_.find(key);
        if (dit != descriptions_.end() && dit->second.plugin_id == id) descriptions_.erase(dit);
      } else
        ++it;
    }
    // Aliases resolve through the same get() fallback as commands, so they
    // have to go too. Leaving them behind meant an alias registered by an
    // unloaded module still resolved to the old plugin, and dispatch reached
    // dll_plugin::handleCommand - which rejects it with "Library is not
    // loaded" instead of the correct "command not found", while the
    // shared_ptr held here kept the whole plugin object alive after unload.
    command_list_type::iterator ait = aliases_.begin();
    while (ait != aliases_.end()) {
      if ((*ait).second->get_id() == id) {
        std::string key = (*ait).first;
        command_list_type::iterator to_erase = ait;
        ++ait;
        aliases_.erase(to_erase);
        // Same ownership check as for commands above: the name may have been
        // re-registered by a plugin that is staying loaded.
        description_list_type::iterator dit = descriptions_.find(key);
        if (dit != descriptions_.end() && dit->second.plugin_id == id) descriptions_.erase(dit);
      } else
        ++ait;
    }
    plugin_list_type::iterator pit = plugins_.find(id);
    if (pit != plugins_.end()) plugins_.erase(pit);
  }

  void register_command(unsigned long plugin_id, std::string cmd, std::string desc, bool experimental = false) {
    boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(10));
    if (!writeLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex", cmd);
      return;
    }
    std::string lc = make_key(cmd);
    if (!have_plugin(plugin_id)) throw command_exception("Failed to find plugin: " + str::xtos(plugin_id) + " {" + unsafe_get_all_plugin_ids() + "}");
    // A module registering its own command again - a script module does on
    // every reload, keeping its commands registered throughout - is not a
    // duplicate; another module taking the name over is.
    const command_list_type::const_iterator existing = commands_.find(lc);
    if (existing != commands_.end() && existing->second->get_id() != plugin_id) {
      log_info(__FILE__, __LINE__, "Duplicate command", cmd);
    }
    descriptions_[lc].description = desc;
    descriptions_[lc].plugin_id = plugin_id;
    descriptions_[lc].name = cmd;
    descriptions_[lc].experimental = experimental;
    descriptions_[lc].alias_of.clear();
    commands_[lc] = plugins_[plugin_id];
  }
  // Withdraw a command. The name may also be an alias: unregister_alias()
  // came later, and modules - CheckHelpers until it moved over, DotnetPlugins,
  // anything out of tree or in a script - withdraw an alias through this call.
  // Looking only in commands_ left every such alias registered, and
  // resolving, until the agent restarted.
  void unregister_command(unsigned long plugin_id, std::string cmd) { unregister(plugin_id, std::move(cmd), {&commands_, &aliases_}); }
  // Withdraw an alias, leaving a command of the same name alone.
  void unregister_alias(unsigned long plugin_id, std::string cmd) { unregister(plugin_id, std::move(cmd), {&aliases_}); }

 private:
  void unregister(unsigned long plugin_id, std::string cmd, std::initializer_list<command_list_type*> lists) {
    boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(10));
    if (!writeLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex: ", cmd);
      return;
    }
    std::string lc = make_key(cmd);
    if (!have_plugin(plugin_id)) throw command_exception("Failed to find plugin: " + str::xtos(plugin_id) + " {" + unsafe_get_all_plugin_ids() + "}");
    bool found = false;
    bool removed = false;
    for (command_list_type* list : lists) {
      const command_list_type::iterator it = list->find(lc);
      if (it == list->end()) continue;
      found = true;
      // register_command / register_alias let a later plugin take over an
      // existing name (they only log "Duplicate command"), so by the time the
      // first owner unregisters, the entry can belong to someone else - leave
      // it alone.
      if (it->second->get_id() != plugin_id) continue;
      list->erase(it);
      removed = true;
    }
    if (!found) {
      // Was falling through to erase(end()), which is undefined. Reachable
      // whenever a plugin unregisters a command it never registered, or
      // unregisters twice (module cleanup plus remove_plugin).
      log_info(__FILE__, __LINE__, "Command not found: ", cmd);
      return;
    }
    if (!removed) {
      log_info(__FILE__, __LINE__, "Command re-registered by another plugin, not unregistering: ", cmd);
      return;
    }
    // A command and an alias share one description per name, so it goes only
    // once nothing is registered under the name any more: withdrawing an
    // alias must not strip the description of a command it shares a name with.
    if (commands_.count(lc) != 0 || aliases_.count(lc) != 0) return;
    description_list_type::iterator dit = descriptions_.find(lc);
    if (dit != descriptions_.end() && dit->second.plugin_id == plugin_id) descriptions_.erase(dit);
  }

 public:
  // `alias_of` names the command this is another name for, when there is one.
  void register_alias(unsigned long plugin_id, std::string cmd, std::string desc, bool experimental = false, const std::string& alias_of = "") {
    boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(10));
    if (!writeLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex", cmd);
      return;
    }
    std::string lc = make_key(cmd);
    if (!have_plugin(plugin_id)) throw command_exception("Failed to find plugin: " + str::xtos(plugin_id) + " {" + unsafe_get_all_plugin_ids() + "}");
    descriptions_[lc].description = desc;
    descriptions_[lc].plugin_id = plugin_id;
    descriptions_[lc].name = cmd;
    // An alias is as experimental as the command it stands for.
    descriptions_[lc].experimental = experimental;
    descriptions_[lc].alias_of = make_key(alias_of);
    aliases_[lc] = plugins_[plugin_id];
  }

 private:
  std::string unsafe_get_all_plugin_ids() {
    std::string ret;
    for (auto cit : plugins_) {
      ret += str::xtos(cit.first) + "(" + utf8::cvt<std::string>(cit.second->getModule()) + "), ";
    }
    return ret;
  }

 public:
  // Replace the list of disabled checks. Takes effect at once, in both
  // directions, for commands that are already registered and for ones
  // registered later.
  void set_disabled(const std::vector<std::string>& patterns) {
    boost::unique_lock<boost::shared_mutex> writeLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(10));
    if (!writeLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex: commands::set_disabled");
      return;
    }
    disabled_.clear();
    for (const std::string& pattern : patterns) {
      if (!pattern.empty()) disabled_.push_back(make_key(pattern));
    }
  }

  // Whether `command` is disabled by configuration, registered or not: what
  // tells "disabled here" from "no module provides it" when it is not found.
  bool is_disabled(const std::string& command) {
    boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex", command);
      return false;
    }
    return unsafe_is_disabled(make_key(command));
  }

 private:
  // `*` is any run of characters, `?` any one. Both sides are keys already.
  static bool glob(const char* p, const char* t) {
    const char* star_p = nullptr;
    const char* star_t = nullptr;
    while (*t) {
      if (*p == '*') {
        star_p = p++;
        star_t = t;
      } else if (*p == '?' || *p == *t) {
        ++p;
        ++t;
      } else if (star_p) {
        p = star_p + 1;
        t = ++star_t;
      } else {
        return false;
      }
    }
    while (*p == '*') ++p;
    return *p == '\0';
  }
  bool unsafe_matches_disabled(const std::string& lc) const {
    for (const std::string& pattern : disabled_) {
      if (glob(pattern.c_str(), lc.c_str())) return true;
    }
    return false;
  }
  // `lc` itself, or the command it is another name for. A name that is a
  // command in its own right is never followed to a target: a command and an
  // alias of the same name share one description, so the target written there
  // by the alias would otherwise take a real command down with another one.
  bool unsafe_is_disabled(const std::string& lc) const {
    if (disabled_.empty()) return false;
    if (unsafe_matches_disabled(lc)) return true;
    if (commands_.find(lc) != commands_.end()) return false;
    const description_list_type::const_iterator cit = descriptions_.find(lc);
    return cit != descriptions_.end() && !cit->second.alias_of.empty() && unsafe_matches_disabled(cit->second.alias_of);
  }

 public:
  command_info describe(std::string command) {
    boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex", command);
      return command_info();
    }
    std::string lc = make_key(command);
    description_list_type::const_iterator cit = descriptions_.find(lc);
    if (cit == descriptions_.end() || unsafe_is_disabled(lc)) {
      command_info info;
      info.description = "Command not found: " + command;
      return info;
    }
    return (*cit).second;
  }

  std::list<std::string> list_all() {
    std::list<std::string> lst;
    boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex");
      return lst;
    }
    for (const description_list_type::value_type& cit : descriptions_) {
      if (!unsafe_is_disabled(cit.first)) lst.push_back(cit.first);
    }
    return lst;
  }
  std::list<std::string> list_commands() {
    std::list<std::string> lst;
    boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex");
      return lst;
    }
    for (const description_list_type::value_type& cit : descriptions_) {
      if (commands_.find(cit.first) != commands_.end() && !unsafe_is_disabled(cit.first)) lst.push_back(cit.first);
    }
    return lst;
  }
  std::list<std::string> list_aliases() {
    std::list<std::string> lst;
    boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex");
      return lst;
    }
    for (const description_list_type::value_type& cit : descriptions_) {
      if (aliases_.find(cit.first) != aliases_.end() && !unsafe_is_disabled(cit.first)) lst.push_back(cit.first);
    }
    return lst;
  }

  std::list<std::string> list_plugins() {
    std::list<std::string> lst;
    boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex");
      return lst;
    }
    for (auto cit : plugins_) {
      lst.push_back(str::xtos(cit.first));
    }
    return lst;
  }

  plugin_type get(std::string command) {
    boost::shared_lock<boost::shared_mutex> readLock(mutex_, boost::get_system_time() + boost::posix_time::seconds(5));
    if (!readLock.owns_lock()) {
      log_error(__FILE__, __LINE__, "Failed to get mutex", command);
      throw command_exception("Failed to get mutex (commands::get)");
    }
    std::string lc = make_key(command);
    if (unsafe_is_disabled(lc)) return plugin_type();
    command_list_type::iterator cit = commands_.find(lc);
    if (cit != commands_.end()) return (*cit).second;
    cit = aliases_.find(lc);
    if (cit != aliases_.end()) return (*cit).second;
    return plugin_type();
  }

  std::string to_string() {
    std::string ret = "commands {";
    for (std::string str : list_all()) {
      if (!ret.empty()) ret += ", ";
      ret += str;
    }
    ret += "}, plugins {";
    for (std::string str : list_plugins()) {
      if (!ret.empty()) ret += ", ";
      ret += str;
    }
    ret += "}";
    return ret;
  }

  static std::string make_key(std::string key) { return boost::algorithm::to_lower_copy(key); }
  void log_error(const char* file, int line, std::string error) { logger_->error("core", file, line, error); }
  void log_error(const char* file, int line, std::string error, std::string command) { logger_->error("core", file, line, error + "for command: " + command); }
  void log_info(const char* file, int line, std::string error, std::string command) { logger_->info("core", file, line, error + "for command: " + command); }

  inline bool have_plugin(unsigned long plugin_id) { return !(plugins_.find(plugin_id) == plugins_.end()); }
};
}  // namespace nsclient