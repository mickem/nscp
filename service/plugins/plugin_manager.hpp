// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <boost/algorithm/string.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/optional.hpp>
#include <boost/thread/mutex.hpp>
#include <boost/thread/recursive_mutex.hpp>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <nscapi/protobuf/command.hpp>
#include <nscapi/protobuf/diagnostics.hpp>
#include <nscapi/protobuf/discovery.hpp>
#include <nscapi/protobuf/metrics.hpp>
#include <nsclient/logger/logger.hpp>
#include <set>
#include <vector>

#include "../channels.hpp"
#include "../commands.hpp"
#include "../exec_registry.hpp"
#include "../fact_repository.hpp"
#include "../check_state_store.hpp"
#include "../failed_check_store.hpp"
#include "../metrics_snapshot.hpp"
#include "../path_manager.hpp"
#include "../permissions.hpp"
#include "../reload_status.hpp"
#include "../routers.hpp"
#include "master_plugin_list.hpp"
#include "plugin_cache.hpp"

/**
 * Main NSClient++ core class. This is the service core and as such is responsible for pretty much everything.
 * It also acts as a broker for all plugins and other sub threads and such.
 *
 * @version 1.0
 * first version
 *
 * @date 02-12-2005
 *
 * @todo Plugininfy the socket somehow ?
 * It is technically possible to make the socket a plug-in but would it be a good idea ?
 */

namespace nsclient {
namespace core {

class core_exception : public std::exception {
  std::string what_;

 public:
  explicit core_exception(const std::string &error) throw() : what_(error.c_str()) {}
  ~core_exception() throw() override {};

  const char *what() const throw() override { return what_.c_str(); }
};

class plugin_manager : public std::enable_shared_from_this<plugin_manager> {
 public:
  typedef std::shared_ptr<plugin_interface> plugin_type;

 private:
  boost::filesystem::path plugin_path_;

  path_instance path_;
  logging::logger_instance log_instance_;
  master_plugin_list plugin_list_;
  commands commands_;
  // The module commands (`nscp <module> <verb>`) the loaded modules declared.
  exec_registry exec_registry_;
  channels channels_;
  simple_plugins_list metrics_fetchers_;
  simple_plugins_list metrics_submitters_;
  simple_plugins_list facts_fetchers_;
  simple_plugins_list diagnostics_fetchers_;
  // Modules that answer discovery probes (NSFetchDiscovery). Walked only when
  // an administrator asks; nothing here runs on a schedule.
  simple_plugins_list discovery_fetchers_;
  // The probes running right now, by name: one run of a probe at a time, so
  // a caller that repeats a request cannot stack up connections or directory
  // walks behind the first one.
  boost::mutex discovery_running_mutex_;
  std::set<std::string> discovery_running_;
  // The probe-name clashes already logged (probe=modules), so each is warned
  // about once rather than on every listing. Guarded by the mutex above.
  std::set<std::string> discovery_clashes_logged_;
  // The section names each diagnostics producer returned on its last good
  // round, by plugin id: when a fetch fails, those are the sections reported
  // with the error. Only touched by the diagnostics round (one maintenance
  // thread at a time), but guarded all the same.
  boost::mutex diagnostics_names_mutex_;
  std::map<unsigned int, std::vector<std::string> > diagnostics_names_;
  // Where the fact sets producers return are stored. Handed over by the core
  // at boot; null in the tests and in any build path that never boots facts,
  // where a facts round is simply a no-op.
  fact_repository_instance facts_;
  // Where every non-OK check result is recorded on its way back to the caller
  // (see execute_query). Handed over by the core at boot, like facts_; null in
  // the tests and in any path that never boots it, where recording is a no-op.
  failed_check_store_instance failures_;
  // The current state of every check (see check_state_store.hpp), fed by
  // execute_query and send_notification. Null in the tests, like failures_.
  check_state_store_instance health_;
  // The core's latest metrics snapshot, which a failure is recorded with when
  // the log captures metrics. Null in the tests, like failures_.
  metrics_snapshot_store_instance snapshots_;
  // The core's latest diagnostics snapshot, attached the same way when the
  // log captures diagnostics. Null in the tests.
  diagnostics_snapshot_store_instance diagnostics_;
  // The last error reported for each fact set, so a producer that cannot
  // collect something logs the reason once rather than every round. Guarded by
  // its own mutex: the facts round runs on the scheduler pool.
  boost::mutex fact_errors_mutex_;
  std::map<std::string, std::string> logged_fact_errors_;
  plugin_cache plugin_cache_;
  event_subscribers event_subscribers_;
  permissions permissions_;
  // The reload count and how the last one went. Lives here because this is
  // where a module refusing its settings is seen; the core says when a
  // reload starts and ends (NSClientT::do_reload). Never null.
  reload_status_instance reload_status_ = std::make_shared<reload_status>();
  // Serialises whole plugin lifecycle operations - load, reload, unload,
  // purge, start and stop - against each other. The individual registries are
  // each locked, but a lifecycle operation is a sequence of steps across all
  // of them, and two of those running at once interleave: a web request
  // loading a module while the scheduler reloads, or two queued reloads on
  // different workers. Recursive because these call one another
  // (load_single_plugin -> add_plugin, start_plugins -> purge_broken_plugin).
  boost::recursive_mutex lifecycle_mutex_;
  // Plugins purge_broken_plugin removed while the purging thread was still
  // inside them: kept alive (and loaded) until stop_plugins unloads them.
  // Guarded by lifecycle_mutex_.
  std::list<plugin_type> retired_plugins_;
  // Plugins stop_plugins left loaded because a log line or a metrics or
  // facts round was still inside them; see there.
  static std::list<plugin_type> &abandoned_plugins();

 public:
  plugin_manager(path_instance path_, logging::logger_instance log_instance);
  virtual ~plugin_manager();

  plugin_cache *get_plugin_cache() { return &plugin_cache_; }
  // The loaded plugins, by id. What find_plugin() resolves against; exposed
  // like the other registries so a test can put a mock plugin in it.
  master_plugin_list *get_plugin_list() { return &plugin_list_; }
  commands *get_commands() { return &commands_; }
  exec_registry *get_exec_registry() { return &exec_registry_; }
  // The modules that answer discovery probes; exposed so a test can put a
  // mock plugin in it, like the registries above.
  simple_plugins_list *get_discovery_fetchers() { return &discovery_fetchers_; }
  channels *get_channels() { return &channels_; }
  event_subscribers *get_event_subscribers() { return &event_subscribers_; }
  permissions *get_permissions() { return &permissions_; }
  reload_status_instance get_reload_status() const { return reload_status_; }

  // Read /settings/permissions{,/policies} into the in-memory policy
  // table. Called once at boot (from NSClient++.cpp after settings come
  // up) and again from do_reload("settings") so operators can update
  // policies without restarting the service. See
  // docs/design/core-permissions.md for the wire format.
  void load_permissions();
  // (Re)load [/settings/core] disabled checks into the command registry.
  void load_disabled_checks();

 private:
  std::string report_missing_commands(const std::string &prefix, const std::list<std::string> &commands);

 public:

  void set_path(boost::filesystem::path path);

  void load_active_plugins();
  void load_all_plugins();
  bool load_single_plugin(const std::string &plugin, const std::string &alias = "", bool start = false);
  // Load one more module into an agent that only answers questions (`nscp
  // discovery`): loaded as the others were with dontStart, so
  // it registers its commands and probes and starts nothing. False when it
  // cannot be loaded, which is logged at debug only - the caller asked on the
  // off chance and says what it could not look at.
  bool load_single_plugin_unstarted(const std::string &plugin);
  void start_plugins(NSCAPI::moduleLoadMode mode);
  void post_start_plugins();

 private:
  // Drop every registry reference to a plugin that failed to load or start
  // and unload it. A shared_ptr left behind in any registry keeps the
  // dll_plugin alive past shutdown, and its destructor then calls back into
  // the module DSO at static-destruction time, after the DSO's own statics
  // are gone — a crash on process exit.
  void purge_broken_plugin(unsigned long plugin_id);

  // A module's slot in one of the walk lists (metrics fetchers and
  // submitters, facts fetchers), closed, with whether the rounds inside it
  // left within the wait. close_walks closes the module in all three and
  // drains them within one shared deadline; remove_plugin and
  // purge_broken_plugin then reopen or finish each slot on its own outcome.
  struct walk_closing {
    simple_plugins_list::closing slot;
    bool drained;
  };
  std::vector<walk_closing> close_walks(unsigned long plugin_id);
  // Shared body of only_load_module() and probe_module().
  plugin_type open_module(const std::string &module, const std::string &alias, bool &loaded, bool probe);

 public:
  void prepare_shutdown_plugins();
  void stop_plugins();
  plugin_type only_load_module(const std::string &module, const std::string &alias, bool &loaded);
  // Opens a module only to read what it says about itself (name, description,
  // flags) for a listing; the instance is thrown away by the caller. Logs as
  // "Inspecting module" rather than "Loading module", and does not take a
  // plugin id: the instance carries plugin_interface::no_plugin_id, so a
  // listing leaves no gap in the ids of the modules that are really loaded.
  plugin_type probe_module(const std::string &module, bool &loaded);

  plugin_type find_plugin(const unsigned int plugin_id);
  // Whether the calling thread is inside a call the core dispatched into a
  // plugin: `module` names one plugin (by alias or file name) to ask about,
  // and empty asks about every loaded plugin. A reload or unload of a module
  // must not run on a thread that is still executing inside it.
  bool is_dispatching_on_this_thread(const std::string &module = "");
  bool remove_plugin(const std::string &name);
  int clone_plugin(unsigned int plugin_id);
  bool reload_plugin(const std::string &module);

  typedef boost::function<int(plugin_type)> run_function;
  int load_and_run(std::string module, run_function fun, std::list<std::string> &errors);
  NSCAPI::errorReturn send_notification(const char *channel, std::string &request, std::string &response);
  NSCAPI::nagiosReturn execute_query(const std::string &request, std::string &response);
  ::PB::Commands::QueryResponseMessage execute_query(const ::PB::Commands::QueryRequestMessage &);
  std::wstring execute(std::wstring password, std::wstring cmd, std::list<std::wstring> args);
  int simple_exec(std::string command, std::vector<std::string> arguments, std::list<std::string> &resp);
  int simple_query(std::string module, std::string command, std::vector<std::string> arguments, std::list<std::string> &resp);
  NSCAPI::nagiosReturn exec_command(const char *target, std::string request, std::string &response);
  // Run an exec request on one module. For a module that declared its
  // commands ("cli" in module.json) the core resolves the verb first: see
  // exec_registry. `targeted` is false for a broadcast (`any`, `all`).
  // Returns returnIgnored when the request is not for this module.
  NSCAPI::nagiosReturn exec_on_plugin(const plugin_type &plugin, bool targeted, const std::string &request, std::string &response);
  void register_submission_listener(unsigned int plugin_id, const char *channel);
  NSCAPI::nagiosReturn emit_event(const std::string &request);

  bool is_enabled(const std::string module);
  // Fetch metrics from every fetcher, append `own` (the core's own bundles:
  // `workers`, or none when [/settings/core/metrics] turns it off) and hand
  // the result to every submitter. Returns the assembled message so a caller can
  // feed non-plugin consumers from the same snapshot.
  PB::Metrics::MetricsMessage process_metrics(const std::vector<PB::Metrics::MetricsBundle> &own);

  // Ask every diagnostics producer for the sections it holds and return them
  // together, each stamped with the module that produced it. Uncapped: the
  // core's round applies the caps (diagnostics_round.hpp). A module whose
  // fetch fails costs its own sections, which come back with `error` set,
  // never the round.
  PB::Diagnostics::DiagnosticsMessage collect_diagnostics();
  bool has_diagnostics_fetchers() { return !diagnostics_fetchers_.empty(); }

  // Fold one producer's answer into `out`. `fetched` is false, with
  // `failure` saying why, when the call itself failed. On success every
  // section is stamped with `source` and `names` becomes what it returned;
  // on any failure (the call, an unreadable answer, or the module reporting
  // its whole fetch failed) the sections in `names` - what it returned last
  // time - are added with the error instead, or one section named after the
  // module when there is no last time. Static, so the contract between a
  // module and the core is tested directly.
  static void apply_diagnostics_response(const std::string &source, bool fetched, const std::string &response, const std::string &failure,
                                         std::int64_t now, std::vector<std::string> &names, PB::Diagnostics::DiagnosticsMessage &out);

  // Run one facts round: ask every producer what it has and apply what comes
  // back. `reason` is what the producers see (startup, scheduled, reload or
  // manual), so an expensive collector can decide to hand back its last
  // snapshot instead of collecting again.
  //
  // Which sets a module produces is the module's own configuration, so a set
  // it stops mentioning is dropped from the repository - that is what turning
  // a fact set off does. A module whose round failed keeps what it had.
  void process_facts(const std::string &reason);

  // Whether any loaded module produces facts at all. The boot sequence asks
  // before it schedules the refresh round, so a host with no producer pays
  // nothing for a feature nobody can use.
  bool has_facts_fetchers() { return !facts_fetchers_.empty(); }

  // Discovery: LIST the probes the loaded modules answer, or RUN one by name.
  // A serialised PB::Discovery::DiscoveryRequestMessage in (empty reads as
  // LIST), a serialised DiscoveryResponseMessage out. A RUN goes to the one
  // module that declares the probe, or - when several do - to the one the
  // request names by instance (alias) or module name; several and none named
  // is answered `ambiguous` with the candidates, never guessed. A probe
  // already running on that module answers `busy` rather than queueing.
  // Nothing the probe returns is kept.
  std::string query_discovery(const std::string &request);
  // One probe a loaded module declares, stamped with the module and the
  // instance (alias) that declares it.
  struct discovery_declaration {
    unsigned int plugin_id;
    PB::Discovery::Probe probe;
  };
  // A discovery module that could not say which probes it answers, and why.
  struct discovery_unreachable {
    std::string module;
    std::string instance;
    std::string reason;
  };
  // Ask every discovery module which probes it answers.
  void list_discovery_declarations(std::vector<discovery_declaration> &declared, std::vector<discovery_unreachable> &unreachable);
  // Log, once per clash, a probe name that more than one *module* declares.
  // The same module loaded under two aliases is not a clash.
  void warn_about_probe_clashes(const std::vector<discovery_declaration> &declared);
  // The same, for the modules loaded now: called when modules are loaded, so
  // an out-of-tree module's clash is reported when it arrives.
  void check_probe_clashes();

  // The module names (not the aliases) of every loaded plugin, in load order
  // and with a module loaded twice listed twice: the `agent` fact set is what
  // sorts and folds them.
  std::vector<std::string> get_loaded_modules();

  // The repository facts rounds write to. Also what lets unloading a module
  // take its fact sets with it.
  void set_fact_repository(const fact_repository_instance &facts) { facts_ = facts; }

  // The failed-check log execute_query records into.
  void set_failed_check_store(const failed_check_store_instance &failures) { failures_ = failures; }
  failed_check_store_instance get_failed_check_store() const { return failures_; }
  // The current state of every check, which execute_query and
  // send_notification record into.
  void set_check_state_store(const check_state_store_instance &health) { health_ = health; }
  // Where the latest metrics snapshot is read from when a failure is recorded.
  void set_metrics_snapshot_store(const metrics_snapshot_store_instance &snapshots) { snapshots_ = snapshots; }
  // Where the latest diagnostics snapshot is read from when a failure is
  // recorded.
  void set_diagnostics_snapshot_store(const diagnostics_snapshot_store_instance &diagnostics) { diagnostics_ = diagnostics; }

  // Apply one producer's response to `facts`: the sets it returned, the ones
  // it explicitly removed and the ones it says it could not collect.
  // A set the repository refuses lands in `errors` with the reason, and every
  // id the module spoke about lands in `produced` - which is what the caller
  // prunes against, so a set the module no longer mentions goes away.
  // Returns an empty string when the response could be read at all, and
  // otherwise why it could not - in which case nothing is pruned.
  //
  // Static, so the protobuf contract between a module and the core can be
  // tested directly.
  static std::string apply_facts_response(const std::string &response, unsigned int plugin_id, fact_repository &facts,
                                          std::map<std::string, std::string> &errors, std::set<std::string> &produced);

  bool enable_plugin(std::string name);
  bool disable_plugin(std::string name);

 private:
  typedef std::multimap<std::string, std::string> plugin_alias_list_type;

  boost::optional<boost::filesystem::path> find_file(const std::string &file_name);
  bool contains_plugin(plugin_alias_list_type &ret, std::string alias, std::string plugin);
  std::string get_plugin_module_name(unsigned int plugin_id);

  plugin_type add_plugin(const std::string &file_name, const std::string &alias);

  // Ask one producer for the enabled fact sets and apply what it returns.
  // Collection errors (the module said it could not collect a set) and
  // rejections (the core would not store what it returned) both end up in
  // `errors`, which is what /api/v2/facts reports per set.
  void collect_facts_from(const plugin_type &plugin, const std::string &request, std::map<std::string, std::string> &errors, std::set<std::string> &failing);
  // Log a facts problem the first time it is seen, and again only when the
  // message changes. A producer that cannot read a registry hive says so
  // every round; the log should not. `failing` collects what is still wrong
  // this round, for forget_fixed_fact_problems().
  void log_fact_problem_once(const std::string &key, const std::string &message, std::set<std::string> &failing);
  // Forget the problems that are gone, so the same failure coming back later
  // is logged again rather than swallowed by the memo.
  void forget_fixed_fact_problems(const std::set<std::string> &failing);

  plugin_alias_list_type find_all_plugins();
  plugin_alias_list_type find_all_active_plugins();
  logging::logger_instance get_logger() { return log_instance_; }
  struct plugin_status {
    std::string alias;
    std::string plugin;
    bool enabled;

    plugin_status(std::string alias, std::string plugin, bool enabled) : alias(alias), plugin(plugin), enabled(enabled) {}
    plugin_status(std::string plugin) : alias(""), plugin(plugin), enabled(true) {}
    plugin_status(const plugin_status &other) : alias(other.alias), plugin(other.plugin), enabled(other.enabled) {}

    plugin_status &operator=(const plugin_status &other) {
      this->alias = other.alias;
      this->plugin = other.plugin;
      this->enabled = other.enabled;
      return *this;
    }
  };
  plugin_status parse_plugin(std::string key);

  static std::string get_plugin_file(const std::string &key) {
#ifdef WIN32
    return key + ".dll";
#else
    return "lib" + key + ".so";
#endif
  }

 public:
  // Resolve the caller subject (`module[:principal]`) from a request
  // header's metadata. Exposed as a public static so the policy decision
  // point in execute_query / exec_command can call it, and so unit tests
  // can exercise it without spinning up a full plugin_manager.
  //
  // Reads `nscp.caller_plugin_id` (stamped by nscapi::core_helper) and
  // resolves it to a module name via the trusted plugin_cache. Reads
  // `nscp.principal` verbatim. Returns "*" for the module when the
  // plugin id is missing or unresolved, so a strict allow-list catches
  // the unknown-caller case explicitly.
  static std::string extract_subject_from_header(const PB::Common::Header &header, plugin_cache *cache);

  // What a finished query is recorded in: the failed-check log and the check
  // states. Called from execute_query (see the definitions).
  void record_results(const PB::Commands::QueryRequestMessage &request, const PB::Commands::QueryResponseMessage &response, const std::string &subject);
  void record_health(const PB::Commands::QueryRequestMessage &request, const PB::Commands::QueryResponseMessage &response, const std::string &subject);
  // The same for a submission, which only the check states care about.
  void record_submission(const std::string &request);
  void record_failures(const PB::Commands::QueryRequestMessage &request, const PB::Commands::QueryResponseMessage &response, const std::string &subject);
  void record_dispatch_failure(const plugin_type &plugin, const PB::Commands::QueryRequestMessage &request, const std::string &subject);

  // The subscribers an event message is delivered to: each one that listens
  // for any line's event, once, in the order first seen. A message carries a
  // line per record (a real-time filter sends one per CPU core, say) and every
  // module's onEvent() walks all of them, so delivering it once per matching
  // line handed each subscriber N copies of N lines. `lookup` is the listener
  // table for one event name; it may throw, which the caller reports.
  static std::list<plugin_type> event_subscribers_for(const PB::Commands::EventMessage &message,
                                                      const std::function<std::list<plugin_type>(const std::string &)> &lookup,
                                                      std::list<std::string> *unmatched = nullptr);

  static bool is_module(const boost::filesystem::path &file) {
#ifdef WIN32
    return boost::ends_with(file.string(), ".dll");
#else
    return boost::ends_with(file.string(), ".so");
#endif
  }
  // A ".zip module": an archive carrying a module.json, which find_file() and
  // only_load_module() load as a zip_plugin. Kept apart from is_module(), whose
  // callers (the boot-time module listing) mean a native shared library.
  static bool is_module_bundle(const boost::filesystem::path &file) { return boost::algorithm::ends_with(file.string(), ".zip"); }
  static boost::filesystem::path get_filename(boost::filesystem::path folder, std::string module);
  static std::string file_to_module(const boost::filesystem::path &file) {
    std::string str = file.string();
#ifdef WIN32
    if (boost::ends_with(str, ".dll")) str = str.substr(0, str.size() - 4);
#else
    if (boost::ends_with(str, ".so")) str = str.substr(0, str.size() - 3);
    if (boost::starts_with(str, "lib")) str = str.substr(3);
#endif
    return str;
  }
};

typedef std::shared_ptr<plugin_manager> plugin_mgr_instance;

}  // namespace core
}  // namespace nsclient
