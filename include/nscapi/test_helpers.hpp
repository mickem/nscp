// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// A stub core for unit-testing module classes.
//
// A module class (nscapi::impl::simple_plugin) is not testable without a core:
// loadModuleEx() registers and reads its settings through
// nscapi::settings_proxy and registers its commands through
// nscapi::core_helper, and both of those serialise a protobuf message into a
// core entry point. None of them needs a *real* core though - answering the
// settings queries out of a map, and acknowledging everything else, is enough
// to drive the whole of loadModuleEx and every dispatch method in front of a
// check.
//
// Typical use, in a test binary that has defined nscapi::plugin_singleton:
//
//   class MyModule : public ::testing::Test {
//    protected:
//     void SetUp() override { core().reset(); module_.set_id(42); }
//     nscapi::test_helpers::stub_core &core() { return nscapi::test_helpers::stub_core::instance(); }
//     MyModule module_;
//   };
//
//   TEST_F(MyModule, ClampsTheInterval) {
//     core().set_setting("interval", "0s");
//     ASSERT_TRUE(module_.loadModuleEx("alias", NSCAPI::dontStart));
//     ...
//   }
//
// Always load with NSCAPI::dontStart: every module that starts a thread, a
// socket or an interpreter guards it on `mode == NSCAPI::normalStart`, so
// dontStart parses all the settings without any of that happening. (The
// script modules are the exception: LUAScript runs each configured script's
// top-level code in an in-process interpreter on any load, since that is how
// a script registers its functions. Its test points `script root` at a
// temporary folder holding scripts of its own.)
//
// The core entry points are plain C function pointers with no user data, so
// the stub state is necessarily process-wide; reset() between tests.

#include <NSCAPI.h>

#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <nscapi/nscapi_core_wrapper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/registry.hpp>
#include <nscapi/protobuf/settings.hpp>
#include <nscapi/protobuf/storage.hpp>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace nscapi {
namespace test_helpers {

// One settings key as the module registered it. Recorded so a test can assert
// on the key/default matrix a module publishes - a renamed key or a changed
// default silently breaks every existing configuration, and nothing else in
// the build notices.
struct registered_key {
  std::string path;
  std::string key;
  std::string type;
  std::string default_value;
  std::string title;
  std::string description;
  bool advanced = false;
  bool sample = false;
  bool sensitive = false;
  // For an update: whether an empty value is to be stored rather than read
  // as a removal (PB::Settings Update.store_empty).
  bool store_empty = false;
};

// Captures std::cout for its lifetime - which is where NSC_LOG_ERROR and
// NSC_LOG_WARNING go in a unit-test build. Declare it as a fixture member (or
// a local before the call under test) and check contains() afterwards.
class stdout_capture {
 public:
  stdout_capture() : old_(std::cout.rdbuf(buffer_.rdbuf())) {}
  ~stdout_capture() { std::cout.rdbuf(old_); }
  stdout_capture(const stdout_capture &) = delete;
  stdout_capture &operator=(const stdout_capture &) = delete;

  std::string str() const { return buffer_.str(); }
  bool contains(const std::string &needle) const { return buffer_.str().find(needle) != std::string::npos; }
  void clear() { buffer_.str(std::string()); }

 private:
  std::ostringstream buffer_;
  std::streambuf *old_;
};

class stub_core {
 public:
  // The stub wired into the core that nscapi::plugin_singleton hands out -
  // which is what simple_plugin::get_core() and the NSC_LOG_* macros resolve
  // to. Loading the endpoints happens once, on the first call.
  static stub_core &instance() {
    static stub_core core;
    return core;
  }

  // Forget everything recorded and configured. Call from the fixture's SetUp:
  // the state is process-wide, so a leftover value would leak into the next
  // test.
  void reset() {
    settings_.clear();
    version_.clear();
    keys_.clear();
    sections_.clear();
    registered_keys_.clear();
    registered_paths_.clear();
    registrations_.clear();
    inventory_.clear();
    updated_settings_.clear();
    submissions_.clear();
    events_.clear();
    log_.clear();
    queries_.clear();
    query_answers_.clear();
    query_handler_ = nullptr;
    paths_.clear();
    storage_.clear();
    storage_fails_ = false;
    submissions_fail_ = false;
    events_fail_ = false;
    settings_query_hook_ = nullptr;
    set_failures_handler(nullptr);
  }

  // Have the store refuse every request from here on, as a core that could
  // not serve one does: what a module does when its state cannot be read or
  // written is otherwise untestable.
  void fail_storage(bool fail = true) { storage_fails_ = fail; }
  // Have every submission to a channel (and, separately, every emitted
  // event) fail from here on, as it does when nothing has registered the
  // channel - a destination module that is not loaded, or not loaded yet.
  // The attempt is still recorded, so a test can count the retries.
  void fail_submissions(bool fail = true) { submissions_fail_ = fail; }
  void fail_events(bool fail = true) { events_fail_ = fail; }

  // What a ${...} path token expands to (core expand_path, which is also how
  // a module finds ${base-path}). Tokens nothing was configured for are left
  // as they are, so a test that does not care sees the literal token.
  void set_path(const std::string &token, const std::string &value) { paths_[token] = value; }

  // ----- queries the module runs through the core --------------------------

  // A module that runs another command (Scheduler, the script modules, the
  // NRPE server, ...) does it through core_helper::simple_query*, which lands
  // in NSAPIInject. Each request is recorded here, and answered from what the
  // test configured: a command nothing was configured for fails the call with
  // an empty response, which is how the real core reports a command that does
  // not exist.
  const std::vector<PB::Commands::QueryRequestMessage> &queries() const { return queries_; }
  // Answer every query for `command` with one payload of this status and text.
  void set_query_result(const std::string &command, const PB::Common::ResultCode code, const std::string &message) {
    PB::Commands::QueryResponseMessage::Response payload;
    payload.set_command(command);
    payload.set_result(code);
    payload.add_lines()->set_message(message);
    PB::Commands::QueryResponseMessage reply;
    reply.add_payload()->CopyFrom(payload);
    query_answers_[command] = reply;
  }
  // Answer every query for `command` with this whole message (header
  // metadata included, for the markers the core stamps on a denial).
  void set_query_response(const std::string &command, const PB::Commands::QueryResponseMessage &reply) { query_answers_[command] = reply; }
  // Full control: return false to fail the call. Takes precedence over the
  // per-command answers.
  typedef std::function<bool(const PB::Commands::QueryRequestMessage &, PB::Commands::QueryResponseMessage &)> query_handler;
  void set_query_handler(query_handler handler) { query_handler_ = std::move(handler); }

  // Called with the path of every settings read, on the thread that makes it,
  // before it is answered: lets a test hold a module's load at a chosen point
  // (a settings reload half-way through) and see what a call made meanwhile
  // gets. Set it before the load starts and clear it once that has returned.
  typedef std::function<void(const std::string &path)> settings_query_hook;
  void set_settings_query_hook(settings_query_hook hook) { settings_query_hook_ = std::move(hook); }

  // ----- the failed-check log ----------------------------------------------

  // What core_wrapper::get_failures(), get_failure_context() and
  // clear_failures() are answered with. The handler is given the serialised
  // PB::Failures::FailuresRequestMessage and fills in a serialised
  // FailuresResponseMessage; returning false fails the call. Bytes on both
  // sides, so that this header does not pull the failures messages into every
  // module test. Without a handler the core has no such call at all, which is
  // what a core that predates it looks like to a module. It may be called
  // from a thread of the module's (a notifier), so it is kept under a lock
  // and called outside it.
  typedef std::function<bool(const std::string &request, std::string &response)> failures_handler;
  void set_failures_handler(failures_handler handler) {
    std::lock_guard<std::mutex> lock(failures_mutex_);
    failures_handler_ = std::move(handler);
  }

  // ----- what the module logged --------------------------------------------

  // One line logged through the core (NSC_DEBUG_MSG, NSC_LOG_ERROR_EXR,
  // NSC_LOG_ERROR_STD, ...), as the core received it. The stub reports no log
  // level, so the wrapper forwards every level, debug included.
  //
  // NSC_LOG_ERROR and NSC_LOG_WARNING are the exception: a unit-test build
  // (NSCAPI_UNIT_TESTS) prints those to std::cout instead of calling the core,
  // so they never arrive here. Use stdout_capture below to assert on them.
  struct log_entry {
    int level;
    std::string message;
  };
  const std::vector<log_entry> &logged() const { return log_; }
  // Whether any logged line contains `needle` - for asserting on an error
  // path whose only observable effect is the line it logs.
  bool has_logged(const std::string &needle) const {
    for (const log_entry &e : log_) {
      if (e.message.find(needle) != std::string::npos) return true;
    }
    return false;
  }

  // ----- what the module submitted -----------------------------------------

  // Every message submitted to a channel (core_helper::submit_simple_message
  // and friends), as the core received it. Each is acknowledged as delivered.
  const std::vector<PB::Commands::SubmitRequestMessage> &submissions() const { return submissions_; }
  // Every event emitted (core_helper::emit_event), as the core received it.
  const std::vector<PB::Commands::EventMessage> &events() const { return events_; }

  // ----- configuring what the module reads ---------------------------------

  // Value for a settings key, matched on the key name alone. Which alias path
  // a module registers under is rarely what a test is about, and matching on
  // it only makes the test brittle against a rename of the section.
  void set_setting(const std::string &key, const std::string &value) { settings_[key] = value; }
  // Same, but bound to one path - for the modules that read the same key name
  // from more than one section.
  void set_setting(const std::string &path, const std::string &key, const std::string &value) { settings_[path + "\x1f" + key] = value; }

  // Keys present under a path, with their values. This is what a settings
  // *path* handler (sh::fun_values_path, string_map_path - how every client
  // module reads its `targets` and `handlers` sections) enumerates, so it is
  // what makes add_target()/add_command() run at all.
  //
  // `path` may be the tail of the real path ("targets" matches
  // "/settings/graphite/client/targets"), so a test does not have to know how
  // the module spells its settings root.
  void set_keys(const std::string &path, const std::vector<std::pair<std::string, std::string> > &keys) {
    std::vector<std::string> names;
    for (std::size_t i = 0; i < keys.size(); ++i) {
      names.push_back(keys[i].first);
      set_setting(path, keys[i].first, keys[i].second);
    }
    keys_[path] = names;
  }
  // Subsections under a path. A path handler stores these with an empty value
  // (the section itself carries the configuration).
  void set_sections(const std::string &path, const std::vector<std::string> &sections) { sections_[path] = sections; }

  // What the core reports as the running version. Left unset the query fails,
  // which is what a module sees from a core that cannot answer.
  void set_application_version(const std::string &version) { version_ = version; }

  // ----- what the registry lists ------------------------------------------

  // One item the registry answers an inventory request with (how a module
  // finds out which queries and modules exist: NSAPIRegistryQuery with an
  // `inventory` payload). `plugin` is the id of the module that registered
  // the item, `id` the item's own id - which, for a MODULE item, is what a
  // query's `plugin` refers to. Nothing is listed unless a test adds it, so a
  // module that asks finds an empty registry.
  void add_inventory(const PB::Registry::ItemType type, const std::string &name, const std::string &plugin = "", const std::string &id = "") {
    PB::Registry::RegistryResponseMessage::Response::Inventory item;
    item.set_type(type);
    item.set_name(name);
    item.set_id(id);
    if (!plugin.empty()) {
      item.add_plugin(plugin);
      item.mutable_info()->add_plugin(plugin);
    }
    inventory_.push_back(item);
  }

  // ----- what the module registered ----------------------------------------

  const std::vector<registered_key> &registered_keys() const { return registered_keys_; }
  const std::vector<std::string> &registered_paths() const { return registered_paths_; }
  // Queries and query aliases the module registered, in order.
  std::vector<std::string> registered_commands() const { return names_of(PB::Registry::ItemType::QUERY, PB::Registry::ItemType::QUERY_ALIAS); }
  // Channels (submission handlers) the module registered.
  std::vector<std::string> registered_channels() const { return names_of(PB::Registry::ItemType::HANDLER, PB::Registry::ItemType::HANDLER); }
  // Event subscriptions the module registered.
  std::vector<std::string> registered_events() const { return names_of(PB::Registry::ItemType::EVENT, PB::Registry::ItemType::EVENT); }

  bool has_key(const std::string &path, const std::string &key) const { return find_key(path, key) != nullptr; }
  bool has_command(const std::string &name) const { return contains(registered_commands(), name); }
  bool has_channel(const std::string &name) const { return contains(registered_channels(), name); }
  bool has_event(const std::string &name) const { return contains(registered_events(), name); }

  // Settings the module wrote back, in order - what `nscp <module> install`
  // and friends persist to nsclient.ini.
  const std::vector<registered_key> &updated_settings() const { return updated_settings_; }
  // The value written for a key, or "" if it was never written.
  std::string updated_value(const std::string &key) const {
    for (const registered_key &k : updated_settings_) {
      if (k.key == key) return k.default_value;
    }
    return std::string();
  }
  bool was_updated(const std::string &key) const {
    for (const registered_key &k : updated_settings_) {
      if (k.key == key) return true;
    }
    return false;
  }

  // Whether a key was registered as holding a credential. The core redacts
  // those in the REST settings API, so the flag is security-relevant and
  // worth pinning in a test.
  bool is_sensitive(const std::string &key) const {
    for (const registered_key &k : registered_keys_) {
      if (k.key == key) return k.sensitive;
    }
    return false;
  }
  // The default a key was registered with, or "" if it was never registered.
  std::string default_for(const std::string &path, const std::string &key) const {
    const registered_key *k = find_key(path, key);
    return k ? k->default_value : std::string();
  }
  // Convenience for the common case of a single settings section: first key
  // with this name, whatever the path.
  std::string default_for(const std::string &key) const {
    for (const registered_key &k : registered_keys_) {
      if (k.key == key) return k.default_value;
    }
    return std::string();
  }

 private:
  stub_core() { nscapi::plugin_singleton->get_core()->load_endpoints(&load_endpoint); }

  static bool contains(const std::vector<std::string> &haystack, const std::string &needle) {
    for (std::size_t i = 0; i < haystack.size(); ++i) {
      if (haystack[i] == needle) return true;
    }
    return false;
  }

  std::vector<std::string> names_of(const int type_a, const int type_b) const {
    std::vector<std::string> ret;
    for (std::size_t i = 0; i < registrations_.size(); ++i) {
      if (registrations_[i].first == type_a || registrations_[i].first == type_b) ret.push_back(registrations_[i].second);
    }
    return ret;
  }

  const registered_key *find_key(const std::string &path, const std::string &key) const {
    for (const registered_key &k : registered_keys_) {
      if (k.path == path && k.key == key) return &k;
    }
    return nullptr;
  }

  std::string lookup(const std::string &path, const std::string &key, const std::string &def) const {
    std::map<std::string, std::string>::const_iterator it = settings_.find(path + "\x1f" + key);
    if (it != settings_.end()) return it->second;
    for (it = settings_.begin(); it != settings_.end(); ++it) {
      const std::size_t sep = it->first.find('\x1f');
      if (sep == std::string::npos) continue;
      if (it->first.compare(sep + 1, std::string::npos, key) == 0 && is_path_suffix(path, it->first.substr(0, sep))) return it->second;
    }
    it = settings_.find(key);
    if (it != settings_.end()) return it->second;
    return def;
  }

  // "targets" and "/settings/x/targets" both match "/settings/x/targets";
  // lets a test name a section without spelling out the module's whole root.
  static bool is_path_suffix(const std::string &path, const std::string &pattern) {
    if (path == pattern) return true;
    if (pattern.size() >= path.size()) return false;
    return path.compare(path.size() - pattern.size(), pattern.size(), pattern) == 0 && path[path.size() - pattern.size() - 1] == '/';
  }

  const std::vector<std::string> *find_list(const std::map<std::string, std::vector<std::string> > &from, const std::string &path) const {
    std::map<std::string, std::vector<std::string> >::const_iterator it = from.find(path);
    if (it != from.end()) return &it->second;
    for (it = from.begin(); it != from.end(); ++it) {
      if (is_path_suffix(path, it->first)) return &it->second;
    }
    return nullptr;
  }

  // ----- the core entry points ---------------------------------------------

  static void write_response(const std::string &payload, char **response, unsigned int *response_len) {
    *response_len = static_cast<unsigned int>(payload.size());
    *response = new char[payload.size() + 1];
    std::memcpy(*response, payload.data(), payload.size());
    (*response)[payload.size()] = '\0';
  }

  static NSCAPI::errorReturn notify(const char *channel, const char *request, const unsigned int request_len, char **response, unsigned int *response_len) {
    PB::Commands::SubmitRequestMessage message;
    message.ParseFromString(std::string(request, request_len));
    if (message.channel().empty() && channel != nullptr) message.set_channel(channel);
    instance().submissions_.push_back(message);
    if (instance().submissions_fail_) {
      *response = nullptr;
      *response_len = 0;
      return NSCAPI::api_return_codes::hasFailed;
    }
    PB::Commands::SubmitResponseMessage reply;
    PB::Commands::SubmitResponseMessage::Response *r = reply.add_payload();
    r->set_command(message.payload_size() > 0 ? message.payload(0).command() : "");
    r->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
    write_response(reply.SerializeAsString(), response, response_len);
    return NSCAPI::api_return_codes::isSuccess;
  }

  static NSCAPI::errorReturn inject(const char *request, const unsigned int request_len, char **response, unsigned int *response_len) {
    stub_core &self = instance();
    PB::Commands::QueryRequestMessage req;
    req.ParseFromArray(request, static_cast<int>(request_len));
    self.queries_.push_back(req);
    PB::Commands::QueryResponseMessage reply;
    bool ok = false;
    if (self.query_handler_) {
      ok = self.query_handler_(req, reply);
    } else if (req.payload_size() > 0) {
      std::map<std::string, PB::Commands::QueryResponseMessage>::const_iterator it = self.query_answers_.find(req.payload(0).command());
      if (it != self.query_answers_.end()) {
        reply = it->second;
        ok = true;
      }
    }
    if (!ok) {
      *response = nullptr;
      *response_len = 0;
      return NSCAPI::api_return_codes::hasFailed;
    }
    write_response(reply.SerializeAsString(), response, response_len);
    return NSCAPI::api_return_codes::isSuccess;
  }

  static void simple_message(const char *, const int level, const char *, int, const char *message) {
    log_entry e;
    e.level = level;
    e.message = message == nullptr ? std::string() : std::string(message);
    instance().log_.push_back(e);
  }

  static NSCAPI::errorReturn emit_event(const char *request, const int request_len) {
    PB::Commands::EventMessage message;
    message.ParseFromString(std::string(request, static_cast<std::size_t>(request_len)));
    instance().events_.push_back(message);
    if (instance().events_fail_) return NSCAPI::api_return_codes::hasFailed;
    return NSCAPI::api_return_codes::isSuccess;
  }

  static NSCAPI::errorReturn settings_query(const char *request, const unsigned int request_len, char **response, unsigned int *response_len) {
    stub_core &self = instance();
    PB::Settings::SettingsRequestMessage req;
    if (!req.ParseFromArray(request, static_cast<int>(request_len))) return NSCAPI::api_return_codes::hasFailed;

    PB::Settings::SettingsResponseMessage resp;
    for (int i = 0; i < req.payload_size(); ++i) {
      const PB::Settings::SettingsRequestMessage::Request &in = req.payload(i);
      PB::Settings::SettingsResponseMessage::Response *out = resp.add_payload();
      out->mutable_result()->set_code(PB::Common::Result::STATUS_OK);

      if (in.has_registration()) {
        const PB::Settings::SettingsRequestMessage::Request::Registration &reg = in.registration();
        if (reg.node().key().empty()) {
          self.registered_paths_.push_back(reg.node().path());
        } else {
          registered_key key;
          key.path = reg.node().path();
          key.key = reg.node().key();
          key.type = reg.info().type();
          key.default_value = reg.info().default_value();
          key.title = reg.info().title();
          key.description = reg.info().description();
          key.advanced = reg.info().advanced();
          key.sample = reg.info().sample();
          key.sensitive = reg.info().is_sensitive();
          self.registered_keys_.push_back(key);
        }
      } else if (in.has_query()) {
        const PB::Settings::SettingsRequestMessage::Request::Query &query = in.query();
        const std::string path = query.node().path();
        if (self.settings_query_hook_) self.settings_query_hook_(path);
        if (query.include_keys()) {
          // get_keys(path): the key names under it, in `nodes`.
          const std::vector<std::string> *keys = self.find_list(self.keys_, path);
          if (keys != nullptr) {
            for (const std::string &key : *keys) {
              out->mutable_query()->add_nodes()->set_key(key);
            }
          }
        } else if (query.recursive()) {
          // get_sections(path): subsection paths, in `nodes`.
          const std::vector<std::string> *sections = self.find_list(self.sections_, path);
          if (sections != nullptr) {
            for (const std::string &section : *sections) {
              out->mutable_query()->add_nodes()->set_path(path + "/" + section);
            }
          }
        } else {
          PB::Settings::Node *node = out->mutable_query()->mutable_node();
          node->set_path(path);
          node->set_key(query.node().key());
          node->set_value(self.lookup(path, query.node().key(), query.default_value()));
        }
      } else if (in.has_update()) {
        registered_key update;
        update.path = in.update().node().path();
        update.key = in.update().node().key();
        update.default_value = in.update().node().value();
        update.store_empty = in.update().store_empty();
        self.updated_settings_.push_back(update);
      }
      // Control (save/load) and everything else: an OK result is all the
      // caller reads.
    }
    write_response(resp.SerializeAsString(), response, response_len);
    return NSCAPI::api_return_codes::isSuccess;
  }

  static NSCAPI::errorReturn registry_query(const char *request, const unsigned int request_len, char **response, unsigned int *response_len) {
    stub_core &self = instance();
    PB::Registry::RegistryRequestMessage req;
    if (!req.ParseFromArray(request, static_cast<int>(request_len))) return NSCAPI::api_return_codes::hasFailed;

    PB::Registry::RegistryResponseMessage resp;
    for (int i = 0; i < req.payload_size(); ++i) {
      PB::Registry::RegistryResponseMessage::Response *out = resp.add_payload();
      out->mutable_result()->set_code(PB::Common::Result::STATUS_OK);
      if (req.payload(i).has_inventory()) {
        // The items of the types asked for (every type when none is named),
        // narrowed to one name when the request carries it.
        const PB::Registry::RegistryRequestMessage::Request::Inventory &wanted = req.payload(i).inventory();
        for (const PB::Registry::RegistryResponseMessage::Response::Inventory &item : self.inventory_) {
          bool type_matches = wanted.type_size() == 0;
          for (int t = 0; t < wanted.type_size(); ++t) type_matches = type_matches || wanted.type(t) == item.type();
          if (!type_matches) continue;
          if (!wanted.name().empty() && wanted.name() != item.name()) continue;
          *out->add_inventory() = item;
        }
        continue;
      }
      if (!req.payload(i).has_registration()) continue;
      const PB::Registry::RegistryRequestMessage::Request::Registration &reg = req.payload(i).registration();
      if (reg.unregister()) {
        // The core drops the name whatever type it was registered as; so
        // does this, so a test can see a reload retract what it registered.
        for (std::vector<std::pair<int, std::string> >::iterator it = self.registrations_.begin(); it != self.registrations_.end();) {
          if (it->second == reg.name()) {
            it = self.registrations_.erase(it);
          } else {
            ++it;
          }
        }
        continue;
      }
      self.registrations_.push_back(std::make_pair(static_cast<int>(reg.type()), reg.name()));
      for (int a = 0; a < reg.alias_size(); ++a) {
        self.registrations_.push_back(std::make_pair(static_cast<int>(reg.type()), reg.alias(a)));
      }
    }
    write_response(resp.SerializeAsString(), response, response_len);
    return NSCAPI::api_return_codes::isSuccess;
  }

  // The store, as the core keeps it but in memory: entries are per plugin id,
  // a put is answered with an OK and a get with what that plugin put. Empty
  // until the module under test stores something, so one that only reads to
  // restore its state finds none.
  static NSCAPI::errorReturn failures_query(const char *request, const unsigned int request_len, char **response, unsigned int *response_len) {
    failures_handler handler;
    {
      std::lock_guard<std::mutex> lock(instance().failures_mutex_);
      handler = instance().failures_handler_;
    }
    std::string reply;
    if (!handler || !handler(std::string(request, request_len), reply)) {
      *response = nullptr;
      *response_len = 0;
      return NSCAPI::api_return_codes::hasFailed;
    }
    write_response(reply, response, response_len);
    return NSCAPI::api_return_codes::isSuccess;
  }

  static NSCAPI::errorReturn storage_query(const char *request, const unsigned int request_len, char **response, unsigned int *response_len) {
    stub_core &self = instance();
    if (self.storage_fails_) return NSCAPI::api_return_codes::hasFailed;
    PB::Storage::StorageRequestMessage req;
    if (!req.ParseFromArray(request, static_cast<int>(request_len))) return NSCAPI::api_return_codes::hasFailed;

    PB::Storage::StorageResponseMessage resp;
    for (int i = 0; i < req.payload_size(); ++i) {
      const PB::Storage::StorageRequestMessage::Request &in = req.payload(i);
      PB::Storage::StorageResponseMessage::Response *out = resp.add_payload();
      out->mutable_result()->set_code(PB::Common::Result::STATUS_OK);
      if (in.has_put()) {
        self.storage_[std::make_pair(in.plugin_id(), in.put().entry().context())][in.put().entry().key()] = in.put().entry().value();
        out->mutable_put()->set_context(in.put().entry().context());
        out->mutable_put()->set_key(in.put().entry().key());
      } else if (in.has_get()) {
        const storage_type::const_iterator found = self.storage_.find(std::make_pair(in.plugin_id(), in.get().context()));
        if (found == self.storage_.end()) continue;
        for (const std::pair<const std::string, std::string> &e : found->second) {
          PB::Storage::Storage::Entry *entry = out->mutable_get()->add_entry();
          entry->set_context(in.get().context());
          entry->set_key(e.first);
          entry->set_value(e.second);
        }
      }
    }
    write_response(resp.SerializeAsString(), response, response_len);
    return NSCAPI::api_return_codes::isSuccess;
  }

  // ${base-path} and friends expand to what set_path() configured, and to
  // themselves otherwise: a test that cares about a path passes an absolute
  // one or configures the token.
  static NSCAPI::errorReturn expand_path(const char *value, char *buffer, const unsigned int buf_len) {
    std::string in(value == nullptr ? "" : value);
    for (const std::pair<const std::string, std::string> &p : instance().paths_) {
      std::string::size_type pos = 0;
      while ((pos = in.find(p.first, pos)) != std::string::npos) {
        in.replace(pos, p.first.size(), p.second);
        pos += p.second.size();
      }
    }
    if (in.size() >= buf_len) return NSCAPI::api_return_codes::hasFailed;
    std::memcpy(buffer, in.data(), in.size());
    buffer[in.size()] = '\0';
    return NSCAPI::api_return_codes::isSuccess;
  }

  static NSCAPI::errorReturn application_version(char *buffer, const unsigned int buf_len) {
    const std::string &version = instance().version_;
    if (version.empty() || version.size() >= buf_len) return NSCAPI::api_return_codes::hasFailed;
    std::memcpy(buffer, version.data(), version.size());
    buffer[version.size()] = '\0';
    return NSCAPI::api_return_codes::isSuccess;
  }

  static void destroy_buffer(char **buffer) {
    delete[] *buffer;
    *buffer = nullptr;
  }

  static nscapi::core_api::FUNPTR load_endpoint(const char *name) {
    const std::string n(name == nullptr ? "" : name);
    if (n == "NSAPISettingsQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&settings_query);
    if (n == "NSAPIRegistryQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&registry_query);
    if (n == "NSAPIFailuresQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&failures_query);
    if (n == "NSAPIStorageQuery") return reinterpret_cast<nscapi::core_api::FUNPTR>(&storage_query);
    if (n == "NSAPIExpandPath") return reinterpret_cast<nscapi::core_api::FUNPTR>(&expand_path);
    if (n == "NSAPIGetApplicationVersionStr") return reinterpret_cast<nscapi::core_api::FUNPTR>(&application_version);
    if (n == "NSAPIDestroyBuffer") return reinterpret_cast<nscapi::core_api::FUNPTR>(&destroy_buffer);
    if (n == "NSAPINotify") return reinterpret_cast<nscapi::core_api::FUNPTR>(&notify);
    if (n == "NSCAPIEmitEvent") return reinterpret_cast<nscapi::core_api::FUNPTR>(&emit_event);
    if (n == "NSAPIInject") return reinterpret_cast<nscapi::core_api::FUNPTR>(&inject);
    if (n == "NSAPISimpleMessage") return reinterpret_cast<nscapi::core_api::FUNPTR>(&simple_message);
    // Everything else stays null, which the wrapper treats as a no-op.
    return nullptr;
  }

  std::string version_;
  std::map<std::string, std::string> settings_;
  std::map<std::string, std::vector<std::string> > keys_;
  std::map<std::string, std::vector<std::string> > sections_;
  std::vector<registered_key> registered_keys_;
  std::vector<PB::Commands::SubmitRequestMessage> submissions_;
  bool submissions_fail_ = false;
  bool events_fail_ = false;
  std::vector<PB::Commands::EventMessage> events_;
  std::vector<log_entry> log_;
  std::vector<PB::Commands::QueryRequestMessage> queries_;
  std::map<std::string, PB::Commands::QueryResponseMessage> query_answers_;
  query_handler query_handler_;
  settings_query_hook settings_query_hook_;
  std::mutex failures_mutex_;
  failures_handler failures_handler_;
  std::map<std::string, std::string> paths_;
  std::vector<registered_key> updated_settings_;
  std::vector<std::string> registered_paths_;
  // (PB::Registry::ItemType, name) in registration order.
  std::vector<std::pair<int, std::string> > registrations_;
  std::vector<PB::Registry::RegistryResponseMessage::Response::Inventory> inventory_;
  // (plugin id, context) -> key -> value.
  typedef std::map<std::pair<int, std::string>, std::map<std::string, std::string> > storage_type;
  storage_type storage_;
  bool storage_fails_ = false;
};

}  // namespace test_helpers
}  // namespace nscapi
