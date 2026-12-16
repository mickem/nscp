// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "filter_win.hpp"

#include <error/error_com.hpp>

namespace tasksched_filter {
// The legacy ITask API has its own state values; without a record (a
// threshold evaluated with nothing bound) the modern ones apply.
bool status_from_name(filter_obj *object, const std::string &status, long long &istat) {
  if (object == nullptr || object->is_new()) {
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
      return false;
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
      return false;
  }
  return true;
}
}  // namespace tasksched_filter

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

old_filter_obj::old_filter_obj(ITask *task, std::string title)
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

new_filter_obj::new_filter_obj(IRegisteredTask *task, std::string folder)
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