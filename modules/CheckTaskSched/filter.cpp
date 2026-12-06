// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "filter.hpp"

#include <check/duration_keyword.hpp>
#include <parsers/where/node.hpp>

using namespace parsers::where;

node_type fun_convert_status(std::shared_ptr<tasksched_filter::filter_obj> object, evaluation_context context, node_type subject) {
  const std::string status = subject->get_string_value(context);
  long long value = 0;
  if (!tasksched_filter::status_from_name(object.get(), status, value)) context->error("Failed to convert: " + status);
  return factory::create_int(value);
}

tasksched_filter::filter_obj_handler::filter_obj_handler() {
  // One registry for both platforms, so each text says what the keyword
  // holds on Windows (Task Scheduler) and on Linux (systemd timers).
  registry_
      .add_string_var("folder", &filter_obj::get_folder,
                      "The task folder (e.g. \\Microsoft\\Windows\\Defrag). Linux: always 'system' (the system manager's timers).")
      .add_string_var("title", &filter_obj::get_title, "The task name. Linux: the timer unit without .timer (logrotate for logrotate.timer).")
      .add_string_var("application", &filter_obj::get_application_name,
                      "The program the task runs. Windows: legacy ITask API only. Linux: the ExecStart path of the timer's service.")
      .add_string_var("comment", &filter_obj::get_comment, "The task's description. Linux: the timer's Description.")
      .add_string_var("creator", &filter_obj::get_creator, "The task's author. Windows only.")
      .add_string_var("parameters", &filter_obj::get_parameters,
                      "The program's arguments. Windows: legacy ITask API only. Linux: the ExecStart arguments of the timer's service.")
      .add_string_var("working_directory", &filter_obj::get_working_directory,
                      "The working directory of the task. Windows: legacy ITask API only. Linux: the service's WorkingDirectory.")
      .add_string_var("result", &filter_obj::get_result,
                      "Linux only: the Result of the timer's service: success, exit-code, signal, core-dump, timeout, oom-kill, ... (empty if it has "
                      "no service).")
      .add_string_var("uri", &filter_obj::get_uri,
                      "The task's full path / URI (e.g. \\Microsoft\\Windows\\Defrag\\ScheduledDefrag; empty on the legacy ITask API). Linux: the "
                      "timer unit (logrotate.timer).");

  registry_
      .add_int_var("exit_code", &filter_obj::get_exit_code,
                   "The last run's result. Windows: the LastTaskResult (267011 if it has never run, 267009 while running). Linux: the exit status of "
                   "the timer's service, minus the signal when a signal killed it (-9), 0 if it never ran.")
      .add_int_var("enabled", &filter_obj::is_enabled,
                   "1 if the task is enabled. Linux: the timer's unit file is enabled, static or transient (it is installed to run; whether it is "
                   "running now is task_status).")
      .add_int_var("max_run_time", parsers::where::type_custom_int_2, &filter_obj::get_max_run_time,
                   "The longest the task may run before Task Scheduler stops it, in seconds (0 when there is no limit); takes durations, e.g. "
                   "max_run_time > 1d. Windows only.")
      .add_int_var("priority", &filter_obj::get_priority, "The task's priority. Windows only.")
      .add_int_var("task_status", type_custom_state, &filter_obj::get_status,
                   "The task state. Windows: ready, running, disabled, queued or unknown (the legacy ITask API instead uses ready, running, disabled, "
                   "not_scheduled, has_not_run, no_more_runs or no_valid_triggers). Linux: running (the service is running), disabled (the timer is "
                   "stopped and will not fire), failed (the service's last run failed) or ready.")
      .add_int_var("most_recent_run_time", type_date, &filter_obj::get_most_recent_run_time,
                   "The most recent time the task began running. Comparable to relative times, e.g. most_recent_run_time < -1d. Linux: when the "
                   "timer last fired.")
      .add_int_var("has_run", type_bool, &filter_obj::get_has_run, "True if the task has ever executed. Linux: the timer has fired.")
      .add_int_var("next_run_time", type_date, &filter_obj::get_next_run_time,
                   "The next time the task is scheduled to run. Rendered as 'none' (value 0) when the task has no upcoming run (disabled, on-demand, or no "
                   "more triggers). Linux: the timer's next elapse, monotonic triggers placed on the wall clock.")
      .add_int_var("number_of_missed_runs", &filter_obj::get_number_of_missed_runs,
                   "Number of times the task was scheduled to run but did not (0 on the legacy ITask API). Windows only: systemd keeps no count.")
      .add_int_var("last_run_age", parsers::where::type_custom_int_2, &filter_obj::get_last_run_age,
                   "Seconds since the task last ran (-1 if it has never run); takes durations, e.g. last_run_age > 1d to alert on stale tasks.")
      .add_int_var("duration", parsers::where::type_custom_int_2, &filter_obj::get_duration,
                   "Linux only: seconds the last run of the timer's service took (still running: so far; -1 if it never ran); takes durations, e.g. "
                   "duration > 1h.")
      .add_int_var("hidden", type_bool, &filter_obj::get_hidden,
                   "True if the task is marked hidden (ITaskSettings Hidden flag; always false on the legacy ITask API). Linux: a transient timer "
                   "(systemd-run). Hidden tasks are only listed with hidden=true.");

  registry_.add_human_string("task_status", &filter_obj::get_status_s, "")
      .add_human_string("most_recent_run_time", &filter_obj::get_most_recent_run_time_s, "")
      .add_human_string("next_run_time", &filter_obj::get_next_run_time_s, "");

  registry_.add_converter(type_custom_state, &fun_convert_status);
  // last_run_age is seconds: `last_run_age > 1d` reads as written (as a plain
  // int the unit was refused and the threshold compared against 0).
  registry_.add_converter(parsers::where::type_custom_int_2, &duration_keyword::parse_duration<std::shared_ptr<filter_obj> >);
}
