// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <MSTask.h>
#include <atlbase.h>
#include <atlsafe.h>
#include <taskschd.h>

#include <boost/optional.hpp>
#include <error/error.hpp>
#include <map>
#include <memory>
#include <nsclient/nsclient_exception.hpp>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/helpers.hpp>
#include <parsers/where/engine.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <parsers/where/node.hpp>
#include <str/format.hpp>
#include <str/utils.hpp>
#include <string>

#include "task_duration.hpp"

namespace tasksched_filter {
namespace helpers {
struct task_sched_date {
  unsigned long long date_;
  bool never_;
  task_sched_date() : never_(false), date_(0) {}
  task_sched_date(bool never) : never_(never), date_(0) {}
  task_sched_date(unsigned long long date) : never_(false), date_(date) {}
  void operator=(unsigned long long date) {
    date_ = date;
    never_ = false;
  }
  bool has_run() const { return !never_; }
  operator unsigned long long() {
    if (never_ || date_ == 0) return 0;
    return str::format::filetime_to_time(date_);
  }
  operator const unsigned long long() const {
    if (never_ || date_ == 0) return 0;
    return str::format::filetime_to_time(date_);
  }
};
typedef boost::optional<std::string> op_string;
typedef boost::optional<unsigned long> op_dword;
typedef boost::optional<unsigned short> op_word;
typedef boost::optional<long> op_long;
typedef boost::optional<task_sched_date> op_date;
typedef boost::optional<bool> op_bool;

template <typename TRawType, typename TType, typename TObject>
struct fetch_traits {
  typedef typename TRawType raw_type;
  typedef typename TType data_type;
  typedef typename TObject object_type;
  typedef HRESULT (__stdcall TObject::*fun_ptr_type)(TRawType *);
};
template <typename TObject>
struct lpwstr_traits : public fetch_traits<LPWSTR, std::string, TObject> {
  static std::string get_default() { return ""; }
  static void cleanup(LPWSTR obj) { CoTaskMemFree(obj); }
  static bool has_failed(HRESULT hr) { return FAILED(hr); }
  // NULL for stock tasks (comment, creator, max_run_time): never construct a string from it.
  static std::string convert(HRESULT, LPWSTR value) { return value ? utf8::cvt<std::string>(value) : std::string(); }
};
template <typename TObject>
struct bstr_traits : public fetch_traits<BSTR, std::string, TObject> {
  static std::string get_default() { return ""; }
  static void cleanup(BSTR value) { SysFreeString(value); }
  static bool has_failed(HRESULT hr) { return FAILED(hr); }
  // NULL for stock tasks (comment, creator, max_run_time): never construct a string from it.
  static std::string convert(HRESULT, LPWSTR value) { return value ? utf8::cvt<std::string>(value) : std::string(); }
};
template <typename TTarget, typename TReturn, typename TObject>
struct word_traits : public fetch_traits<TTarget, TReturn, TObject> {
  static TReturn get_default() { return 0; }
  static void cleanup(TTarget) {}
  static bool has_failed(HRESULT hr) { return FAILED(hr); }
  static TReturn convert(HRESULT, TTarget value) { return value; }
};
template <typename TRawType, typename TObject>
struct date_traits : public fetch_traits<TRawType, task_sched_date, TObject> {
  typedef task_sched_date TReturn;
  static TReturn get_default() { return task_sched_date(); }
  static void cleanup(TRawType) {}
  static bool has_failed(HRESULT hr) { return FAILED(hr) && hr != SCHED_S_TASK_HAS_NOT_RUN; }

  // Task Scheduler hands out local wall-clock times. Convert with the UTC
  // offset in force on that date (TzSpecificLocalTimeToSystemTime), not with
  // today's (LocalFileTimeToFileTime): otherwise a run on the far side of a
  // daylight-saving change reads an hour off.
  static unsigned long long convert_time(const SYSTEMTIME &time) {
    SYSTEMTIME utc;
    FILETIME fileTime;
    if (!TzSpecificLocalTimeToSystemTime(nullptr, &time, &utc)) utc = time;
    SystemTimeToFileTime(&utc, &fileTime);
    return ((fileTime.dwHighDateTime * ((unsigned long long)MAXDWORD + 1)) + (unsigned long long)fileTime.dwLowDateTime);
  }
  static unsigned long long convert_time(const DATE &date) {
    SYSTEMTIME time;
    ::VariantTimeToSystemTime(date, &time);
    return convert_time(time);
  }

  static TReturn convert(HRESULT hr, TRawType &value) {
    if (hr == SCHED_S_TASK_HAS_NOT_RUN) return task_sched_date(true);
    return task_sched_date(convert_time(value));
  }
};
// Next-run time is special: a task with no upcoming run (disabled, no more
// triggers, on-demand only) makes get_NextRunTime return a non-S_OK HRESULT
// (e.g. SCHED_S_TASK_NO_MORE_RUNS) or leave the DATE unset. Treat any non-S_OK
// result as "no next run" (the never_ sentinel) instead of throwing, so one
// such task does not abort a wildcard check over many tasks.
template <typename TRawType, typename TObject>
struct next_run_date_traits : public date_traits<TRawType, TObject> {
  static bool has_failed(HRESULT) { return false; }
  static task_sched_date convert(HRESULT hr, TRawType &value) {
    if (hr != S_OK) return task_sched_date(true);
    return task_sched_date(date_traits<TRawType, TObject>::convert_time(value));
  }
};
template <typename TTarget, typename TReturn, typename TObject>
struct bool_traits : public fetch_traits<TTarget, TReturn, TObject> {
  static TReturn get_default() { return false; }
  static void cleanup(TTarget) {}
  static bool has_failed(HRESULT hr) { return FAILED(hr); }
  static TReturn convert(HRESULT, TTarget value) { return value == VARIANT_TRUE; }
};

template <typename traits>
struct com_variable {
  typedef typename traits::fun_ptr_type fun_ptr_type;
  typedef typename traits::data_type data_type;
  typedef typename traits::raw_type raw_type;
  typedef typename traits::object_type object_type;

  boost::optional<data_type> data_;
  fun_ptr_type fun_;

  com_variable(fun_ptr_type fun) : fun_(fun) {}

  bool inline fetch_data(object_type *object, data_type &data, const std::string &title) {
    raw_type tmp;
    HRESULT hr = (object->*fun_)(&tmp);
    if (traits::has_failed(hr)) {
      throw nsclient::nsclient_exception("Failed to fetch " + title + ": " + ::error::format::from_system(hr));
    } else {
      data = traits::convert(hr, tmp);
      traits::cleanup(tmp);
      return true;
    }
  }

  data_type operator()(object_type *object, const std::string &title) {
    if (!data_) {
      data_type tmp;
      if (fetch_data(object, tmp, title))
        data_.reset(tmp);
      else
        data_.reset(traits::get_default());
    }
    return data_.value();
  }
};
}  // namespace helpers

struct filter_obj {
  virtual bool is_new() = 0;

  virtual std::string show() = 0;

  virtual std::string get_folder() = 0;
  virtual std::string get_title() = 0;

  virtual std::string get_account_name() = 0;
  virtual std::string get_application_name() = 0;
  virtual std::string get_comment() = 0;
  virtual std::string get_creator() = 0;
  virtual std::string get_parameters() = 0;
  virtual std::string get_working_directory() = 0;

  virtual long long get_exit_code() = 0;
  virtual long long get_flags() = 0;
  virtual long long get_max_run_time() = 0;
  virtual long long get_priority() = 0;

  virtual long long is_enabled() = 0;
  virtual long long get_status() = 0;
  virtual std::string get_status_s() = 0;
  virtual long long get_most_recent_run_time() = 0;
  virtual std::string get_most_recent_run_time_s() = 0;
  virtual bool get_has_run() = 0;
  virtual long long get_next_run_time() = 0;
  virtual std::string get_next_run_time_s() = 0;
  virtual long long get_number_of_missed_runs() = 0;
  virtual long long get_last_run_age() = 0;

  virtual bool get_hidden() = 0;
  virtual std::string get_uri() = 0;
};

struct old_filter_obj : public filter_obj {
  typedef helpers::com_variable<helpers::lpwstr_traits<ITask> > string_variable;
  typedef helpers::com_variable<helpers::word_traits<WORD, long, ITask> > word_variable;
  typedef helpers::com_variable<helpers::word_traits<DWORD, long long, ITask> > dword_variable;
  typedef helpers::com_variable<helpers::word_traits<HRESULT, long long, ITask> > hresult_variable;
  typedef helpers::com_variable<helpers::date_traits<SYSTEMTIME, ITask> > date_variable;
  typedef helpers::com_variable<helpers::next_run_date_traits<SYSTEMTIME, ITask> > next_run_date_variable;

  // Counted reference: the enumeration loop releases its own pointer before
  // warn/crit are evaluated in match_post().
  CComPtr<ITask> task;
  std::string title;
  string_variable account_name;
  string_variable application_name;
  string_variable comment;
  string_variable creator;
  string_variable parameters;
  string_variable working_directory;

  dword_variable exit_code;
  dword_variable flags;
  dword_variable max_run_time;
  dword_variable priority;

  hresult_variable status;
  date_variable most_recent_run_time;
  next_run_date_variable next_run_time;

  old_filter_obj(ITask *task, std::string title);

  bool is_new() { return false; }

  std::string show() const { return title; }
  std::string get_title() { return title; }
  std::string get_folder() { return "/"; }
  std::string show() { return get_title(); }

  long long is_enabled() { return ((get_status() & SCHED_S_TASK_DISABLED) == SCHED_S_TASK_DISABLED) ? 0 : 1; }

  std::string get_account_name() { return account_name(task, title); }
  std::string get_application_name() { return application_name(task, title); }
  std::string get_comment() { return comment(task, title); }
  std::string get_creator() { return creator(task, title); }
  std::string get_parameters() { return parameters(task, title); }
  std::string get_working_directory() { return working_directory(task, title); }

  long long get_exit_code() { return exit_code(task, title); }
  long long get_flags() { return flags(task, title); }
  // GetMaxRunTime is in milliseconds, INFINITE for no limit; the keyword is
  // seconds with 0 for no limit on both APIs.
  long long get_max_run_time() {
    const long long ms = max_run_time(task, title);
    return ms == INFINITE ? 0 : ms / 1000;
  }
  long long get_priority() { return priority(task, title); }

  long long get_status() { return status(task, title); }
  std::string get_status_s() {
    long long i = get_status();
    if (i == SCHED_S_TASK_READY) return "ready";
    if (i == SCHED_S_TASK_RUNNING) return "running";
    if (i == SCHED_S_TASK_NOT_SCHEDULED) return "not_scheduled";
    if (i == SCHED_S_TASK_HAS_NOT_RUN) return "has_not_run";
    if (i == SCHED_S_TASK_DISABLED) return "disabled";
    if (i == SCHED_S_TASK_NO_MORE_RUNS) return "has_more_runs";
    if (i == SCHED_S_TASK_NO_VALID_TRIGGERS) return "no_valid_triggers";
    return str::xtos(i);
  }
  long long get_most_recent_run_time() { return most_recent_run_time(task, title); }
  std::string get_most_recent_run_time_s() { return str::format::format_date(get_most_recent_run_time()); }
  bool get_has_run() { return most_recent_run_time(task, title).has_run(); }
  long long get_next_run_time() { return next_run_time(task, title); }
  std::string get_next_run_time_s() {
    const long long t = get_next_run_time();
    return t == 0 ? "none" : str::format::format_date(t);
  }
  // The legacy ITask API has no missed-runs counter; report 0 rather than
  // throwing, so the field can appear in default output on downlevel systems.
  long long get_number_of_missed_runs() { return 0; }
  long long get_last_run_age() {
    if (!get_has_run()) return -1;
    return parsers::where::constants::get_now() - get_most_recent_run_time();
  }
  // The legacy ITask API exposes neither the "hidden" setting nor a task URI;
  // return inert defaults (like get_number_of_missed_runs) so the keywords still
  // resolve on downlevel systems instead of aborting a wildcard check.
  bool get_hidden() { return false; }
  std::string get_uri() { return ""; }
};

struct new_filter_obj : public filter_obj {
  typedef helpers::com_variable<helpers::bstr_traits<IRegisteredTask> > string_variable;
  typedef helpers::com_variable<helpers::word_traits<WORD, long, IRegisteredTask> > word_variable;
  typedef helpers::com_variable<helpers::word_traits<LONG, long, IRegisteredTask> > long_variable;
  typedef helpers::com_variable<helpers::word_traits<DWORD, long long, IRegisteredTask> > dword_variable;
  typedef helpers::com_variable<helpers::word_traits<TASK_STATE, long long, IRegisteredTask> > state_variable;
  typedef helpers::com_variable<helpers::word_traits<HRESULT, long long, IRegisteredTask> > hresult_variable;
  typedef helpers::com_variable<helpers::date_traits<DATE, IRegisteredTask> > date_variable;
  typedef helpers::com_variable<helpers::next_run_date_traits<DATE, IRegisteredTask> > next_run_date_variable;
  typedef helpers::com_variable<helpers::bool_traits<VARIANT_BOOL, bool, IRegisteredTask> > bool_variable;
  typedef helpers::com_variable<helpers::bstr_traits<IRegistrationInfo> > info_string_variable;
  typedef helpers::com_variable<helpers::word_traits<int, long long, ITaskSettings> > settings_int_variable;
  typedef helpers::com_variable<helpers::bstr_traits<ITaskSettings> > settings_string_variable;
  typedef helpers::com_variable<helpers::bool_traits<VARIANT_BOOL, bool, ITaskSettings> > settings_bool_variable;

  // Counted reference, for the same reason as old_filter_obj::task.
  CComPtr<IRegisteredTask> task;
  CComPtr<IRegistrationInfo> reginfo;
  CComPtr<ITaskSettings> settings;
  CComPtr<ITaskDefinition> def;

  std::string folder;
  string_variable title;
  long_variable exit_code;
  state_variable status;
  bool_variable enabled;
  date_variable most_recent_run_time;
  next_run_date_variable next_run_time;
  long_variable number_of_missed_runs;
  info_string_variable comment;
  info_string_variable creator;
  settings_int_variable priority;
  settings_string_variable max_run_time;
  string_variable uri;
  settings_bool_variable hidden;
  std::string str_title;

  new_filter_obj(IRegisteredTask *task, std::string folder);

  bool is_new() { return true; }

  CComPtr<IRegistrationInfo> get_reginfo();
  CComPtr<ITaskSettings> get_settings();
  CComPtr<ITaskDefinition> get_def();

  std::string get_folder() { return folder; }

  long long is_enabled() { return enabled(task, get_title()); }
  std::string show() { return folder + "\\" + get_title(); }

  std::string get_title() {
    if (str_title.empty()) str_title = title(task, "unknown");
    return str_title;
  }
  std::string get_account_name() { throw nsclient::nsclient_exception("account_name is not supported"); }
  std::string get_application_name() { throw nsclient::nsclient_exception("application_name is not supported"); }
  std::string get_comment() { return comment(get_reginfo(), get_title()); }
  std::string get_creator() { return creator(get_reginfo(), get_title()); }

  std::string get_parameters() { throw nsclient::nsclient_exception("get_parameters is not supported"); }
  std::string get_working_directory() { throw nsclient::nsclient_exception("working_directory is not supported"); }

  long long get_exit_code() { return exit_code(task, get_title()); }
  long long get_flags() { throw nsclient::nsclient_exception("flags is not supported"); }
  long long get_max_run_time() { return convert_runtime(max_run_time(get_settings(), get_title())); }
  long long get_priority() { return priority(get_settings(), get_title()); }

  long long get_status() { return status(task, get_title()); }
  std::string get_status_s() {
    long long i = get_status();
    if (i == TASK_STATE_QUEUED) return "queued";
    if (i == TASK_STATE_UNKNOWN) return "unknown";
    if (i == TASK_STATE_READY) return "ready";
    if (i == TASK_STATE_RUNNING) return "running";
    if (i == TASK_STATE_DISABLED) return "disabled";
    return str::xtos(i);
  }
  long long get_most_recent_run_time() { return most_recent_run_time(task, get_title()); }
  std::string get_most_recent_run_time_s() { return str::format::format_date(get_most_recent_run_time()); }
  bool get_has_run() { return most_recent_run_time(task, get_title()).has_run(); }
  // A disabled task keeps reporting the time its trigger would next fire;
  // it will not run then, so it has no next run.
  long long get_next_run_time() {
    if (!is_enabled()) return 0;
    return next_run_time(task, get_title());
  }
  std::string get_next_run_time_s() {
    const long long t = get_next_run_time();
    return t == 0 ? "none" : str::format::format_date(t);
  }
  long long get_number_of_missed_runs() { return number_of_missed_runs(task, get_title()); }
  // Seconds since the task last ran; -1 when it has never run so a naive
  // now-minus-zero does not read as a ~55-year age.
  long long get_last_run_age() {
    if (!get_has_run()) return -1;
    return parsers::where::constants::get_now() - get_most_recent_run_time();
  }
  // Task URI = the registered task's full path (e.g. \Microsoft\Windows\...\Name),
  // matching MSFT_ScheduledTask's `uri`. hidden is the definition's
  // ITaskSettings "Hidden" flag (tasks the UI hides by default).
  std::string get_uri() { return uri(task, get_title()); }
  bool get_hidden() { return hidden(get_settings(), get_title()); }

  // ExecutionTimeLimit is an XML duration; PT0S (and an unset limit) mean
  // no limit, which reads 0 like the legacy INFINITE.
  long long convert_runtime(const std::string &limit) { return limit.empty() ? 0 : parse_task_duration(limit); }
};

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  static const parsers::where::value_type type_custom_state = parsers::where::type_custom_int_1;

  filter_obj_handler();
};
typedef modern_filter::modern_filters<tasksched_filter::filter_obj, tasksched_filter::filter_obj_handler> filter;
}  // namespace tasksched_filter
