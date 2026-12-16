// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "CheckEventLog.h"

#include <climits>
#include <time.h>
#include <winevt.h>

#include <boost/algorithm/string/replace.hpp>
#include <boost/assign.hpp>
#include <boost/program_options.hpp>
#include <bytes/buffer.hpp>
#include <compat.hpp>
#include <error/error.hpp>
#include <handle.hpp>
#include <map>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_program_options.hpp>
#include <nscapi/protobuf/settings_functions.hpp>
#include <nscapi/settings/helper.hpp>
#include <nsclient/nsclient_exception.hpp>
#include <parsers/filter/cli_helper.hpp>
#include <vector>

#include "filter.hpp"

namespace sh = nscapi::settings_helper;
namespace po = boost::program_options;

#include "diagnostics_thread.hpp"
#include "eventlog_record.hpp"
#include "realtime_thread.hpp"

struct parse_exception {
  parse_exception(std::wstring) {}
};

bool CheckEventLog::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode) {
  eventlog::api::load_procs();

  sh::settings_registry settings(nscapi::settings_proxy::create(get_id(), get_core()));
  settings.set_alias(alias, "eventlog");

  // A reload replaces the monitor: stop the running one first.
  if (thread_) thread_->stop();
  thread_.reset(new real_time_thread(get_core(), get_id()));
  if (!thread_) {
    NSC_LOG_ERROR_STD("Failed to create thread container");
    return false;
  }
  thread_->set_path(settings.alias().get_settings_path("real-time/filters"));

  settings.alias().add_path_to_settings()("Eventlog", "Section for the EventLog Checker (CheckEventLog.dll).")

      ("real-time", "Real-time eventlog monitoring", "A set of options to configure the real time checks")

          ("real-time/filters", sh::fun_values_path([this](auto key, auto value) {
             thread_->add_realtime_filter(nscapi::settings_proxy::create(get_id(), get_core()), key, value);
           }),
           "Real-time eventlog filters", "A set of filters to use in real-time mode", "FILTER DEFINITION",
           "For more configuration options add a dedicated section");

  // A reload calls loadModuleEx again on the live module and the predefined
  // logs are appended, so drop them; the mode and allow list are replaced by
  // their callbacks and stay in force meanwhile.
  log_access_.reset();

  // clang-format off
  settings.alias().add_path_to_settings()
    ("logs", sh::fun_values_path([this](const auto& key, const auto& value) { log_access_.add_predefined(key, value); }),
      "PREDEFINED EVENT LOGS", "Event log channels check_eventlog may read by name, as <name> = <channel>.\n"
      "A name defined here can be used as file=<name> in any access mode, and is the only thing accepted when "
      "'log access' is set to predefined.")
    ;
  // clang-format on

  settings.alias()
      .add_key_to_settings()
      .add_string("log access", sh::string_fun_key([this](const auto& value) { log_access_.set_mode(value); }, "any"), "EVENT LOG ACCESS MODE",
                  "Which event log channels a caller may ask check_eventlog to read: any (the default - any channel the caller names, which is how every "
                  "earlier release behaved), allowed (only channels at or below an entry in 'allowed logs') or predefined (only names defined in the "
                  "[/settings/eventlog/logs] section).\n"
                  "The event text itself comes back through the message, strings and xml keywords - and message is part of the default syntax - so on a "
                  "host where callers may pass arguments (NRPE with 'allow arguments', or the REST API) this decides which of the machine's logs a check "
                  "can read. The Security channel and the PowerShell and Sysmon operational channels are the ones usually worth withholding. See the "
                  "'Restricting what a check may read' section of the documentation.")

      .add_string("allowed logs", sh::string_fun_key([this](const auto& value) { log_access_.set_allow_list(value); }, ""), "ALLOWED EVENT LOGS",
                  "Comma separated list of event log channels check_eventlog may read when 'log access' is set to allowed.\n"
                  "An entry allows that channel and every channel below it, for example Microsoft-Windows-Sysmon covers "
                  "Microsoft-Windows-Sysmon/Operational. The match is on whole channel-name segments, so that entry does not also allow "
                  "Microsoft-Windows-SysmonOther. An entry containing * or ? is matched as a wildcard against the whole channel name instead.")

      .add_bool("debug", sh::bool_key(&debug_, false), "Enable debugging",
                "Log more information when filtering (useful to detect issues with filters) not useful in production as it is a bit of a resource hog.")

      .add_bool("lookup names", sh::bool_key(&lookup_names_, true), "Lookup eventlog names", "Lookup the names of eventlog files")

      .add_string("syntax", sh::string_key(&syntax_), "Default syntax", "Set this to use a specific syntax string for all commands (that don't specify one).")

      .add_int("buffer size", sh::int_key(&buffer_length_, 128 * 1024), "Default buffer size",
               "The size of the buffer to use when getting messages this affects the speed and maximum size of messages you can receive.")

      ;

  settings.alias()
      .add_key_to_settings("real-time")

      .add_bool("enabled", sh::bool_fun_key([this](auto value) { thread_->set_enabled(value); }, false), "Enable realtime monitoring",
                "Spawns a background thread which detects issues and reports them back instantly.")

      .add_string("startup age", sh::string_fun_key([this](auto value) { thread_->set_start_age(value); }, "30m"), "Read old records at startup",
                  "The initial age to scan when starting NSClient++")

      .add_string("log", sh::string_key(&thread_->logs_, "application,system"), "Logs to check", "Comma separated list of logs to check")

      .add_bool("debug", sh::bool_key(&thread_->debug_, false), "Enable debugging",
                "Log missed records (useful to detect issues with filters) not useful in production as it is a bit of a resource hog.");
  std::string filter_path = settings.alias().get_settings_path("real-time/filters");

  bool diagnostics_errors = false;
  bool diagnostics_services = false;
  settings.alias()
      .add_key_to_settings("diagnostics")
      .add_bool("errors", sh::bool_key(&diagnostics_errors, false), "EVENT LOG ERRORS",
                "Produce the eventlog.errors diagnostics table: the last critical and error events written to the Application and System logs, with "
                "when, which log, the source, the event id, the level and the message - the message is event text, which applications fill with "
                "whatever they like. Kept with a failed check and served on /api/v2/diagnostics while [/settings/core/failed checks] capture "
                "diagnostics is on. Turns on what it needs: a subscription of its own to both logs, separate from the real-time filters (it works "
                "whether or not those are enabled). Each event is rendered once, as it is written, and the last 50 are kept; at start the table is "
                "filled from the last ten minutes of the logs.")
      .add_bool("services", sh::bool_key(&diagnostics_services, false), "SERVICE EVENTS",
                "Produce the services.events diagnostics table: the service control manager's events for a service that terminated unexpectedly or "
                "with an error (System log, ids 7031, 7034 and 7024), with when, the service's name, the event id and the message. Kept with a "
                "failed check and served on /api/v2/diagnostics while [/settings/core/failed checks] capture diagnostics is on. Turns on a "
                "subscription of its own to the System log; the last 50 events are kept, and at start the table is filled from the last ten "
                "minutes. The services that are in trouble right now (services.problems) come from CheckSystem: "
                "[/settings/system/windows/diagnostics] services.");

  settings.register_all();
  settings.notify();

  // A reload replaces the diagnostics thread: stop the running one before
  // its replacement subscribes, and publish the new one (or none) so a
  // section switched off is absent from the next round.
  if (const std::shared_ptr<eventlog_diagnostics> previous = std::atomic_load(&diagnostics_)) previous->stop();
  std::shared_ptr<eventlog_diagnostics> diagnostics;
  if (diagnostics_errors || diagnostics_services) diagnostics = std::make_shared<eventlog_diagnostics>(diagnostics_services, diagnostics_errors);
  std::atomic_store(&diagnostics_, diagnostics);
  if (diagnostics && mode != NSCAPI::dontStart) diagnostics->start();

  if (!log_access_.get_config_error().empty()) NSC_LOG_ERROR_STD(log_access_.get_config_error());

  thread_->filters_.add_samples(nscapi::settings_proxy::create(get_id(), get_core()));
  thread_->filters_.add_missing(nscapi::settings_proxy::create(get_id(), get_core()), "default", "");

  if (mode == NSCAPI::normalStart) {
    // Only at startup: on a reload bookmarks_ already holds the live positions,
    // and re-reading the stored ones would rewind them.
    nscapi::core_helper core(get_core(), get_id());
    nscapi::core_helper::storage_map stored;
    if (!core.read_storage("eventlog.bookmarks", stored)) {
      // Said apart from "no bookmarks yet", which looks the same from here
      // on: the checks using one start over, and report what they already had.
      NSC_LOG_ERROR_STD("Failed to restore the event log bookmarks: the stored positions could not be read, so bookmarked checks start from the beginning");
    }
    for (const nscapi::core_helper::storage_map::value_type &e : stored) {
      bookmarks_.add(e.first, e.second);
    }
  }
  // The monitor above is stopped and replaced on every load, a reload
  // included, so it has to be started again here or realtime monitoring stays
  // dead until the service is restarted.
  if (mode != NSCAPI::dontStart) {
    if (!thread_->start()) NSC_LOG_ERROR_STD("Failed to start collection thread");
  }
  return true;
}
bool CheckEventLog::unloadModule() {
  if (thread_ && !thread_->stop()) NSC_LOG_ERROR_STD("Failed to stop collection thread");
  if (const std::shared_ptr<eventlog_diagnostics> diagnostics = std::atomic_load(&diagnostics_)) {
    diagnostics->stop();
    std::atomic_store(&diagnostics_, std::shared_ptr<eventlog_diagnostics>());
  }

  nscapi::core_helper core(get_core(), get_id());
  for (const bookmarks::map_type::value_type &v : bookmarks_.get_copy()) {
    core.put_storage("eventlog.bookmarks", v.first, v.second, false, false);
  }
  return true;
}

void CheckEventLog::fetchDiagnostics(PB::Diagnostics::DiagnosticsMessage *response) {
  // Cheap by contract: the diagnostics thread rendered the events as they
  // were written; this copies its rings. Nothing while every section is off.
  if (const std::shared_ptr<eventlog_diagnostics> diagnostics = std::atomic_load(&diagnostics_)) diagnostics->add_sections(response);
}

typedef hlp::buffer<BYTE, EVENTLOGRECORD *> eventlog_buffer;

inline std::time_t to_time_t_epoch(boost::posix_time::ptime t) {
  if (t == boost::date_time::neg_infin)
    return 0;
  else if (t == boost::date_time::pos_infin)
    return LONG_MAX;
  boost::posix_time::ptime start(boost::gregorian::date(1970, 1, 1));
  return (t - start).total_seconds();
}

inline long long parse_time(std::string time) {
  const long long now = to_time_t_epoch(boost::posix_time::second_clock::universal_time());
  const auto p = time.find_first_not_of("-0123456789");
  if (p == std::string::npos) return now + boost::lexical_cast<long long>(time);
  const auto value = boost::lexical_cast<long long>(time.substr(0, p));
  if ((time[p] == 's') || (time[p] == 'S')) return now + value;
  if ((time[p] == 'm') || (time[p] == 'M')) return now + (value * 60);
  if ((time[p] == 'h') || (time[p] == 'H')) return now + (value * 60 * 60);
  if ((time[p] == 'd') || (time[p] == 'D')) return now + (value * 24 * 60 * 60);
  if ((time[p] == 'w') || (time[p] == 'W')) return now + (value * 7 * 24 * 60 * 60);
  return now + value;
}

void check_legacy(const std::string &logfile, std::string &scan_range, const int truncate_message, eventlog_filter::filter &filter) {
  typedef eventlog_filter::filter filter_type;
  eventlog_buffer buffer(4096);
  HANDLE hLog = OpenEventLog(NULL, utf8::cvt<std::wstring>(logfile).c_str());
  if (hLog == NULL) throw nsclient::nsclient_exception("Could not open the '" + logfile + "' event log: " + error::lookup::last_error());
  long long stop_date = 0;
  long long start_date = 0;
  enum direction_type { direction_none, direction_forwards, direction_backwards };
  direction_type direction = direction_none;
  DWORD flags = EVENTLOG_SEQUENTIAL_READ;
  if (scan_range.size() > 0 && scan_range[0] == L'-') {
    direction = direction_backwards;
    flags |= EVENTLOG_BACKWARDS_READ;
    stop_date = parse_time(scan_range);
  } else if (scan_range.size() > 0 && scan_range[0] == L'+') {
    direction = direction_forwards;
    flags |= EVENTLOG_FORWARDS_READ;
    start_date = parse_time("0");
    stop_date = parse_time(scan_range.substr(1));
  } else if (scan_range.size() > 0) {
    direction = direction_forwards;
    flags |= EVENTLOG_FORWARDS_READ;
    start_date = parse_time("0");
    stop_date = parse_time(scan_range);
  } else {
    flags |= EVENTLOG_FORWARDS_READ;
  }

  DWORD dwRead, dwNeeded;
  bool is_scanning = true;
  while (is_scanning) {
    BOOL bStatus = ReadEventLog(hLog, flags, 0, buffer.get(), static_cast<DWORD>(buffer.size()), &dwRead, &dwNeeded);
    if (bStatus == FALSE) {
      DWORD err = GetLastError();
      if (err == ERROR_INSUFFICIENT_BUFFER) {
        buffer.resize(dwNeeded);
        if (!ReadEventLog(hLog, flags, 0, buffer.get(), static_cast<DWORD>(buffer.size()), &dwRead, &dwNeeded))
          throw nsclient::nsclient_exception("Error reading eventlog: " + error::lookup::last_error());
      } else if (err == ERROR_HANDLE_EOF) {
        is_scanning = false;
        break;
      } else {
        std::string error_msg = error::lookup::last_error(err);
        CloseEventLog(hLog);
        throw nsclient::nsclient_exception("Failed to read from event log: " + error_msg);
      }
    }
    __time64_t ltime;
    _time64(&ltime);

    EVENTLOGRECORD *pevlr = buffer.get();
    while (dwRead > 0) {
      // Trust nothing about the record header before stepping on it: a zero
      // Length would spin forever and a Length past the bytes read would
      // walk the pointer off the buffer.
      if (dwRead < sizeof(EVENTLOGRECORD) || pevlr->Length < sizeof(EVENTLOGRECORD) || pevlr->Length > dwRead) break;
      EventLogRecord record(logfile, pevlr);
      if (direction == direction_backwards && static_cast<long long>(record.written()) < stop_date) {
        is_scanning = false;
        break;
      }
      if (direction == direction_forwards && static_cast<long long>(record.written()) > stop_date) {
        is_scanning = false;
        break;
      }
      if (!(direction == direction_forwards && static_cast<long long>(record.written()) < start_date)) {
        modern_filter::match_result ret = filter.match(filter_type::object_type(new eventlog_filter::old_filter_obj(ltime, logfile, pevlr, truncate_message)));
      }
      dwRead -= pevlr->Length;
      pevlr = reinterpret_cast<EVENTLOGRECORD *>((LPBYTE)pevlr + pevlr->Length);
    }
  }
  CloseEventLog(hLog);
}

void CheckEventLog::store_bookmark(const std::string &bookmark, eventlog::api::EVT_HANDLE hBookmark) {
  if (bookmark.empty() || !hBookmark) {
    return;
  }

  hlp::buffer<wchar_t, LPWSTR> buffer(4096);
  DWORD dwBufferSize = 0;
  DWORD dwPropertyCount = 0;

  if (!eventlog::EvtRender(nullptr, hBookmark, eventlog::api::EvtRenderBookmark, static_cast<DWORD>(buffer.size()), buffer.get(), &dwBufferSize,
                           &dwPropertyCount)) {
    DWORD status = GetLastError();
    if (status == ERROR_INSUFFICIENT_BUFFER) {
      buffer.resize(dwBufferSize);
      if (!eventlog::EvtRender(nullptr, hBookmark, eventlog::api::EvtRenderBookmark, static_cast<DWORD>(buffer.size()), buffer.get(), &dwBufferSize,
                               &dwPropertyCount)) {
        NSC_LOG_ERROR("Failed to save bookmark: " + error::lookup::last_error());
        return;
      }
    } else {
      NSC_LOG_ERROR("Failed to save bookmark: " + error::lookup::last_error(status));
      return;
    }
  }
  bookmarks_.add(bookmark, utf8::cvt<std::string>(buffer.get()));
}

void CheckEventLog::check_modern(const std::string &logfile, const std::string &scan_range, const int truncate_message, eventlog_filter::filter &filter,
                                 std::string bookmark) {
  typedef eventlog_filter::filter filter_type;
  DWORD status = ERROR_SUCCESS;
  const int batch_size = 10;  // TODO make configurable
  LPWSTR pwsQuery = L"*";     // TODO make configurable
  long long stop_date;
  long long start_date = 0;
  enum direction_type { direction_none, direction_forwards, direction_backwards };
  direction_type direction = direction_none;
  DWORD flags = eventlog::api::EvtQueryChannelPath;
  // Resuming from a previously-stored bookmark: scan FORWARD from it so events
  // that arrived after the bookmark (i.e. newer than the last-seen event) are
  // picked up. A reverse scan only ever seeks to positions OLDER than the
  // bookmark and can never surface new events, so in this mode the scan_range
  // window and direction are bypassed — the bookmark itself is the start
  // position and we read forward to the end of the log.
  const bool resuming = !bookmark.empty() && static_cast<bool>(bookmarks_.get(bookmark));
  if (resuming) {
    direction = direction_forwards;
    flags |= eventlog::api::EvtQueryForwardDirection;
    start_date = 0;
    stop_date = LLONG_MAX;
  } else if (scan_range.size() > 0 && scan_range[0] == L'-') {
    direction = direction_backwards;
    flags |= eventlog::api::EvtQueryReverseDirection;
    stop_date = parse_time(scan_range);
  } else if (scan_range.size() > 0 && scan_range[0] == L'+') {
    direction = direction_forwards;
    flags |= eventlog::api::EvtQueryForwardDirection;
    start_date = parse_time("0");
    stop_date = parse_time(scan_range.substr(1));
  } else if (scan_range.size() > 0) {
    direction = direction_forwards;
    flags |= eventlog::api::EvtQueryForwardDirection;
    start_date = parse_time("0");
    stop_date = parse_time(scan_range);
  } else {
    direction = direction_backwards;
    flags |= eventlog::api::EvtQueryReverseDirection;
    stop_date = parse_time("24h");
  }
  const eventlog::evt_handle hResults = eventlog::EvtQuery(nullptr, utf8::cvt<std::wstring>(logfile).c_str(), pwsQuery, flags);
  if (!hResults) {
    status = GetLastError();
    if (status == ERROR_EVT_CHANNEL_NOT_FOUND)
      throw nsclient::nsclient_exception("Channel " + logfile + " not found: " + error::lookup::last_error(status));
    else if (status == ERROR_EVT_INVALID_QUERY)
      throw nsclient::nsclient_exception("Failed to open " + logfile + ": " + error::lookup::last_error(status));
    else if (status != ERROR_SUCCESS)
      throw nsclient::nsclient_exception("Failed to open " + logfile + ": " + error::lookup::last_error(status));
  }

  eventlog::evt_handle hContext = eventlog::EvtCreateRenderContext(0, nullptr, eventlog::api::EvtRenderContextSystem);
  if (!hContext) throw nsclient::nsclient_exception("EvtCreateRenderContext failed: " + error::lookup::last_error());

  if (!bookmark.empty()) {
    bookmarks::op_string xmlBm = bookmarks_.get(bookmark);
    if (xmlBm) {
      eventlog::evt_handle hBookmark = eventlog::EvtCreateBookmark(utf8::cvt<std::wstring>(xmlBm.value()).c_str());
      if (!hBookmark) {
        NSC_LOG_ERROR("Failed to create bookmark: " + error::lookup::last_error());
      } else {
        if (!eventlog::EvtSeek(hResults, 1, hBookmark, 0, eventlog::api::EvtSeekRelativeToBookmark)) {
          NSC_LOG_ERROR("Failed to lookup bookmark: " + error::lookup::last_error());
        }
      }
    }
  }

  // Tracking bookmark: advanced to the last event we actually read so the
  // "since last check" position is persisted even when a scan exhausts the log
  // (a quiet/empty read) instead of stopping at the date boundary — this closes
  // the old "Cannot update bookmarks for empty reads" gap and avoids rescanning
  // the same events every run. It is only stored once at least one event has
  // been read (bookmark_dirty), so a genuinely empty read leaves the previous
  // bookmark untouched.
  eventlog::evt_handle hTrackBookmark(bookmark.empty() ? nullptr : eventlog::EvtCreateBookmark(nullptr));
  bool bookmark_dirty = false;
  if (!bookmark.empty() && !hTrackBookmark) {
    NSC_LOG_ERROR("Failed to create tracking bookmark: " + error::lookup::last_error());
  }
  const auto flush_bookmark = [&]() {
    if (bookmark_dirty && hTrackBookmark) store_bookmark(bookmark, hTrackBookmark);
  };

  while (true) {
    status = ERROR_SUCCESS;
    hlp::buffer<eventlog::api::EVT_HANDLE> hEvents(batch_size);
    DWORD dwReturned = 0;

    __time64_t ltime;
    _time64(&ltime);

    while (true) {
      if (!eventlog::EvtNext(hResults, batch_size, hEvents, 100, 0, &dwReturned)) {
        status = GetLastError();
        if (status == ERROR_NO_MORE_ITEMS || status == ERROR_TIMEOUT) {
          // Reached the end of the log. Persist the position of the last event
          // read so the next run resumes after it instead of rescanning.
          flush_bookmark();
          return;
        } else if (status != ERROR_SUCCESS)
          throw nsclient::nsclient_exception("EvtNext failed: " + error::lookup::last_error(status));
      }
      // Closes the handles this batch still owns. new_filter_obj adopts the one
      // it is given - it closes it in its destructor, and also when its
      // construction fails part way - so its slot is cleared before the object
      // is built and never closed twice from here. EVT_HANDLE values are
      // recycled, so a second close lands on whatever handle the realtime
      // thread or another check has opened since.
      const auto close_remaining = [&](DWORD from) {
        for (DWORD j = from; j < dwReturned; j++) {
          if (hEvents[j] != nullptr) {
            eventlog::EvtClose(hEvents[j]);
            hEvents[j] = nullptr;
          }
        }
      };
      for (DWORD i = 0; i < dwReturned; i++) {
        try {
          eventlog::api::EVT_HANDLE hEvent = hEvents[i];
          hEvents[i] = nullptr;
          filter_type::object_type item(new eventlog_filter::new_filter_obj(ltime, logfile, hEvent, hContext, truncate_message));
          if ((direction == direction_backwards && item->get_written() < stop_date) ||
              (direction == direction_forwards && item->get_written() > stop_date)) {
            // Past the requested window: stop without consuming this event (it is
            // picked up on a later run) and persist the position reached so far.
            flush_bookmark();
            close_remaining(i);
            return;
          }
          // Advance the tracking bookmark to the NEWEST event read so the next
          // run resumes strictly after it. Forward scans read oldest-first (the
          // newest event is the last one, so update on every event); reverse
          // scans read newest-first (the newest event is the FIRST one, so
          // update only until the bookmark has been set). Advancing on every
          // reverse event — the old behaviour — parked the bookmark on the
          // OLDEST event read, after which a resume (also reverse, pre-fix) could
          // only ever seek to older events and never picked up anything new.
          const bool track_this = (direction == direction_forwards) || !bookmark_dirty;
          if (hTrackBookmark && track_this && nscpEvtUpdateBookmark(hTrackBookmark, hEvent)) bookmark_dirty = true;
          if (direction == direction_forwards && item->get_written() < start_date) {
            // Older than the window: skip it. The handle goes with the object.
            continue;
          }
          modern_filter::match_result ret = filter.match(item);
        } catch (const nsclient::nsclient_exception &e) {
          // Abandon the rest of the batch, as before: the handles go with it.
          close_remaining(i + 1);
          NSC_LOG_ERROR("Failed to describe event: " + e.reason());
          break;
        } catch (...) {
          close_remaining(i + 1);
          NSC_LOG_ERROR("Failed to describe event");
          break;
        }
      }
    }
  }
}

void log_args(const PB::Commands::QueryRequestMessage::Request &request) {
  std::stringstream ss;
  for (int i = 0; i < request.arguments_size(); i++) {
    if (i > 0) ss << " ";
    ss << request.arguments(i);
  }
  NSC_DEBUG_MSG("Created command: " + ss.str());
}

void CheckEventLog::CheckEventLog_(PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  boost::program_options::options_description desc;
  bool debug = false;
  std::string filter, syntax, scan_range, top_syntax;
  std::vector<std::string> times;
  nscapi::program_options::add_help(desc);
  bool unique = false;

  compat::addAllNumeric(desc);
  compat::addOldNumeric(desc);

  // clang-format off
	desc.add_options()
		("filter", po::value<std::string>(&filter), "The filter to use.")
		("file", po::value<std::vector<std::string>>(&times), "The file to check")
		("debug", po::value<bool>(&debug)->implicit_value("true"), "The file to check")
		("truncate", po::value<std::string>(), "Deprecated and has no meaning")
		("descriptions", po::value<bool>()->implicit_value("true"), "Deprecated and has no meaning")
		("unique", po::value<bool>(&unique)->implicit_value("true"), "")
		("syntax", po::value<std::string>(&syntax)->default_value("%source%, %strings%"), "The syntax string")
		("top-syntax", po::value<std::string>(&top_syntax)->default_value("${list}"), "The top level syntax string")
		("scan-range", po::value<std::string>(&scan_range),
			"Date range to scan.\n"
			"A negative value (e.g. -1h) scans backward through historical events; a positive value (e.g. +1h) scans forward into future events. "
			"The value is a relative offset from now using the suffixes s (seconds), m (minutes), h (hours), d (days) or w (weeks); a bare number is treated as seconds. "
			"This is used as an approximate time window to limit how far the scan walks the log and significantly speeds up large logs, but messages are not guaranteed to be returned in order. "
			"Defaults to -24h when omitted.")
		;
  // clang-format on

  boost::program_options::variables_map vm;
  if (!nscapi::program_options::process_arguments_from_request(vm, desc, request, *response)) return;
  std::string warn, crit;

  request.clear_arguments();
  compat::matchFirstNumeric(vm, "count", "count", warn, crit);
  compat::matchFirstOldNumeric(vm, "count", warn, crit);

  compat::inline_addarg(request, warn);
  compat::inline_addarg(request, crit);
  compat::inline_addarg(request, "scan-range=", scan_range);

  for (const std::string &t : times) {
    request.add_arguments("file=" + t);
  }
  if (debug) request.add_arguments("debug");
  if (unique) request.add_arguments("unique");
  if (!filter.empty()) {
    if (eventlog::api::supports_modern()) {
      boost::replace_all(filter, "strings", "message");
      boost::replace_all(filter, "generated", "written");
      boost::replace_all(filter, "severity", "level");
    }
    request.add_arguments("filter=" + filter);
  }
  boost::replace_all(syntax, "%message%", "${message}");
  boost::replace_all(syntax, "%source%", "${source}");
  boost::replace_all(syntax, "%computer%", "${computer}");
  boost::replace_all(syntax, "%written%", "${written}");
  boost::replace_all(syntax, "%type%", "${type}");
  boost::replace_all(syntax, "%category%", "${category}");
  boost::replace_all(syntax, "%facility%", "${facility}");
  boost::replace_all(syntax, "%qualifier%", "${qualifier}");
  boost::replace_all(syntax, "%customer%", "${customer}");
  if (eventlog::api::supports_modern()) {
    boost::replace_all(syntax, "%strings%", "${message}");
    boost::replace_all(syntax, "%generated%", "${written}");
    boost::replace_all(syntax, "%severity%", "${level}");
  } else {
    boost::replace_all(syntax, "%strings%", "${strings}");
    boost::replace_all(syntax, "%generated%", "${generated}");
    boost::replace_all(syntax, "%severity%", "${severity}");
  }
  boost::replace_all(syntax, "%count%", "${count}");
  boost::replace_all(syntax, "%level%", "${level}");
  boost::replace_all(syntax, "%log%", "${file}");
  boost::replace_all(syntax, "%file%", "${file}");
  boost::replace_all(syntax, "%id%", "${id}");
  boost::replace_all(syntax, "%user%", "${user}");
  request.add_arguments("detail-syntax=" + syntax);
  request.add_arguments("top-syntax=" + top_syntax);
  log_args(request);
  check_eventlog(request, response);
}

void CheckEventLog::check_eventlog(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response) {
  typedef eventlog_filter::filter filter_type;
  modern_filter::data_container data;
  modern_filter::cli_helper<filter_type> filter_helper(request, response, data);
  std::vector<std::string> file_list;
  std::string files_string;
  std::string mode;
  std::string scan_range;
  std::string bookmark;
  bool unique = false;
  int truncate_message = 0;

  filter_type filter;
  filter_helper.set_default_perf_config("level(ignored:true)");

  filter_helper.add_filter_option("level in ('warning', 'error', 'critical')");
  filter_helper.add_warn_option("level = 'warning'", "problem_count > 0");
  filter_helper.add_crit_option("level in ('error', 'critical')");
  filter_helper.add_options(filter.get_filter_syntax(), "ok");
  filter_helper.add_index("");
  filter_helper.add_syntax("${status}: ${count} message(s) ${problem_list}", "${file} ${source} (${message})", "${file}_${source}",
                           "%(status): No entries found", "%(status): Event log seems fine");
  // clang-format off
  filter_helper.get_desc().add_options()
    ("file", po::value<std::vector<std::string> >(&file_list), "File to read (can be specified multiple times to check multiple files.\nNotice that specifying multiple files will create an aggregate set you will not check each file individually."
	    "In other words if one file contains an error the entire check will result in error.\n"
	    "Which channels may be named here is governed by 'log access' in [/settings/eventlog]: by default any channel is read, but an operator can "
	    "restrict this to a list of allowed channels or to names predefined in [/settings/eventlog/logs], in which case this takes such a name.")
    ("log", po::value<std::vector<std::string>>(&file_list), "Same as file")
    ("scan-range", po::value<std::string>(&scan_range),
	    "Date range to scan.\n"
	    "A negative value (e.g. -1h) scans backward through historical events; a positive value (e.g. +1h) scans forward into future events. "
	    "The value is a relative offset from now using the suffixes s (seconds), m (minutes), h (hours), d (days) or w (weeks); a bare number is treated as seconds. "
	    "This is used as an approximate time window to limit how far the scan walks the log and significantly speeds up large logs, but messages are not guaranteed to be returned in order. "
	    "Defaults to -24h when omitted.")
    ("truncate-message", po::value<int>(&truncate_message), "Maximum length of message for each event log message text.")
    ("unique", po::value<bool>(&unique)->implicit_value("true"), "Shorthand for setting default unique index: ${log}-${source}-${id}.")
    ("bookmark", po::value<std::string>(&bookmark)->implicit_value("auto"), "Use bookmarks to only look for messages since last check (with the same bookmark name). If you set this to auto or leave it empty the bookmark name will be derived from your logs, filters, warn and crit.")
    ;
  // clang-format on
  if (!filter_helper.parse_options()) return;

  if (scan_range.empty()) scan_range = "-24h";

  if (unique) {
    filter_helper.set_default_index("${log}-${source}-${id}");
  }
  if (file_list.empty()) {
    file_list.push_back("Application");
    file_list.push_back("System");
  }

  // Hold every channel against [/settings/eventlog] 'log access' before the
  // log is opened. The defaults above go through the gate too: an operator who
  // restricted access did not exempt Application and System by not naming them,
  // and silently reading them would make the setting mean less than it says.
  for (std::string &log_name : file_list) {
    const check::access::decision decision = log_access_.resolve(log_name);
    if (!decision.allowed) return nscapi::protobuf::functions::set_response_bad(*response, decision.error);
    log_name = decision.value;
  }
  std::string bookmark_prefix = "auto,log[", bookmark_suffix;
  if (bookmark == "auto") {
    bookmark_suffix += "],filters[";
    for (const std::string &file : filter_helper.data.filter_string) {
      bookmark_suffix += "," + file;
    }
    bookmark_suffix += "],warn[";
    for (const std::string &file : filter_helper.data.warn_string) {
      bookmark_suffix += "," + file;
    }
    bookmark_suffix += "],crit[";
    for (const std::string &file : filter_helper.data.crit_string) {
      bookmark_suffix += "," + file;
    }
    bookmark_suffix += "]";
  }

  if (!filter_helper.build_filter(filter)) return;

  for (const std::string &file : file_list) {
    if (!bookmark_suffix.empty()) {
      bookmark = bookmark_prefix + file + bookmark_suffix;
    }
    std::string name = file;
    if (lookup_names_) {
      name = eventlog_wrapper::find_eventlog_name(name);
      if (file != name) {
        NSC_DEBUG_MSG_STD("Opening alternative log: " + utf8::cvt<std::string>(name));
      }
    }
    if (eventlog::api::supports_modern())
      check_modern(name, scan_range, truncate_message, filter, bookmark);
    else
      check_legacy(name, scan_range, truncate_message, filter);
  }
  filter_helper.post_process(filter);
}

bool CheckEventLog::commandLineExec(const int target_mode, const PB::Commands::ExecuteRequestMessage::Request &request,
                                    PB::Commands::ExecuteResponseMessage::Response *response, const PB::Commands::ExecuteRequestMessage &) {
  std::string command = request.command();
  if (command == "eventlog" && request.arguments_size() > 0) command = request.arguments(0);
  // else if (target_mode == NSCAPI::target_module && request.arguments_size() > 0)
  //	command = request.arguments(0);
  else if (command.empty() && target_mode == NSCAPI::target_module)
    command = "help";
  if (command == "insert-message" || command == "insert") {
    insert_eventlog(request, response);
    return true;
  } else if (command == "list-providers" || command == "list") {
    list_providers(request, response);
    return true;
  } else if (command == "add") {
    add_filter(request, response);
    return true;
  } else if (target_mode == NSCAPI::target_module) {
    nscapi::protobuf::functions::set_response_good(*response, "Usage: nscp eventlog [list|insert|add] --help");
    return true;
  }
  return false;
}

void CheckEventLog::list_providers(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  try {
    namespace po = boost::program_options;
    po::variables_map vm;
    po::options_description desc("Allowed options");
    bool help = false, channels = false, publishers = false, tasks = false, keywords = false, all = false;
    std::string publisher;
    // clang-format off
		desc.add_options()
			("help,h", po::bool_switch(&help), "Show help screen")
			("channels", po::bool_switch(&channels), "List channels (logs)")
			("publishers", po::bool_switch(&publishers), "List publisher (sources)")
			("tasks", po::bool_switch(&tasks), "List tasks")
			("keywords", po::bool_switch(&keywords), "List keywords")
			("publisher", po::value(&publisher), "Only list keywords and tasks for a given publisher")
			("all", po::bool_switch(&all), "List everything")
			;
    // clang-format on

    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);
    po::parsed_options parsed = cmd.allow_unregistered().run();
    po::store(parsed, vm);
    po::notify(vm);

    if (!channels && !publishers && !tasks && !keywords && !all) help = true;
    if (help) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return;
    }

    std::stringstream ss;

    if (channels || all) {
      if (all) ss << "Channels:\n";
      eventlog::evt_handle hProviders;
      hlp::buffer<WCHAR, LPWSTR> buffer(1024);
      DWORD dwBufferSize = 0;
      DWORD status = ERROR_SUCCESS;
      hProviders = eventlog::EvtOpenChannelEnum(NULL, 0);
      if (!hProviders) {
        NSC_LOG_ERROR("EvtOpenChannelEnum failed: " + error::lookup::last_error());
        return;
      }
      while (true) {
        if (!eventlog::EvtNextChannelPath(hProviders, static_cast<DWORD>(buffer.size()), buffer.get(), &dwBufferSize)) {
          status = GetLastError();
          if (ERROR_NO_MORE_ITEMS == status)
            break;
          else if (ERROR_INSUFFICIENT_BUFFER == status) {
            buffer.resize(dwBufferSize);
            if (!eventlog::EvtNextChannelPath(hProviders, static_cast<DWORD>(buffer.size()), buffer.get(), &dwBufferSize))
              throw nsclient::nsclient_exception("EvtNextChannelPath failed: " + error::lookup::last_error());
          } else if (status != ERROR_SUCCESS)
            throw nsclient::nsclient_exception("EvtNextChannelPath failed: " + error::lookup::last_error(status));
        }
        if (channels || all) {
          ss << utf8::cvt<std::string>(buffer.get()) << "\n";

        } else {
          eventlog::evt_handle hProvider;

          hProvider = eventlog::EvtOpenPublisherMetadata(NULL, buffer.get(), NULL, 0, 0);
          if (!hProvider) {
            ss << "Failed to open provider: " << error::lookup::last_error() << "\n";
            continue;
          }

          bool match = false;
          if (tasks) {
            eventlog::eventlog_table tbl = eventlog::fetch_table(hProvider, eventlog::api::EvtPublisherMetadataTasks,
                                                                 eventlog::api::EvtPublisherMetadataTaskValue, eventlog::api::EvtPublisherMetadataTaskName);
            if (tbl.size() > 0) {
              ss << utf8::cvt<std::string>(buffer.get()) << "\n";
              match = true;
              ss << "Tasks:\n";
              for (const eventlog::eventlog_table::value_type &v : tbl) {
                ss << " * " << v.second << "\n";
              }
            }
          }
          if (keywords) {
            eventlog::eventlog_table tbl =
                eventlog::fetch_table(hProvider, eventlog::api::EvtPublisherMetadataKeywords, eventlog::api::EvtPublisherMetadataKeywordValue,
                                      eventlog::api::EvtPublisherMetadataKeywordName);
            if (tbl.size() > 0) {
              if (!match) ss << utf8::cvt<std::string>(buffer.get()) << "\n";
              match = true;
              ss << "Keywords:\n";
              for (const eventlog::eventlog_table::value_type &v : tbl) {
                ss << " * " << v.second << "\n";
              }
            }
          }
        }
      }
    }

    if (publishers || tasks || keywords || all) {
      if (all) ss << "\n\nPublisher:\n";
      if (!publisher.empty()) {
        eventlog::evt_handle hProvider;

        hProvider = eventlog::EvtOpenPublisherMetadata(NULL, utf8::cvt<std::wstring>(publisher).c_str(), NULL, 0, 0);
        if (!hProvider) {
          ss << "Failed to open provider: " << error::lookup::last_error() << "\n";
        }

        bool match = false;
        if (tasks) {
          eventlog::eventlog_table tbl = eventlog::fetch_table(hProvider, eventlog::api::EvtPublisherMetadataTasks,
                                                               eventlog::api::EvtPublisherMetadataTaskValue, eventlog::api::EvtPublisherMetadataTaskName);
          if (tbl.size() > 0) {
            ss << publisher << "\n";
            match = true;
            ss << "Tasks:\n";
            for (const eventlog::eventlog_table::value_type &v : tbl) {
              ss << " * " << v.second << " (" << v.first << ")\n";
            }
          }
        }
        if (keywords) {
          eventlog::eventlog_table tbl = eventlog::fetch_table(hProvider, eventlog::api::EvtPublisherMetadataKeywords,
                                                               eventlog::api::EvtPublisherMetadataKeywordValue, eventlog::api::EvtPublisherMetadataKeywordName);
          if (tbl.size() > 0) {
            if (!match) ss << publisher << "\n";
            match = true;
            ss << "Keywords:\n";
            for (const eventlog::eventlog_table::value_type &v : tbl) {
              ss << " * " << v.second << " (" << v.first << ")\n";
            }
          }
        }
      } else {
        eventlog::evt_handle hProviders;
        hlp::buffer<WCHAR, LPWSTR> buffer(1024);
        DWORD dwBufferSize = 0;
        DWORD status = ERROR_SUCCESS;
        hProviders = eventlog::EvtOpenPublisherEnum(NULL, 0);
        if (!hProviders) {
          NSC_LOG_ERROR("EvtOpenPublisherEnum failed: " + error::lookup::last_error());
          return;
        }
        while (true) {
          if (!eventlog::EvtNextPublisherId(hProviders, static_cast<DWORD>(buffer.size()), buffer.get(), &dwBufferSize)) {
            status = GetLastError();
            if (ERROR_NO_MORE_ITEMS == status)
              break;
            else if (ERROR_INSUFFICIENT_BUFFER == status) {
              buffer.resize(dwBufferSize);
              if (!eventlog::EvtNextPublisherId(hProviders, static_cast<DWORD>(buffer.size()), buffer.get(), &dwBufferSize))
                throw nsclient::nsclient_exception("EvtNextChannelPath failed: " + error::lookup::last_error());
            } else if (status != ERROR_SUCCESS)
              throw nsclient::nsclient_exception("EvtNextChannelPath failed: " + error::lookup::last_error(status));
          }
          if (channels || all) {
            ss << utf8::cvt<std::string>(buffer.get()) << "\n";

          } else {
            eventlog::evt_handle hProvider;

            hProvider = eventlog::EvtOpenPublisherMetadata(NULL, buffer.get(), NULL, 0, 0);
            if (!hProvider) {
              ss << "Failed to open provider: " << error::lookup::last_error() << "\n";
              continue;
            }

            bool match = false;
            if (tasks) {
              eventlog::eventlog_table tbl = eventlog::fetch_table(hProvider, eventlog::api::EvtPublisherMetadataTasks,
                                                                   eventlog::api::EvtPublisherMetadataTaskValue, eventlog::api::EvtPublisherMetadataTaskName);
              if (tbl.size() > 0) {
                ss << utf8::cvt<std::string>(buffer.get()) << "\n";
                match = true;
                ss << "Tasks:\n";
                for (const eventlog::eventlog_table::value_type &v : tbl) {
                  ss << " * " << v.second << " (" << v.first << ")\n";
                }
              }
            }
            if (keywords) {
              eventlog::eventlog_table tbl =
                  eventlog::fetch_table(hProvider, eventlog::api::EvtPublisherMetadataKeywords, eventlog::api::EvtPublisherMetadataKeywordValue,
                                        eventlog::api::EvtPublisherMetadataKeywordName);
              if (tbl.size() > 0) {
                if (!match) ss << utf8::cvt<std::string>(buffer.get()) << "\n";
                match = true;
                ss << "Keywords:\n";
                for (const eventlog::eventlog_table::value_type &v : tbl) {
                  ss << " * " << v.second << " (" << v.first << ")\n";
                }
              }
            }
          }
        }
      }
    }

    nscapi::protobuf::functions::set_response_good(*response, ss.str());

  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to parse command line: ", e);
    return nscapi::protobuf::functions::set_response_bad(*response, "Error");
  }
}

void CheckEventLog::add_filter(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  try {
    namespace po = boost::program_options;
    po::variables_map vm;
    po::options_description desc("Allowed options");
    bool help = false;
    std::string alias, filter, target, log;
    // clang-format off
		desc.add_options()
			("help,h", po::bool_switch(&help), "Show help screen")
			("alias", po::value(&alias), "The alias of the new filter")
			("filter", po::value(&filter)->default_value("level = 'error'"), "The filter of the new filter to add")
			("target", po::value(&target)->default_value("log"), "Where messages are sent")
			("log", po::value(&log)->default_value("application"), "The log file to subscribe to")
			;
    // clang-format on

    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);
    po::parsed_options parsed = cmd.allow_unregistered().run();
    po::store(parsed, vm);
    po::notify(vm);

    if (alias.empty()) help = true;
    if (help) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return;
    }

    nscapi::protobuf::functions::settings_query s(get_id());
    s.set("/settings/eventlog/real-time", "enabled", "true");
    s.set("/settings/eventlog/real-time/filters/" + alias, "filter", filter);
    s.set("/settings/eventlog/real-time/filters/" + alias, "target", target);
    s.set("/settings/eventlog/real-time/filters/" + alias, "log", log);
    s.set("/modules", "CheckEventLog", "enabled");
    s.save();
    get_core()->settings_query(s.request(), s.response());
    if (!s.validate_response()) {
      nscapi::protobuf::functions::set_response_bad(*response, s.get_response_error());
      return;
    }

    nscapi::protobuf::functions::set_response_good(*response, "FIlter " + alias + " added");

  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to parse command line: ", e);
    return nscapi::protobuf::functions::set_response_bad(*response, "Error");
  }
}

void CheckEventLog::insert_eventlog(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response) {
  try {
    namespace po = boost::program_options;

    std::string type, severity;
    std::string source_name;
    std::vector<std::string> strings;
    WORD wEventID = 0, category = 0, customer = 0;
    WORD facility = 0;
    po::options_description desc("Allowed options");
    // clang-format off
		desc.add_options()
			("help,h", "Show help screen")
			("source,s", po::value<std::string>(&source_name)->default_value("Application Error"), "source to use")
			("type,t", po::value<std::string>(&type), "Event type")
			("level,l", po::value<std::string>(&type), "Event level (type)")
			("facility,f", po::value<WORD>(&facility), "Facility/Qualifier")
			("qualifier,q", po::value<WORD>(&facility), "Facility/Qualifier")
			("severity", po::value<std::string>(&severity), "Event severity")
			("category,c", po::value<WORD>(&category), "Event category")
			("customer", po::value<WORD>(&customer), "Customer bit 0,1")
			("arguments,a", po::value<std::vector<std::string> >(&strings), "Message arguments (strings)")
			("id,i", po::value<WORD>(&wEventID), "Event ID")
			;
    // clang-format on

    nscapi::program_options::basic_command_line_parser cmd(request);
    cmd.options(desc);

    po::parsed_options parsed = cmd.run();
    boost::program_options::variables_map vm;
    po::store(parsed, vm);
    po::notify(vm);

    if (vm.count("help")) {
      nscapi::protobuf::functions::set_response_good(*response, nscapi::program_options::help(desc));
      return;
    }

    event_source source(utf8::cvt<std::wstring>(source_name));
    WORD wType = EventLogRecord::translateType(type);
    WORD wSeverity = EventLogRecord::translateSeverity(severity);
    DWORD tID = (wEventID & 0xffff) | ((facility & 0xfff) << 16) | ((customer & 0x1) << 29) | ((wSeverity & 0x3) << 30);
    LPCWSTR *string_data = new LPCWSTR[strings.size() + 1];
    std::vector<std::wstring> wstrings;
    int i = 0;
    // TODO: FIxme this is broken!
    for (const std::string &s : strings) {
      wstrings.push_back(utf8::cvt<std::wstring>(s));
    }
    for (const std::wstring &s : wstrings) {
      string_data[i++] = s.c_str();
    }
    string_data[i++] = 0;

    if (!ReportEvent(source, wType, category, tID, NULL, static_cast<WORD>(strings.size()), 0, string_data, NULL)) {
      delete[] string_data;
      return nscapi::protobuf::functions::set_response_bad(*response, "Could not report the event: " + error::lookup::last_error());
    } else {
      delete[] string_data;
      return nscapi::protobuf::functions::set_response_good(*response, "Message reported successfully");
    }
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to parse command line: ", e);
    return nscapi::protobuf::functions::set_response_bad(*response, "Error");
  }
}
