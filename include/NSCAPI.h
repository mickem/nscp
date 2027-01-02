// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

namespace NSCAPI {
namespace query_return_codes {
const int returnOK = 0;
const int returnWARN = 1;
const int returnCRIT = 2;
const int returnUNKNOWN = 3;
}  // namespace query_return_codes
namespace exec_return_codes {
const int returnOK = 0;
const int returnERROR = 4;
}  // namespace exec_return_codes

namespace api_return_codes {
const int isSuccess = 1;
const int hasFailed = 0;
}  // namespace api_return_codes

namespace cmd_return_codes {
const int isSuccess = 1;
const int hasFailed = 0;
const int returnIgnored = -1;
}  // namespace cmd_return_codes
namespace bool_return {
const int istrue = 1;
const int isfalse = 0;
}  // namespace bool_return

const int normalStart = 0;
const int dontStart = 1;
const int reloadStart = 2;
const int isInvalidBufferLen = -2;

const int target_module = 1;
const int target_any = 0;

// Module flags, as reported by the optional NSGetModuleFlags export. A module
// built before the export existed simply does not have it, and the core reads
// no flags for it - so "none" has to stay the meaning of a missing export.
namespace module_flags {
const int none = 0;
// The module is experimental: it works, but its commands, options or output
// may still change. Declared as "experimental": true in module.json.
const int experimental = 0x01;
}  // namespace module_flags

namespace message {
const int processed = 0x01;
const int routed = 0x02;
const int ignored = 0x04;
const int digested = 0x08;
const int modified = 0x10;
const int hasFailed = 0;
}  // namespace message

typedef int nagiosReturn;
typedef int boolReturn;
typedef int errorReturn;
typedef int settings_type;
typedef int moduleLoadMode;

// Settings types
const int settings_default = 0;
const int settings_registry = 1;
const int settings_inifile = 2;

// Various message Types
namespace log_level {
typedef int level;
const int off = 0;       // Used to disable logging
const int critical = 1;  // Critical error
const int error = 10;    // Error
const int warning = 50;  // Warning			<<< Default for command line interface
// const int log = 100;	// Log message		<<< Default for service
const int info = 150;      // information
const int debug = 500;     // Debug messages	<<< Default for test
const int trace = 1000;    // Trace messages
const int ignore = 5000;   // Ignored level (used for controlling states)
const int unknown = 9999;  // Ignored level (used for controlling states)
}  // namespace log_level

typedef log_level::level messageTypes;  // Message type

inline bool api_ok(const NSCAPI::errorReturn &e) { return e == NSCAPI::api_return_codes::isSuccess; }
}  // namespace NSCAPI

namespace nscapi {
namespace core_api {

typedef void (*FUNPTR)();
typedef FUNPTR(lpNSAPILoader)(const char *);

typedef void (*lpNSAPIDestroyBuffer)(char **);

typedef NSCAPI::errorReturn (*lpNSAPIGetApplicationName)(char *, unsigned int);
typedef NSCAPI::errorReturn (*lpNSAPIGetApplicationVersionStr)(char *, unsigned int);
typedef NSCAPI::errorReturn (*lpNSAPIExpandPath)(const char *, char *, unsigned int);
typedef NSCAPI::errorReturn (*lpNSAPIReload)(const char *module);
typedef NSCAPI::log_level::level (*lpNSAPIGetLoglevel)();
typedef NSCAPI::errorReturn (*lpNSAPISettingsQuery)(const char *, const unsigned int, char **, unsigned int *);
typedef NSCAPI::errorReturn (*lpNSAPIRegistryQuery)(const char *, const unsigned int, char **, unsigned int *);

typedef void (*lpNSAPIMessage)(const char *, unsigned int);
typedef void (*lpNSAPISimpleMessage)(const char *, int, const char *, int, const char *);

typedef NSCAPI::nagiosReturn (*lpNSAPIInject)(const char *, const unsigned int, char **, unsigned int *);
typedef NSCAPI::nagiosReturn (*lpNSAPIExecCommand)(const char *target, const char *request, const unsigned int request_len, char **response,
                                                   unsigned int *response_len);
typedef NSCAPI::errorReturn (*lpNSAPINotify)(const char *channel, const char *buffer, unsigned int buffer_len, char **result_buffer,
                                             unsigned int *result_buffer_len);

// TODO: investigate
typedef NSCAPI::boolReturn (*lpNSAPICheckLogMessages)(int);

// TODO: convert and re-add these
typedef NSCAPI::errorReturn (*lpNSAPIEncrypt)(unsigned int, const wchar_t *, unsigned int, wchar_t *, unsigned int *);
typedef NSCAPI::errorReturn (*lpNSAPIDecrypt)(unsigned int, const wchar_t *, unsigned int, wchar_t *, unsigned int *);

typedef NSCAPI::errorReturn (*lpNSCAPIEmitEvent)(const char *, int);

typedef NSCAPI::errorReturn (*lpNSAPIStorageQuery)(const char *, const unsigned int, char **, unsigned int *);

// Host tags: set (or with an empty value remove) a key=value fact about this
// host, and fetch the full tag map as a JSON object (free with
// NSAPIDestroyBuffer).
typedef NSCAPI::errorReturn (*lpNSAPISetTag)(const char *, const char *);
typedef NSCAPI::errorReturn (*lpNSAPIGetTags)(char **, unsigned int *);

// Host facts: the opt-in inventory document (see service/fact_repository.hpp).
// One query entry point, taking a serialised PB::Facts::FactsRequestMessage
// (GET with an optional dotted path, or REFRESH) and returning a
// PB::Facts::FactsResponseMessage (free with NSAPIDestroyBuffer). Read only:
// facts are produced through fetchFacts on a schedule the core drives, so
// there is no push-style counterpart to NSAPISetTag and what each module's own
// configuration enables stays authoritative.
typedef NSCAPI::errorReturn (*lpNSAPIFactsQuery)(const char *, const unsigned int, char **, unsigned int *);

// The failed-check log (see service/failed_check_store.hpp): the last N check
// results that did not come back OK, whatever transport asked for them. One
// query entry point taking a serialised PB::Failures::FailuresRequestMessage
// (GET with an optional since/limit window, or CLEAR) and returning a
// PB::Failures::FailuresResponseMessage (free with NSAPIDestroyBuffer). What is
// recorded is the core's decision on every dispatch; a caller only reads.
typedef NSCAPI::errorReturn (*lpNSAPIFailuresQuery)(const char *, const unsigned int, char **, unsigned int *);

// System health (see service/check_state_store.hpp): the current state of
// every check that passes through the agent, and the worst of them. Takes a
// serialised PB::Health::HealthRequestMessage and returns a
// PB::Health::HealthResponseMessage (free with NSAPIDestroyBuffer). Read only:
// what is tracked is the core's decision on every result.
typedef NSCAPI::errorReturn (*lpNSAPIHealthQuery)(const char *, const unsigned int, char **, unsigned int *);

// The latest diagnostics snapshot (see service/diagnostics_snapshot.hpp): the
// tables the core last collected from the producing modules. Takes a serialised
// PB::Diagnostics::DiagnosticsRequestMessage (all sections, or one by name) and
// returns a PB::Diagnostics::DiagnosticsResponseMessage (free with
// NSAPIDestroyBuffer). Read only, and it never triggers a collection.
typedef NSCAPI::errorReturn (*lpNSAPIDiagnosticsQuery)(const char *, const unsigned int, char **, unsigned int *);

// Discovery (see libs/protobuf/discovery.proto): named probes an administrator
// asks about this host, answered at once and kept nowhere. Takes a serialised
// PB::Discovery::DiscoveryRequestMessage (LIST the probes the loaded modules
// answer, or RUN one by name) and returns a DiscoveryResponseMessage (free
// with NSAPIDestroyBuffer). The core routes a RUN to the module that declares
// the probe, runs at most one of each probe at a time, and stores nothing.
typedef NSCAPI::errorReturn (*lpNSAPIDiscoveryQuery)(const char *, const unsigned int, char **, unsigned int *);

// Change one logging option at runtime. Takes the same strings as the --log
// command line switch: a severity ("debug", "trace", ...) or a log-driver
// option ("console", "no-console", "oneline", "no-std-err"). A module that
// draws its own console (CommandClient's prompt) uses "no-console" to stop the
// core writing over it.
typedef NSCAPI::errorReturn (*lpNSAPISetLogOption)(const char *);

}  // namespace core_api

namespace plugin_api {
typedef NSCAPI::errorReturn (*lpGetName)(char *, unsigned int);
typedef NSCAPI::errorReturn (*lpGetDescription)(char *, unsigned int);
typedef NSCAPI::errorReturn (*lpModuleHelperInit)(unsigned int, ::nscapi::core_api::lpNSAPILoader f);
typedef NSCAPI::errorReturn (*lpGetVersion)(int *major, int *minor, int *revision);
// Optional: modules generated before this export existed do not have it.
typedef NSCAPI::errorReturn (*lpGetFlags)(int *flags);
// Optional, like lpGetFlags: the module's category from module.json.
typedef NSCAPI::errorReturn (*lpGetCategory)(char *, unsigned int);
typedef NSCAPI::errorReturn (*lpDeleteBuffer)(char **buffer);

typedef NSCAPI::errorReturn (*lpLoadModule)(unsigned int plugin_id, const char *alias, int mode);
typedef NSCAPI::errorReturn (*lpStartModule)(unsigned int plugin_id);
typedef NSCAPI::errorReturn (*lpPrepareShutdown)(unsigned int plugin_id);
typedef NSCAPI::errorReturn (*lpUnLoadModule)(unsigned int plugin_id);

typedef NSCAPI::errorReturn (*lpHasCommandHandler)(unsigned int plugin_id);
typedef NSCAPI::errorReturn (*lpHandleCommand)(unsigned int plugin_id, const char *in_buffer, const unsigned int in_buffer_len, char **out_buffer,
                                               unsigned int *out_buffer_len);

typedef NSCAPI::errorReturn (*lpHasMessageHandler)(unsigned int plugin_id);
typedef NSCAPI::errorReturn (*lpHandleMessage)(unsigned int plugin_id, const char *buffer, const unsigned int buffer_len);

typedef NSCAPI::errorReturn (*lpHasNotificationHandler)(unsigned int plugin_id);
typedef NSCAPI::errorReturn (*lpHandleNotification)(unsigned int plugin_id, const char *channel, const char *buffer, unsigned int buffer_len,
                                                    char **result_buffer, unsigned int *result_buffer_len);

typedef NSCAPI::errorReturn (*lpHasRoutingHandler)(unsigned int plugin_id);
typedef NSCAPI::errorReturn (*lpRouteMessage)(unsigned int plugin_id, const char *channel, const char *buffer, unsigned int buffer_len,
                                              char **new_channel_buffer, char **new_buffer, unsigned int *new_buffer_len);

typedef NSCAPI::errorReturn (*lpCommandLineExec)(unsigned int plugin_id, const int targetFlag, const char *in_buffer, const unsigned int in_buffer_len,
                                                 char **out_buffer, unsigned int *out_buffer_len);

typedef NSCAPI::errorReturn (*lpHandleSchedule)(unsigned int plugin_id, const char *in_buffer, const unsigned int in_buffer_len);

typedef NSCAPI::errorReturn (*lpFetchMetrics)(unsigned int plugin_id, char **return_buffer, unsigned int *return_buffer_len);
// Facts producer. The request says why the core is asking this round; the
// response carries the sets the module produced and, per set, why one it
// produces could not be collected. Serialised PB::Facts::FactsQueryMessage and
// PB::Facts::FactsMessage, like every other payload that crosses this ABI.
typedef NSCAPI::errorReturn (*lpFetchFacts)(unsigned int plugin_id, const char *request_buffer, const unsigned int request_buffer_len, char **return_buffer,
                                            unsigned int *return_buffer_len);
typedef NSCAPI::errorReturn (*lpSubmitMetrics)(unsigned int plugin_id, const char *buffer, const unsigned int buffer_len);
// Diagnostics producer, the same shape as lpFetchMetrics: no request, a
// serialised PB::Diagnostics::DiagnosticsMessage back. Must be cheap - it hands
// over what the module already holds - because the core calls it on its
// maintenance thread every `diagnostics interval`. Optional: a module built
// before diagnostics existed has no NSFetchDiagnostics export and is simply not
// asked.
typedef NSCAPI::errorReturn (*lpFetchDiagnostics)(unsigned int plugin_id, char **return_buffer, unsigned int *return_buffer_len);
// Discovery producer: a serialised PB::Discovery::DiscoveryRequestMessage in
// (LIST, or RUN one probe), a DiscoveryResponseMessage back. Called only when
// an administrator asks, never on a schedule. Optional: a module that declares
// no "discovery" in module.json has no NSFetchDiscovery export.
typedef NSCAPI::errorReturn (*lpFetchDiscovery)(unsigned int plugin_id, const char *request_buffer, const unsigned int request_buffer_len,
                                                char **return_buffer, unsigned int *return_buffer_len);

typedef NSCAPI::errorReturn (*lpOnEvent)(unsigned int plugin_id, const char *buffer, const unsigned int buffer_len);
}  // namespace plugin_api
}  // namespace nscapi
