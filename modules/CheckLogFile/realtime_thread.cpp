// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "realtime_thread.hpp"

#include <algorithm>
#include <boost/filesystem.hpp>
#include <error/error.hpp>
#include <nscapi/macros.hpp>
#include <nscapi/nscapi_core_helper.hpp>
#include <nscapi/nscapi_helper_singleton.hpp>
#include <parsers/filter/realtime_helper.hpp>
#include <set>
#include <simple_timer.hpp>
#include <str/utils.hpp>
#include <threads/guarded_thread.hpp>
#include <vector>

#include "filter.hpp"
#include "realtime_data.hpp"

#ifdef WIN32
#define WIN32_LEAN_AND_MEAN  // Exclude rarely-used stuff from Windows headers
#include <windows.h>
#endif

#ifndef WIN32
#include "log_watcher.hpp"
#endif

typedef parsers::where::realtime_filter_helper<runtime_data, filters::filter_config_object> filter_helper;

#ifndef WIN32
namespace {
constexpr int max_wait_ms = 60 * 1000;
}
#endif

void real_time_thread::thread_proc() {
  filter_helper helper(core, plugin_id);
  std::list<std::string> logs;

  for (std::shared_ptr<filters::filter_config_object> object : filters_.get_object_list()) {
    runtime_data data;
    data.set_split(object->line_split, object->column_split);
    data.set_read_from_start(object->read_from_start);
    for (const std::string &file : object->files) {
      boost::filesystem::path path = file;
      data.add_file(path);
#ifdef WIN32
      if (boost::filesystem::is_directory(path)) {
        logs.push_back(path.string());
      } else {
        path = path.remove_filename();
        if (boost::filesystem::is_directory(path)) {
          logs.push_back(path.string());
        } else {
          NSC_LOG_ERROR("Failed to find folder for " + object->get_alias() + ": " + path.string());
          continue;
        }
      }
#else
      // A file that is not there yet is still handed to the watcher, which
      // reports it and, where it can, waits for it.
      boost::system::error_code ec;
      const boost::filesystem::file_status status = boost::filesystem::status(path, ec);
      if (boost::filesystem::exists(status) && !boost::filesystem::is_regular_file(status)) {
        NSC_LOG_ERROR("Not a regular file, so it will not be monitored, for " + object->get_alias() + ": " + path.string());
        continue;
      }
      logs.push_back(path.string());
#endif
    }
    helper.add_item(object, data, "logfile");
  }

  logs.sort();
  logs.unique();
  NSC_DEBUG_MSG_STD("Subscribing to folders: " + str::utils::joinEx(logs, ", "));
  std::vector<std::string> files_list(logs.begin(), logs.end());
#ifdef WIN32
  // handles[0] is the stop event; handles[i+1] watches watched_folders[i].
  // A folder that cannot be watched (deleted, renamed or ACL'd away between
  // the is_directory() check above and here) yields INVALID_HANDLE_VALUE.
  // Such a handle makes every WaitForMultipleObjects on the whole array
  // return WAIT_FAILED - including the stop event in slot 0 - so it must be
  // dropped rather than waited on.
  std::vector<HANDLE> handles;
  std::vector<std::string> watched_folders;
  handles.push_back(stop_signal_.native_handle());
  for (const std::string &folder : files_list) {
    const HANDLE handle = FindFirstChangeNotification(utf8::cvt<std::wstring>(folder).c_str(), TRUE, FILE_NOTIFY_CHANGE_SIZE);
    if (handle == INVALID_HANDLE_VALUE || handle == nullptr) {
      NSC_LOG_ERROR("Failed to watch folder (it will not be monitored): " + folder + ": " + error::lookup::last_error());
      continue;
    }
    handles.push_back(handle);
    watched_folders.push_back(folder);
  }
  if (watched_folders.empty()) {
    // Still worth running: the loop's timeout path drives the filter's
    // ok/stale processing, and the stop event has to stay waitable.
    NSC_LOG_ERROR("No log folders could be watched, only time-based processing will run");
  }
#else
  std::vector<std::string> watch_errors;
  const std::unique_ptr<log_watcher::watcher> watcher = log_watcher::create(files_list, stop_signal_.wait_fd(), watch_errors);
  for (const std::string &error : watch_errors) NSC_LOG_ERROR(error);
#endif
  unsigned int wait_failures = 0;

  helper.touch_all();

  // `run on startup` submissions are delivered from inside the loop rather
  // than as a one-shot here: this thread starts while later plugins (for
  // instance the SimpleCache behind a `destination = cache`) may still be
  // loading, so failed attempts are retried across the loop's waits - which
  // are shortened while priming is outstanding - until the destination's
  // channel exists.
  bool startup_done = !helper.has_pending_startup();

  while (true) {
    if (!startup_done) startup_done = helper.process_startup();
    filter_helper::op_duration dur = helper.find_minimum_timeout();
    if (!startup_done && (!dur || dur.value() > boost::posix_time::milliseconds(500))) dur = boost::posix_time::milliseconds(500);
    std::string trigger_folder;
    std::set<std::string> replaced;
#ifdef WIN32
    DWORD dwWaitTime = INFINITE;
    if (dur && dur.value().total_milliseconds() < 0)
      dwWaitTime = 0;
    else if (dur)
      dwWaitTime = static_cast<DWORD>(dur.value().total_milliseconds());
    const DWORD dwWaitReason = WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, dwWaitTime);
    if (dwWaitReason == WAIT_TIMEOUT) {
      // we take care of this below...
    } else if (dwWaitReason == WAIT_OBJECT_0) {
      break;
    } else if (dwWaitReason > WAIT_OBJECT_0 && dwWaitReason <= (WAIT_OBJECT_0 + watched_folders.size())) {
      const std::size_t id = dwWaitReason - WAIT_OBJECT_0;
      FindNextChangeNotification(handles[id]);
      trigger_folder = watched_folders[id - 1];
    } else if (dwWaitReason == WAIT_FAILED) {
      // Nothing in the array is waitable any more (a watched folder was
      // removed under us, or a handle went stale). Without this branch the
      // wait returns immediately every iteration and the loop spins at 100%
      // CPU on a core - and because the stop event is in the same failing
      // array, its signal is never reported, so stop()'s join() never
      // returns and shutdown hangs. Bail out on a budget, mirroring
      // CheckEventLog's loop.
      if (++wait_failures == 1) {
        NSC_LOG_ERROR("Failed to wait for log folder changes: " + error::lookup::last_error());
      }
      if (wait_failures > 100) {
        NSC_LOG_ERROR("Too many wait failures in the logfile loop, giving up on realtime monitoring");
        break;
      }
      continue;
    }
#else
    // Never longer than a minute: a change no event was reported for (a file
    // that could not be watched, or on Linux one that was rotated) is then
    // still found.
    long long timeout = max_wait_ms;
    if (dur) timeout = std::max(0LL, std::min<long long>(max_wait_ms, dur.value().total_milliseconds()));
    log_watcher::event what;
    std::string wait_error;
    const log_watcher::wait_result reason = watcher->wait(static_cast<int>(timeout), what, wait_error);
    if (reason == log_watcher::wait_result::stopped) break;
    if (reason == log_watcher::wait_result::failed) {
      // A wait that fails returns at once, so without a budget the loop would
      // spin on it.
      if (++wait_failures == 1) NSC_LOG_ERROR("Failed to wait for log file changes: " + wait_error);
      if (wait_failures > 100) {
        NSC_LOG_ERROR("Too many wait failures in the logfile loop, giving up on realtime monitoring");
        break;
      }
      continue;
    }
    // A timeout is processed like a change: it is what submits the `maximum
    // age` message.
    trigger_folder = what.file;
    replaced = what.replaced;
#endif
    helper.process_items(std::shared_ptr<runtime_data::transient_data_impl>(new runtime_data::transient_data_impl(trigger_folder, replaced)));
  }

#ifdef WIN32
  // handles[0] is the stop event, which stop() owns and closes; the rest are
  // change-notification handles created here and never released before.
  for (std::size_t i = 1; i < handles.size(); i++) {
    FindCloseChangeNotification(handles[i]);
  }
#endif
  return;
}

bool real_time_thread::start() {
  if (!enabled_) return true;
  // Never spawn the monitor thread unless the stop primitive exists. Without it
  // the thread cannot be signalled: on POSIX poll() silently ignores a -1 fd, on
  // Windows a null handle makes every WaitForMultipleObjects return WAIT_FAILED.
  // Either way stop()'s join() would block forever and take service shutdown
  // with it, so a failure here has to disable realtime monitoring rather than
  // start something unstoppable.
  // See threads::stop_signal for why the Windows event is unnamed and why a
  // failure here must not start a thread.
  std::string error;
  if (!stop_signal_.create(error)) {
    NSC_LOG_ERROR("Failed to create stop signal, realtime log monitoring is disabled: " + error);
    return false;
  }
  thread_ = threads::start_guarded_thread("checklogfile realtime", [this]() { this->thread_proc(); }, NSC_THREAD_REPORTER);
  return true;
}
bool real_time_thread::stop() {
  if (!enabled_) return true;
  stop_signal_.signal();
  if (thread_) {
    thread_->join();
    thread_.reset();
  }
  // Release the signal primitive after the join so a stop/start cycle gets a
  // fresh one instead of leaking a handle (or a pipe fd pair) per cycle.
  stop_signal_.close();
  return true;
}

void real_time_thread::add_realtime_filter(nscapi::settings_helper::settings_impl_interface_ptr proxy, std::string key, std::string query) {
  try {
    filters_.add(proxy, key, query);
  } catch (const std::exception &e) {
    NSC_LOG_ERROR_EXR("Failed to add command: " + utf8::cvt<std::string>(key), e);
  } catch (...) {
    NSC_LOG_ERROR_EX("Failed to add command: " + utf8::cvt<std::string>(key));
  }
}

void real_time_thread::ensure_default(nscapi::settings_helper::settings_impl_interface_ptr proxy) { filters_.ensure_default(proxy); }
