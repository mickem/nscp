// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "filter.hpp"

#include <check/duration_keyword.hpp>
#include <error/error_com.hpp>
#include <parsers/where/node.hpp>

using namespace parsers::where;

node_type fun_convert_status(std::shared_ptr<tasksched_filter::filter_obj> object, evaluation_context context, node_type subject) {
  std::string status = subject->get_string_value(context);
  long long istat = 0;
  if (object->is_new()) {
    if (status == "queued")
      istat = TASK_STATE_QUEUED;
    else if (status == "unknown")
      istat = TASK_STATE_UNKNOWN;
    else if (status == "ready")
      istat = TASK_STATE_READY;
    else if (status == "running")
      istat = TASK_STATE_RUNNING;
    else if (status == "disabled")
      istat = TASK_STATE_DISABLED;
    else
      context->error("Failed to convert: " + status);
  } else {
    if (status == "ready")
      istat = SCHED_S_TASK_READY;
    else if (status == "running")
      istat = SCHED_S_TASK_RUNNING;
    else if (status == "not_scheduled")
      istat = SCHED_S_TASK_NOT_SCHEDULED;
    else if (status == "has_not_run")
      istat = SCHED_S_TASK_HAS_NOT_RUN;
    else if (status == "disabled")
      istat = SCHED_S_TASK_DISABLED;
    else if (status == "no_more_runs")
      istat = SCHED_S_TASK_NO_MORE_RUNS;
    else if (status == "no_valid_triggers")
      istat = SCHED_S_TASK_NO_VALID_TRIGGERS;
    else
      context->error("Failed to convert: " + status);
  }
  return factory::create_int(istat);
}

tasksched_filter::filter_obj_handler::filter_obj_handler() {
  registry_.add_string_var("folder", &filter_obj::get_folder, "The task folder")
      .add_string_var("title", &filter_obj::get_title, "The task title")
      .add_string_var("application", &filter_obj::get_application_name, "Retrieves the name of the application that the task is associated with.")
      .add_string_var("comment", &filter_obj::get_comment, "Retrieves the comment or description for the work item.")
      .add_string_var("creator", &filter_obj::get_creator, "Retrieves the creator of the work item.")
      .add_string_var("parameters", &filter_obj::get_parameters, "Retrieves the command-line parameters of a task.")
      .add_string_var("working_directory", &filter_obj::get_working_directory, "Retrieves the working directory of the task.")
      .add_string_var("uri", &filter_obj::get_uri,
                      "The task's full path / URI (e.g. \\Microsoft\\Windows\\Defrag\\ScheduledDefrag). Empty on the legacy ITask API.");

  registry_.add_int_var("exit_code", &filter_obj::get_exit_code, "The task's last run result (last exit code).")
      .add_int_var("enabled", &filter_obj::is_enabled, "TODO.")
      .add_int_var("max_run_time", parsers::where::type_custom_int_2, &filter_obj::get_max_run_time,
                   "The longest the task may run before Task Scheduler stops it, in seconds (0 when there is no limit); takes durations, e.g. "
                   "max_run_time > 1d.")
      .add_int_var("priority", &filter_obj::get_priority, "Retrieves the priority for the task.")
      .add_int_var("task_status", type_custom_state, &filter_obj::get_status,
                   "The task state: ready, running, disabled, queued or unknown (the legacy ITask API instead uses ready, running, disabled, not_scheduled, "
                   "has_not_run, no_more_runs or no_valid_triggers).")
      .add_int_var("most_recent_run_time", type_date, &filter_obj::get_most_recent_run_time,
                   "The most recent time the task began running. Comparable to relative times, e.g. most_recent_run_time < -1d.")
      .add_int_var("has_run", type_bool, &filter_obj::get_has_run, "True if the task has ever executed.")
      .add_int_var("next_run_time", type_date, &filter_obj::get_next_run_time,
                   "The next time the task is scheduled to run. Rendered as 'none' (value 0) when the task has no upcoming run (disabled, on-demand, or no "
                   "more triggers).")
      .add_int_var("number_of_missed_runs", &filter_obj::get_number_of_missed_runs,
                   "Number of times the task was scheduled to run but did not (0 on the legacy ITask API).")
      .add_int_var("last_run_age", parsers::where::type_custom_int_2, &filter_obj::get_last_run_age,
                   "Seconds since the task last ran (-1 if it has never run); takes durations, e.g. last_run_age > 1d to alert on stale tasks.")
      .add_int_var("hidden", type_bool, &filter_obj::get_hidden,
                   "True if the task is marked hidden (ITaskSettings Hidden flag). Always false on the legacy ITask API.");

  registry_.add_human_string("task_status", &filter_obj::get_status_s, "")
      .add_human_string("most_recent_run_time", &filter_obj::get_most_recent_run_time_s, "")
      .add_human_string("next_run_time", &filter_obj::get_next_run_time_s, "");

  registry_.add_converter(type_custom_state, &fun_convert_status);
  // last_run_age is seconds: `last_run_age > 1d` reads as written (as a plain
  // int the unit was refused and the threshold compared against 0).
  registry_.add_converter(parsers::where::type_custom_int_2, &duration_keyword::parse_duration<std::shared_ptr<filter_obj> >);
}

namespace tasksched_filter {
CComPtr<IRegistrationInfo> new_filter_obj::get_reginfo() {
  if (reginfo) return reginfo;
  const HRESULT hr = get_def()->get_RegistrationInfo(&reginfo);
  if (!SUCCEEDED(hr)) throw nsclient::nsclient_exception("Failed to get IRegistrationInfo: " + error::com::get(hr));
  return reginfo;
}

CComPtr<ITaskDefinition> new_filter_obj::get_def() {
  if (def) return def;
  const HRESULT hr = task->get_Definition(&def);
  if (!SUCCEEDED(hr)) throw nsclient::nsclient_exception("Failed to get ITaskDefinition: " + error::com::get(hr));
  return def;
}

CComPtr<ITaskSettings> new_filter_obj::get_settings() {
  if (settings) return settings;
  const HRESULT hr = get_def()->get_Settings(&settings);
  if (!SUCCEEDED(hr)) throw nsclient::nsclient_exception("Failed to get ITaskSettings: " + error::com::get(hr));
  return settings;
}

old_filter_obj::old_filter_obj(ITask* task, std::string title)
    : task(task),
      title(title),
      account_name(&ITask::GetAccountInformation),
      application_name(&ITask::GetApplicationName),
      comment(&ITask::GetComment),
      creator(&ITask::GetCreator),
      parameters(&ITask::GetParameters),
      working_directory(&ITask::GetWorkingDirectory),
      exit_code(&ITask::GetExitCode),
      flags(&ITask::GetFlags),
      max_run_time(&ITask::GetMaxRunTime),
      priority(&ITask::GetPriority),
      status(&ITask::GetStatus),
      most_recent_run_time(&ITask::GetMostRecentRunTime),
      next_run_time(&ITask::GetNextRunTime) {}

new_filter_obj::new_filter_obj(IRegisteredTask* task, std::string folder)
    : task(task),
      folder(folder),
      title(&IRegisteredTask::get_Name),
      exit_code(&IRegisteredTask::get_LastTaskResult),
      status(&IRegisteredTask::get_State),
      enabled(&IRegisteredTask::get_Enabled),
      most_recent_run_time(&IRegisteredTask::get_LastRunTime),
      next_run_time(&IRegisteredTask::get_NextRunTime),
      number_of_missed_runs(&IRegisteredTask::get_NumberOfMissedRuns),
      comment(&IRegistrationInfo::get_Description),
      creator(&IRegistrationInfo::get_Author),
      priority(&ITaskSettings::get_Priority),
      max_run_time(&ITaskSettings::get_ExecutionTimeLimit),
      uri(&IRegisteredTask::get_Path),
      hidden(&ITaskSettings::get_Hidden) {}
}  // namespace tasksched_filter