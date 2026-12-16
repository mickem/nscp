// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// check_tasksched's record and keyword registry, the same on every platform.
// The records themselves are per platform: COM objects on Windows
// (filter_win.hpp), systemd timers on Linux (task_source_linux.cpp).

#include <memory>
#include <parsers/filter/modern_filter.hpp>
#include <parsers/where/filter_handler_impl.hpp>
#include <string>

namespace tasksched_filter {

struct filter_obj {
  virtual ~filter_obj() = default;

  // The modern Task Scheduler API (Windows); always true on Linux.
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

  // Linux only: the activated service's Result and how long its last run took.
  virtual std::string get_result() = 0;
  virtual long long get_duration() = 0;
};

// task_status names to values, per platform. `object` may be null (a
// threshold evaluated with no task bound). False for a name the platform
// does not have.
bool status_from_name(filter_obj *object, const std::string &name, long long &value);

typedef parsers::where::filter_handler_impl<std::shared_ptr<filter_obj> > native_context;
struct filter_obj_handler : public native_context {
  static const parsers::where::value_type type_custom_state = parsers::where::type_custom_int_1;

  filter_obj_handler();
};
typedef modern_filter::modern_filters<tasksched_filter::filter_obj, tasksched_filter::filter_obj_handler> filter;
}  // namespace tasksched_filter
