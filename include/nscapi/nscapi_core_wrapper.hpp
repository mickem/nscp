// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <NSCAPI.h>

#include <map>
#include <nscapi/dll_defines.hpp>
#include <string>

namespace nscapi {
class core_wrapper_impl;
class NSCAPI_EXPORT core_wrapper {
  core_wrapper_impl *pimpl;
  core_api::lpNSAPIGetApplicationName fNSAPIGetApplicationName;
  core_api::lpNSAPIGetApplicationVersionStr fNSAPIGetApplicationVersionStr;
  core_api::lpNSAPIMessage fNSAPIMessage;
  core_api::lpNSAPISimpleMessage fNSAPISimpleMessage;
  core_api::lpNSAPIInject fNSAPIInject;
  core_api::lpNSAPIExecCommand fNSAPIExecCommand;
  core_api::lpNSAPIDestroyBuffer fNSAPIDestroyBuffer;
  core_api::lpNSAPINotify fNSAPINotify;
  core_api::lpNSAPIReload fNSAPIReload;
  core_api::lpNSAPICheckLogMessages fNSAPICheckLogMessages;
  core_api::lpNSAPISettingsQuery fNSAPISettingsQuery;
  core_api::lpNSAPIExpandPath fNSAPIExpandPath;
  core_api::lpNSAPIGetLoglevel fNSAPIGetLoglevel;
  core_api::lpNSAPIRegistryQuery fNSAPIRegistryQuery;
  core_api::lpNSCAPIEmitEvent fNSCAPIEmitEvent;
  core_api::lpNSAPIStorageQuery fNSAPIStorageQuery;
  core_api::lpNSAPISetTag fNSAPISetTag;
  core_api::lpNSAPIGetTags fNSAPIGetTags;
  core_api::lpNSAPISetLogOption fNSAPISetLogOption;
  core_api::lpNSAPIFactsQuery fNSAPIFactsQuery;
  core_api::lpNSAPIFailuresQuery fNSAPIFailuresQuery;
  core_api::lpNSAPIHealthQuery fNSAPIHealthQuery;
  core_api::lpNSAPIDiagnosticsQuery fNSAPIDiagnosticsQuery;
  core_api::lpNSAPIDiscoveryQuery fNSAPIDiscoveryQuery;

 public:
  core_wrapper();
  ~core_wrapper();

  std::string expand_path(std::string value) const;

  NSCAPI::errorReturn settings_query(const char *request, const unsigned int request_len, char **response, unsigned int *response_len) const;
  bool settings_query(const std::string request, std::string &response) const;

  // Helper functions for calling into the core
  std::string getApplicationName(void) const;
  std::string getApplicationVersionString(void) const;

  void log(NSCAPI::nagiosReturn msgType, std::string file, int line, std::string message) const;
  void log(std::string message) const;
  bool should_log(NSCAPI::nagiosReturn msgType) const;
  NSCAPI::log_level::level get_loglevel() const;
  void DestroyBuffer(char **buffer) const;
  NSCAPI::nagiosReturn query(const char *request, const unsigned int request_len, char **response, unsigned int *response_len) const;
  bool query(const std::string &request, std::string &result) const;

  NSCAPI::nagiosReturn exec_command(const char *target, const char *request, const unsigned int request_len, char **response, unsigned int *response_len) const;
  bool exec_command(const std::string target, std::string request, std::string &result) const;

  NSCAPI::errorReturn submit_message(const char *channel, const char *request, const unsigned int request_len, char **response,
                                     unsigned int *response_len) const;
  NSCAPI::errorReturn emit_event(const char *request, const unsigned int request_len) const;
  NSCAPI::errorReturn emit_event(std::string &request) const;
  bool submit_message(std::string channel, std::string request, std::string &response) const;
  bool reload(std::string module) const;

  bool checkLogMessages(int type);

  NSCAPI::errorReturn registry_query(const char *request, const unsigned int request_len, char **response, unsigned int *response_len) const;
  bool registry_query(const std::string request, std::string &response) const;

  NSCAPI::errorReturn storage_query(const char *request, const unsigned int request_len, char **response, unsigned int *response_len) const;
  bool storage_query(const std::string request, std::string &response) const;

  // Host tags: small key=value facts about this host kept in a central
  // repository in the core (consumed by e.g. the web UI and the fleet sync).
  // set_tag with an empty value removes the tag. Both degrade gracefully
  // (return false / "{}") on cores that predate the tag API; set_tag also
  // returns false when the core rejected the tag (oversized key/value, or
  // the repository is at its tag cap).
  bool set_tag(const std::string &key, const std::string &value) const;
  // The full tag map as a JSON object string, e.g. {"drives":"c:,d:"}. Right
  // for a passthrough consumer (the web tags controller); a module that wants
  // to read tags should prefer the typed get_tags() below.
  std::string get_tags_json() const;

  // Host facts: the opt-in inventory document the core collects from modules
  // on a schedule. Read only - a producer publishes through fetchFacts, not
  // through a setter - and, like the tag calls, degrading gracefully on a core
  // that predates the API.
  //
  // The answer is a serialised PB::Facts::FactsResponseMessage, carrying the
  // document (or the subtree at `path`, plus a `found` flag) and what a
  // consumer needs to render and cache it: the revision, when the last round
  // ran, which sets are enabled and which of them failed to collect. Empty
  // when the core does not know the call.
  //
  // Handed back as bytes rather than a parsed message so the wrapper - which
  // is linked into every module - stays a thin shim over the ABI, exactly as
  // the registry, settings and metrics calls beside it do.
  std::string get_facts(const std::string &path = "") const;
  // Run a facts round now (the `manual` reason). False on a core without the
  // API, or when the round could not be run.
  bool refresh_facts() const;

  // The failed-check log: the last N non-OK check results the core
  // dispatched, whoever asked for them. Read only, and degrading gracefully
  // (empty string / false) on a core that predates the call.
  //
  // The answer is a serialised PB::Failures::FailuresResponseMessage: the
  // entries newest first (each one the check's response payload, with
  // structured perf data, plus who asked and when), and how the log is
  // configured. `since` is the last index the caller has seen (0 for
  // everything); `limit` caps the count (0 for no cap). Bytes rather than a
  // parsed message, for the same reason get_facts() is.
  std::string get_failures(unsigned long long since = 0, unsigned int limit = 0) const;
  // One entry, with `context.metrics` filled from the snapshot it was
  // recorded with. The same envelope as get_failures(), with that entry or -
  // when the store no longer holds it - none.
  std::string get_failure_context(unsigned long long index) const;
  // Drop every entry. The same envelope as get_failures(), with `removed`
  // set and no entries; empty on a core without the API.
  std::string clear_failures() const;

  // System health: the overall status and the failing checks (every check with
  // `include_ok`). A serialised PB::Health::HealthResponseMessage, or an empty
  // string on a core that predates the call.
  std::string get_health(bool include_ok = false) const;

  // The latest diagnostics snapshot: the tables the core collected from the
  // producing modules on its last diagnostics round. A serialised
  // PB::Diagnostics::DiagnosticsResponseMessage, with every section or only
  // the one named `section`, plus whether diagnostics are collected at all.
  // Never triggers a collection. Empty on a core without the call.
  std::string get_diagnostics(const std::string &section = "") const;

  // Discovery: the probes the loaded modules answer, or one probe's answer,
  // as a serialised PB::Discovery::DiscoveryResponseMessage. A probe runs
  // only when this is called - never on a schedule - and the core keeps
  // nothing it returns. Empty on a core without the call.
  std::string list_discovery() const;
  // `module` picks which module answers when several do: the instance
  // (alias) it was loaded under, or its module name. Empty asks the only one.
  std::string run_discovery(const std::string &probe, const std::string &module = "") const;

  // Change one logging option at runtime; takes the same strings as the --log
  // switch (a severity, or a driver option such as "no-console"). Returns
  // false on a core that predates the call. A module that paints its own
  // console uses "no-console" so the core stops writing to stdout underneath
  // it - see CommandClient's interactive prompt.
  bool set_log_option(const std::string &option) const;
  // The full tag map, typed. Parses the JSON once here so a consuming module
  // does not have to link a JSON parser just to read what a sibling published.
  std::map<std::string, std::string> get_tags() const;
  // Parse the flat {"k":"v",...} object get_tags_json() returns into a map.
  // Deliberately not a general JSON parser: it handles exactly that shape plus
  // standard string escapes, and returns what it has parsed so far on anything
  // unexpected. Static and core-free so it can be unit tested directly.
  static std::map<std::string, std::string> parse_tags_json(const std::string &json);

  bool load_endpoints(core_api::lpNSAPILoader f);
  void set_alias(const std::string default_alias, const std::string alias);
};
}  // namespace nscapi