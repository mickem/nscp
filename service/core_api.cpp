// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "core_api.h"

#include <config.h>
#include <string.h>

#include <boost/json.hpp>
#include <nscapi/nscapi_helper.hpp>
#include <settings/settings_core.hpp>

#include "NSClient++.h"
#ifdef _WIN32
#include <win/service_control.hpp>
#endif
#include <nscapi/protobuf/facts.hpp>
#include <nscapi/protobuf/diagnostics.hpp>
#include <nscapi/protobuf/failures.hpp>
#include <nscapi/protobuf/health.hpp>
#include <nscapi/protobuf/settings.hpp>
#include <nsclient/logger/logger.hpp>

#include "registry_query_handler.hpp"
#include "settings_query_handler.hpp"
#include "storage_query_handler.hpp"

#define LOG_ERROR(core, msg)                                    \
  {                                                             \
    core->get_logger()->error("core", __FILE__, __LINE__, msg); \
  }

extern std::shared_ptr<NSClient> mainClient;  // Global core instance forward declaration.

NSCAPI::errorReturn NSAPIExpandPath(const char *key, char *buffer, unsigned int bufLen) {
  // Nothing may be thrown across this boundary: modules reach it through a
  // function pointer from a separately compiled DLL, and unwinding into one is
  // undefined. Now that an unknown ${token} is reported rather than silently
  // resolved, catch it here, log what was wrong with it, and answer with a
  // plain failure code - nscapi::core_wrapper::expand_path turns that back
  // into an exception on the caller's own side of the boundary, where
  // settings_registry::notify() catches it and names the key being configured.
  try {
    return nscapi::plugin_helper::wrapReturnString(buffer, bufLen, mainClient->get_path()->expand_path(key), NSCAPI::api_return_codes::isSuccess);
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, std::string("Failed to expand path: ") + e.what());
    return NSCAPI::api_return_codes::hasFailed;
  } catch (...) {
    LOG_ERROR(mainClient, std::string("Failed to expand path: ") + (key == nullptr ? "" : key));
    return NSCAPI::api_return_codes::hasFailed;
  }
}

NSCAPI::errorReturn NSAPIGetApplicationName(char *buffer, unsigned int bufLen) {
  return nscapi::plugin_helper::wrapReturnString(buffer, bufLen, utf8::cvt<std::string>(APPLICATION_NAME), NSCAPI::api_return_codes::isSuccess);
}
NSCAPI::errorReturn NSAPIGetApplicationVersionStr(char *buffer, unsigned int bufLen) {
  return nscapi::plugin_helper::wrapReturnString(buffer, bufLen, utf8::cvt<std::string>(CURRENT_SERVICE_VERSION), NSCAPI::api_return_codes::isSuccess);
}
void NSAPISimpleMessage(const char *module, int loglevel, const char *file, int line, const char *message) {
  if (loglevel == NSCAPI::log_level::critical) {
    mainClient->get_logger()->critical(module, file, line, message);
  } else if (loglevel == NSCAPI::log_level::error) {
    mainClient->get_logger()->error(module, file, line, message);
  } else if (loglevel == NSCAPI::log_level::warning) {
    mainClient->get_logger()->warning(module, file, line, message);
  } else if (loglevel == NSCAPI::log_level::info) {
    mainClient->get_logger()->info(module, file, line, message);
  } else if (loglevel == NSCAPI::log_level::debug) {
    mainClient->get_logger()->debug(module, file, line, message);
  } else if (loglevel == NSCAPI::log_level::trace) {
    mainClient->get_logger()->trace(module, file, line, message);
  } else {
    mainClient->get_logger()->critical(module, file, line, "Invalid log level for: " + std::string(message));
  }
}
void NSAPIMessage(const char *data, unsigned int count) {
  std::string message(data, count);
  mainClient->get_logger()->raw(message);
}
void NSAPIStopServer(void) { mainClient->get_service_control().stop(); }
NSCAPI::nagiosReturn NSAPIInject(const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer, unsigned int *response_buffer_len) {
  std::string request(request_buffer, request_buffer_len), response;
  NSCAPI::nagiosReturn ret = mainClient->get_plugin_manager()->execute_query(request, response);
  *response_buffer_len = static_cast<unsigned int>(response.size());
  if (response.empty())
    *response_buffer = NULL;
  else {
    *response_buffer = new char[*response_buffer_len + 10];
    memcpy(*response_buffer, response.c_str(), *response_buffer_len);
  }
  return ret;
}

NSCAPI::nagiosReturn NSAPIExecCommand(const char *target, const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer,
                                      unsigned int *response_buffer_len) {
  std::string request(request_buffer, request_buffer_len), response;
  NSCAPI::nagiosReturn ret = mainClient->get_plugin_manager()->exec_command(target, request, response);
  *response_buffer_len = static_cast<unsigned int>(response.size());
  if (response.empty())
    *response_buffer = NULL;
  else {
    *response_buffer = new char[*response_buffer_len + 10];
    memcpy(*response_buffer, response.c_str(), *response_buffer_len);
  }
  return ret;
}

NSCAPI::boolReturn NSAPICheckLogMessages(int loglevel) {
  if (loglevel == NSCAPI::log_level::critical) {
    return mainClient->get_logger()->should_critical();
  } else if (loglevel == NSCAPI::log_level::error) {
    return mainClient->get_logger()->should_error();
  } else if (loglevel == NSCAPI::log_level::warning) {
    return mainClient->get_logger()->should_warning();
  } else if (loglevel == NSCAPI::log_level::info) {
    return mainClient->get_logger()->should_info();
  } else if (loglevel == NSCAPI::log_level::debug) {
    return mainClient->get_logger()->should_debug();
  } else if (loglevel == NSCAPI::log_level::trace) {
    return mainClient->get_logger()->should_trace();
  } else {
    return true;
  }
}

NSCAPI::errorReturn NSAPISettingsQuery(const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer,
                                       unsigned int *response_buffer_len) {
  try {
    PB::Settings::SettingsRequestMessage request;
    PB::Settings::SettingsResponseMessage response;
    request.ParseFromArray(request_buffer, request_buffer_len);

    nsclient::core::settings_query_handler sqr(mainClient, request);
    sqr.parse(response);
    *response_buffer_len = static_cast<unsigned int>(response.ByteSizeLong());
    *response_buffer = new char[*response_buffer_len + 10];
    response.SerializeToArray(*response_buffer, *response_buffer_len);
    return NSCAPI::api_return_codes::isSuccess;
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, "Settings query error: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR(mainClient, "Unknown settings query error");
  }
  return NSCAPI::api_return_codes::hasFailed;
}
NSCAPI::errorReturn NSAPIRegistryQuery(const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer,
                                       unsigned int *response_buffer_len) {
  try {
    std::string response_string;
    PB::Registry::RegistryRequestMessage request;
    PB::Registry::RegistryResponseMessage response;
    request.ParseFromArray(request_buffer, request_buffer_len);
    nsclient::core::registry_query_handler rqh(mainClient->get_path(), mainClient->get_plugin_manager(), mainClient->get_logger(), request);
    rqh.parse(response);

    *response_buffer_len = static_cast<unsigned int>(response.ByteSizeLong());
    *response_buffer = new char[*response_buffer_len + 10];
    response.SerializeToArray(*response_buffer, *response_buffer_len);
  } catch (settings::settings_exception &e) {
    LOG_ERROR(mainClient, "Failed query: " + utf8::utf8_from_native(e.what()));
    return NSCAPI::api_return_codes::hasFailed;
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, "Failed query: " + utf8::utf8_from_native(e.what()));
    return NSCAPI::api_return_codes::hasFailed;
  } catch (...) {
    LOG_ERROR(mainClient, "Failed query");
    return NSCAPI::api_return_codes::hasFailed;
  }
  return NSCAPI::api_return_codes::isSuccess;
}

NSCAPI::errorReturn NSCAPIStorageQuery(const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer,
                                       unsigned int *response_buffer_len) {
  try {
    PB::Storage::StorageRequestMessage request;
    PB::Storage::StorageResponseMessage response;
    request.ParseFromArray(request_buffer, request_buffer_len);

    nsclient::core::storage_query_handler sqr(mainClient->get_storage_manager(), mainClient->get_plugin_manager(), mainClient->get_logger(), request);
    sqr.parse(response);
    *response_buffer_len = static_cast<unsigned int>(response.ByteSizeLong());
    *response_buffer = new char[*response_buffer_len + 10];
    response.SerializeToArray(*response_buffer, *response_buffer_len);
    return NSCAPI::api_return_codes::isSuccess;
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, "Storage query error: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR(mainClient, "Unknown settings query error");
  }
  return NSCAPI::api_return_codes::hasFailed;
}

NSCAPI::errorReturn NSAPIReload(const char *module) { return mainClient->reload(module); }

NSCAPI::errorReturn NSAPISetLogOption(const char *option) {
  try {
    if (option == nullptr) return NSCAPI::api_return_codes::hasFailed;
    const std::string key = option;
    if (key.empty()) return NSCAPI::api_return_codes::hasFailed;
    mainClient->get_logger()->set_log_level(key);
    return NSCAPI::api_return_codes::isSuccess;
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, "Failed to set log option: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR(mainClient, "Unknown error setting log option");
  }
  return NSCAPI::api_return_codes::hasFailed;
}

NSCAPI::errorReturn NSAPISetTag(const char *key, const char *value) {
  try {
    if (key == nullptr) return NSCAPI::api_return_codes::hasFailed;
    const std::string tag_key = key;
    if (tag_key.empty()) return NSCAPI::api_return_codes::hasFailed;
    const std::string tag_value = value == nullptr ? "" : value;
    // A dropped tag must be diagnosable: say why at debug and report the
    // failure to the caller instead of a silent isSuccess. A benign no-op
    // (re-setting the same value) is still success.
    const auto result = mainClient->get_tag_repository()->set(tag_key, tag_value);
    if (result == nsclient::core::tag_repository::set_result::rejected) {
      if (tag_key.size() > nsclient::core::tag_repository::max_key_length || tag_value.size() > nsclient::core::tag_repository::max_value_length) {
        mainClient->get_logger()->debug("core", __FILE__, __LINE__,
                                        "Ignoring oversized tag '" + tag_key.substr(0, 64) + "': keys are capped at " +
                                            std::to_string(nsclient::core::tag_repository::max_key_length) + " and values at " +
                                            std::to_string(nsclient::core::tag_repository::max_value_length) + " bytes");
      } else {
        mainClient->get_logger()->debug("core", __FILE__, __LINE__,
                                        "Ignoring tag '" + tag_key.substr(0, 64) + "': the tag repository is full (max " +
                                            std::to_string(nsclient::core::tag_repository::max_tags) + " tags)");
      }
      return NSCAPI::api_return_codes::hasFailed;
    }
    return NSCAPI::api_return_codes::isSuccess;
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, "Failed to set tag: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR(mainClient, "Failed to set tag");
  }
  return NSCAPI::api_return_codes::hasFailed;
}

NSCAPI::errorReturn NSAPIGetTags(char **response_buffer, unsigned int *response_buffer_len) {
  try {
    boost::json::object root;
    for (const auto &tag : mainClient->get_tag_repository()->get_all()) {
      root[tag.first] = tag.second;
    }
    const std::string response = boost::json::serialize(root);
    *response_buffer_len = static_cast<unsigned int>(response.size());
    *response_buffer = new char[*response_buffer_len + 10];
    memcpy(*response_buffer, response.c_str(), *response_buffer_len);
    return NSCAPI::api_return_codes::isSuccess;
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, "Failed to get tags: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR(mainClient, "Failed to get tags");
  }
  return NSCAPI::api_return_codes::hasFailed;
}

namespace {
// The facts envelope every command returns: the document (or the subtree asked
// for), plus what a consumer needs to render and cache it - the revision it
// can poll on, when the last round ran, when each set's values were actually
// gathered, which sets are enabled, and which of them could not be collected.
void build_facts_response(const std::string &path, PB::Facts::FactsResponseMessage::Response *payload) {
  const nsclient::core::fact_repository_instance facts = mainClient->get_fact_repository();
  payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
  payload->set_revision(facts->get_revision());
  payload->set_collected(facts->get_collected());
  for (const std::string &id : facts->get_enabled()) payload->add_enabled(id);
  for (const std::pair<const std::string, std::string> &error : facts->get_errors()) {
    PB::Common::KeyValue *entry = payload->add_errors();
    entry->set_key(error.first);
    entry->set_value(error.second);
  }
  // Per set, when its values were read off the machine. Always the whole map,
  // even for a subtree request: a consumer showing `storage.volumes` still
  // wants to say how old that reading is.
  for (const std::pair<const std::string, std::string> &when : facts->get_gathered()) {
    PB::Common::KeyValue *entry = payload->add_gathered();
    entry->set_key(when.first);
    entry->set_value(when.second);
  }
  if (path.empty()) {
    *payload->mutable_facts()->mutable_object_value() = facts->get_all();
    return;
  }
  // A subtree the document does not have is not an error here: the REST layer
  // turns `found: false` into a 404 and the console prints "no such path".
  payload->set_path(path);
  const boost::optional<PB::Facts::Value> subtree = facts->get(path);
  payload->set_found(subtree.is_initialized());
  if (subtree.is_initialized()) *payload->mutable_facts() = subtree.value();
}
}  // namespace

// Read side of the facts repository, shaped like the other query entry points:
// a serialised request in, a serialised response out.
//
//   GET                      the whole document
//   GET, path "software"     one subtree
//   REFRESH                  run a round, then the document
//
// There is no set command on purpose. Facts are produced by fetchFacts on the
// core's schedule from what each producing module's own configuration enables,
// so a module cannot push inventory the operator did not ask for.
NSCAPI::errorReturn NSAPIFactsQuery(const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer,
                                    unsigned int *response_buffer_len) {
  try {
    PB::Facts::FactsRequestMessage::Request::Command command = PB::Facts::FactsRequestMessage::Request::GET;
    std::string path;
    // An empty request is "get the whole document": the console's bare `facts`
    // verb sends nothing at all.
    const std::string request = request_buffer == nullptr ? std::string() : std::string(request_buffer, request_buffer_len);
    if (!request.empty()) {
      PB::Facts::FactsRequestMessage message;
      if (!message.ParseFromString(request)) {
        LOG_ERROR(mainClient, "Facts query error: the request is not a valid facts request message");
        return NSCAPI::api_return_codes::hasFailed;
      }
      if (message.payload_size() > 0) {
        command = message.payload(0).command();
        path = message.payload(0).path();
      }
    }
    if (command == PB::Facts::FactsRequestMessage::Request::REFRESH) mainClient->process_facts("manual");

    PB::Facts::FactsResponseMessage response_message;
    build_facts_response(path, response_message.add_payload());
    const std::string response = response_message.SerializeAsString();
    *response_buffer_len = static_cast<unsigned int>(response.size());
    *response_buffer = new char[*response_buffer_len + 10];
    memcpy(*response_buffer, response.c_str(), *response_buffer_len);
    return NSCAPI::api_return_codes::isSuccess;
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, "Facts query error: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR(mainClient, "Unknown facts query error");
  }
  return NSCAPI::api_return_codes::hasFailed;
}

// The failed-check log (service/failed_check_store.hpp): a serialised
// PB::Failures::FailuresRequestMessage in, a FailuresResponseMessage out.
//
//   GET                 the newest entries, all of them
//   GET since=N limit=M what arrived after index N, at most M
//   CLEAR               drop every entry, answer with how many
//   GET index=N include_context
//                       entry N alone, with the metrics and diagnostics
//                       snapshots it was recorded with (nothing once the
//                       cap evicted it)
//
// An empty request is a plain GET, so a console verb can send nothing at all.
// Read side only: what is recorded is decided by the core on every dispatch
// and by [/settings/core/failed checks], never by a caller.
NSCAPI::errorReturn NSAPIFailuresQuery(const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer,
                                       unsigned int *response_buffer_len) {
  try {
    PB::Failures::FailuresRequestMessage::Request::Command command = PB::Failures::FailuresRequestMessage::Request::GET;
    unsigned long long since = 0;
    std::size_t limit = 0;
    unsigned long long index = 0;
    bool include_context = false;
    const std::string request = request_buffer == nullptr ? std::string() : std::string(request_buffer, request_buffer_len);
    if (!request.empty()) {
      PB::Failures::FailuresRequestMessage message;
      if (!message.ParseFromString(request)) {
        LOG_ERROR(mainClient, "Failures query error: the request is not a valid failures request message");
        return NSCAPI::api_return_codes::hasFailed;
      }
      if (message.payload_size() > 0) {
        command = message.payload(0).command();
        since = message.payload(0).since();
        limit = message.payload(0).limit();
        index = message.payload(0).index();
        include_context = message.payload(0).include_context();
      }
    }

    const nsclient::core::failed_check_store_instance store = mainClient->get_failed_check_store();
    PB::Failures::FailuresResponseMessage response_message;
    PB::Failures::FailuresResponseMessage::Response *payload = response_message.add_payload();
    payload->mutable_result()->set_code(PB::Common::Result::STATUS_OK);
    if (command == PB::Failures::FailuresRequestMessage::Request::CLEAR) {
      payload->set_removed(store->clear());
    } else if (index > 0) {
      nsclient::core::failed_check_store::entry_with_context found;
      if (store->get(index, found)) {
        PB::Failures::FailedCheck *entry = payload->add_entries();
        *entry = found.item;
        if (include_context && found.context) *entry->mutable_context()->mutable_metrics() = found.context->message;
        if (include_context && found.diagnostics) *entry->mutable_diagnostics()->mutable_snapshot() = found.diagnostics->message;
      }
    } else {
      for (const PB::Failures::FailedCheck &entry : store->list(since, limit)) *payload->add_entries() = entry;
    }
    const nsclient::core::failed_check_store::options options = store->get_options();
    payload->set_enabled(options.enabled);
    payload->set_max_entries(options.max_entries);
    payload->set_arguments_recorded(options.record_arguments != nsclient::core::failed_check_store::argument_mode::none);
    payload->set_arguments_mode(nsclient::core::failed_check_store::format_argument_mode(options.record_arguments));
    payload->set_statuses(nsclient::core::failed_check_store::format_statuses(options.statuses));
    payload->set_last_index(store->last_index());
    payload->set_dropped(store->dropped());
    payload->set_capture_metrics(options.capture_metrics);
    payload->set_context_budget(options.context_budget);
    payload->set_max_context_size(options.max_context_size);
    payload->set_context_bytes_used(store->context_bytes_used());
    payload->set_capture_diagnostics(options.enabled && options.capture_diagnostics);
    payload->set_diagnostics_rows(static_cast<unsigned int>(options.diagnostics_rows));

    const std::string response = response_message.SerializeAsString();
    *response_buffer_len = static_cast<unsigned int>(response.size());
    *response_buffer = new char[*response_buffer_len + 10];
    memcpy(*response_buffer, response.c_str(), *response_buffer_len);
    return NSCAPI::api_return_codes::isSuccess;
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, "Failures query error: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR(mainClient, "Unknown failures query error");
  }
  return NSCAPI::api_return_codes::hasFailed;
}

// System health (service/check_state_store.hpp): a serialised
// PB::Health::HealthRequestMessage in, a HealthResponseMessage out. An empty
// request asks for the overall status and the failing checks. Read side only.
NSCAPI::errorReturn NSAPIHealthQuery(const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer,
                                     unsigned int *response_buffer_len) {
  try {
    bool include_ok = false;
    const std::string request = request_buffer == nullptr ? std::string() : std::string(request_buffer, request_buffer_len);
    if (!request.empty()) {
      PB::Health::HealthRequestMessage message;
      if (!message.ParseFromString(request)) {
        LOG_ERROR(mainClient, "Health query error: the request is not a valid health request message");
        return NSCAPI::api_return_codes::hasFailed;
      }
      if (message.payload_size() > 0) include_ok = message.payload(0).include_ok();
    }

    const nsclient::core::check_state_store_instance store = mainClient->get_check_state_store();
    const nsclient::core::check_state::moment now = nsclient::core::check_state::moment::now();
    // Not only on the timer, so that nobody is shown a check that is due to go.
    store->prune(now);
    nsclient::core::check_state_store::summary summary;
    PB::Health::HealthResponseMessage response_message;
    PB::Health::HealthResponseMessage::Response *payload = response_message.add_payload();
    payload->mutable_result()->set_code(PB::Common::Result::STATUS_OK);
    for (PB::Health::CheckState &check : store->list(include_ok, summary, now)) payload->add_checks()->Swap(&check);
    payload->set_enabled(summary.enabled);
    payload->set_status(static_cast<PB::Common::ResultCode>(summary.status));
    payload->set_since(summary.since);
    payload->set_duration(summary.duration);
    payload->set_revision(summary.revision);
    PB::Health::Counts *counts = payload->mutable_counts();
    counts->set_total(static_cast<unsigned int>(summary.tally.total()));
    counts->set_ok(static_cast<unsigned int>(summary.tally.ok));
    counts->set_warning(static_cast<unsigned int>(summary.tally.warning));
    counts->set_critical(static_cast<unsigned int>(summary.tally.critical));
    counts->set_unknown(static_cast<unsigned int>(summary.tally.unknown));
    counts->set_pending(static_cast<unsigned int>(summary.tally.pending));
    payload->set_dropped(summary.dropped);
    const nsclient::core::check_state_store::options options = store->get_options();
    payload->set_remove_after(options.remove_after.count());
    payload->set_max_entries(options.max_entries);
    payload->set_confirm(static_cast<unsigned long long>(options.confirm));

    const std::string response = response_message.SerializeAsString();
    *response_buffer_len = static_cast<unsigned int>(response.size());
    *response_buffer = new char[*response_buffer_len + 10];
    memcpy(*response_buffer, response.c_str(), *response_buffer_len);
    return NSCAPI::api_return_codes::isSuccess;
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, "Health query error: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR(mainClient, "Unknown health query error");
  }
  return NSCAPI::api_return_codes::hasFailed;
}

// The latest diagnostics snapshot (service/diagnostics_snapshot.hpp): a
// serialised PB::Diagnostics::DiagnosticsRequestMessage in (all sections, or
// one by name), a DiagnosticsResponseMessage out. An empty request asks for
// everything. Read side only, and never a collection: the answer is whatever
// the last diagnostics round left, with `enabled` saying whether rounds run
// at all.
NSCAPI::errorReturn NSAPIDiagnosticsQuery(const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer,
                                          unsigned int *response_buffer_len) {
  try {
    std::string section;
    const std::string request = request_buffer == nullptr ? std::string() : std::string(request_buffer, request_buffer_len);
    if (!request.empty()) {
      PB::Diagnostics::DiagnosticsRequestMessage message;
      if (!message.ParseFromString(request)) {
        LOG_ERROR(mainClient, "Diagnostics query error: the request is not a valid diagnostics request message");
        return NSCAPI::api_return_codes::hasFailed;
      }
      if (message.payload_size() > 0) section = message.payload(0).section();
    }

    const nsclient::core::failed_check_store::options options = mainClient->get_failed_check_store()->get_options();
    PB::Diagnostics::DiagnosticsResponseMessage response_message;
    PB::Diagnostics::DiagnosticsResponseMessage::Response *payload = response_message.add_payload();
    payload->mutable_result()->set_code(PB::Common::Result::STATUS_OK);
    payload->set_enabled(options.enabled && options.capture_diagnostics);
    payload->set_max_rows(static_cast<unsigned int>(options.diagnostics_rows));
    // While capture is off the round lets go of the snapshot, so a disabled
    // answer never carries a stale one.
    const nsclient::core::diagnostics_snapshot_ptr snapshot = payload->enabled() ? mainClient->get_diagnostics_store()->latest() : nullptr;
    if (snapshot) {
      payload->set_snapshot_id(snapshot->id);
      payload->set_captured_at(snapshot->captured_at);
      payload->set_dropped(static_cast<unsigned int>(snapshot->dropped));
      for (const std::string &name : snapshot->excluded) payload->add_excluded(name);
      if (section.empty()) {
        *payload->mutable_snapshot() = snapshot->message;
      } else {
        for (const PB::Diagnostics::Section &s : snapshot->message.sections()) {
          if (s.name() == section) *payload->mutable_snapshot()->add_sections() = s;
        }
      }
    }

    const std::string response = response_message.SerializeAsString();
    *response_buffer_len = static_cast<unsigned int>(response.size());
    *response_buffer = new char[*response_buffer_len + 10];
    memcpy(*response_buffer, response.c_str(), *response_buffer_len);
    return NSCAPI::api_return_codes::isSuccess;
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, "Diagnostics query error: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR(mainClient, "Unknown diagnostics query error");
  }
  return NSCAPI::api_return_codes::hasFailed;
}

// Discovery (libs/protobuf/discovery.proto): a serialised
// PB::Discovery::DiscoveryRequestMessage in - LIST, or RUN one probe - and a
// DiscoveryResponseMessage out. The plugin manager routes a RUN to the module
// that declares the probe and keeps nothing it returns; this is only the ABI
// boundary. Who may ask is the caller's business (WEBServer gates it behind
// `discovery.run`), so nothing here logs a probe's answer.
NSCAPI::errorReturn NSAPIDiscoveryQuery(const char *request_buffer, const unsigned int request_buffer_len, char **response_buffer,
                                        unsigned int *response_buffer_len) {
  try {
    const std::string request = request_buffer == nullptr ? std::string() : std::string(request_buffer, request_buffer_len);
    const std::string response = mainClient->get_plugin_manager()->query_discovery(request);
    *response_buffer_len = static_cast<unsigned int>(response.size());
    *response_buffer = new char[*response_buffer_len + 10];
    memcpy(*response_buffer, response.c_str(), *response_buffer_len);
    return NSCAPI::api_return_codes::isSuccess;
  } catch (const std::exception &e) {
    LOG_ERROR(mainClient, "Discovery query error: " + utf8::utf8_from_native(e.what()));
  } catch (...) {
    LOG_ERROR(mainClient, "Unknown discovery query error");
  }
  return NSCAPI::api_return_codes::hasFailed;
}

nscapi::core_api::FUNPTR NSAPILoader(const char *buffer) {
  if (strcmp(buffer, "NSAPIGetApplicationName") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIGetApplicationName);
  if (strcmp(buffer, "NSAPIGetApplicationVersionStr") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIGetApplicationVersionStr);
  if (strcmp(buffer, "NSAPIMessage") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIMessage);
  if (strcmp(buffer, "NSAPISimpleMessage") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPISimpleMessage);
  if (strcmp(buffer, "NSAPIInject") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIInject);
  if (strcmp(buffer, "NSAPIExecCommand") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIExecCommand);
  if (strcmp(buffer, "NSAPICheckLogMessages") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPICheckLogMessages);
  if (strcmp(buffer, "NSAPINotify") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPINotify);
  if (strcmp(buffer, "NSAPIDestroyBuffer") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIDestroyBuffer);
  if (strcmp(buffer, "NSAPIExpandPath") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIExpandPath);
  if (strcmp(buffer, "NSAPIReload") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIReload);
  if (strcmp(buffer, "NSAPIGetLoglevel") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIGetLoglevel);
  if (strcmp(buffer, "NSAPISettingsQuery") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPISettingsQuery);
  if (strcmp(buffer, "NSAPIRegistryQuery") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIRegistryQuery);
  if (strcmp(buffer, "NSCAPIEmitEvent") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSCAPIEmitEvent);
  if (strcmp(buffer, "NSAPIStorageQuery") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSCAPIStorageQuery);
  if (strcmp(buffer, "NSAPISetTag") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPISetTag);
  if (strcmp(buffer, "NSAPIGetTags") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIGetTags);
  if (strcmp(buffer, "NSAPIFactsQuery") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIFactsQuery);
  if (strcmp(buffer, "NSAPIHealthQuery") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIHealthQuery);
  if (strcmp(buffer, "NSAPIFailuresQuery") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIFailuresQuery);
  if (strcmp(buffer, "NSAPIDiagnosticsQuery") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIDiagnosticsQuery);
  if (strcmp(buffer, "NSAPIDiscoveryQuery") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPIDiscoveryQuery);
  if (strcmp(buffer, "NSAPISetLogOption") == 0) return reinterpret_cast<nscapi::core_api::FUNPTR>(&NSAPISetLogOption);
  mainClient->get_logger()->critical("api", __FILE__, __LINE__, "Function not found: " + std::string(buffer));
  return NULL;
}

NSCAPI::errorReturn NSAPINotify(const char *channel, const char *request_buffer, unsigned int request_buffer_len, char **response_buffer,
                                unsigned int *response_buffer_len) {
  std::string request(request_buffer, request_buffer_len), response;
  NSCAPI::nagiosReturn ret = mainClient->get_plugin_manager()->send_notification(channel, request, response);
  *response_buffer_len = static_cast<unsigned int>(response.size());
  if (response.empty())
    *response_buffer = NULL;
  else {
    *response_buffer = new char[*response_buffer_len + 10];
    memcpy(*response_buffer, response.c_str(), *response_buffer_len);
  }
  return ret;
}

void NSAPIDestroyBuffer(char **buffer) { delete[] *buffer; }

NSCAPI::log_level::level NSAPIGetLoglevel() {
  std::string log = mainClient->get_logger()->get_log_level();
  if (log == "critical") return NSCAPI::log_level::critical;
  if (log == "error") return NSCAPI::log_level::error;
  if (log == "warning") return NSCAPI::log_level::warning;
  if (log == "info") return NSCAPI::log_level::info;
  if (log == "debug") return NSCAPI::log_level::debug;
  if (log == "trace") return NSCAPI::log_level::trace;
  return NSCAPI::log_level::unknown;
}

NSCAPI::errorReturn NSCAPIEmitEvent(const char *request_buffer, unsigned int request_buffer_len) {
  std::string request(request_buffer, request_buffer_len);
  return mainClient->get_plugin_manager()->emit_event(request);
}
