# CheckTaskSched

*Available on Windows, Linux only.*

Check status of your scheduled jobs.

## Scheduled task facts

```ini
[/settings/task schedule/facts]
tasks.scheduled = true
```

If the module is loaded under a custom alias, use
`[/settings/<alias>/facts]` instead of `[/settings/task schedule/facts]`.

This opt-in inventory includes disabled and hidden local tasks in every folder.
The agent's account must have permission to enumerate every folder and read each
returned task (normally the LocalSystem service account). An access-denied error
fails collection and retains the last successful inventory; inaccessible folders
are not skipped. Each record has the full task path as its `id`, plus `name`,
`folder`, `enabled` and `hidden` (omitted on the legacy API). Actions, arguments,
accounts and run results are excluded. Collection starts on the first scheduled
facts round or a manual `facts refresh`. See [Host Facts](../../concepts/facts.md#tasksscheduled)
for limits and failure behavior. Turning the switch off on reload removes the set.

On Linux the inventory is the system manager's systemd timers, transient ones
included: `id` is the timer unit (`logrotate.timer`), `folder` is `system` and
`hidden` marks a transient timer. Reading them needs no privileges.


## Enable module

To enable this module and allow using the commands you need to add `CheckTaskSched = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
CheckTaskSched = enabled
```

## Queries

A quick reference for all available queries (check commands) in the CheckTaskSched module.

**List of commands:**

A list of all available queries (check commands)

| Command                             | Description                     |
|-------------------------------------|---------------------------------|
| [check_tasksched](#check_tasksched) | Check status of scheduled jobs. |

### check_tasksched

Check status of scheduled jobs.

Checks that scheduled jobs ran, and that they succeeded.

* **Windows:** the Scheduled Tasks. Uses the modern Task Scheduler 2.0 API
  (`IRegisteredTask`) by default, falling back to the legacy `ITask` API on
  downlevel systems or when `force-old=true`.
* **Linux:** the system manager's **systemd timers**, each paired with the
  service it activates. Cron jobs and per-user timers are not read.

#### Linux: what the keywords hold

A configuration written for one platform keeps working on the other where the
meaning is the same: the `exit_code != 0` warning and `enabled = 1` filter,
`task_status`, `last_run_age`, `next_run_time`.

The default warning on Linux is `exit_code != 0 or task_status = 'failed'`.
`exit_code` is the main process's exit status, and a service can fail without
one: an `ExecStartPre=` that failed, a start limit hit, a timeout. Those runs
read `exit_code` 0, and the failed state is what flags them. The default detail
line says which: `system/backup: failed (exit-code, exit_code 0)`.

| Keyword | On Linux |
|---------|----------|
| `title` | The timer unit without `.timer` (`logrotate`) |
| `uri` | The timer unit (`logrotate.timer`) |
| `folder` | Always `system` |
| `enabled` | 1 when the timer's unit file is enabled, static or transient |
| `task_status` | `running` (the service is running), `disabled` (the timer is stopped and will not fire, even if enabled), `failed` (the service's last run failed) or `ready` |
| `exit_code` | The service's exit status; a run killed by a signal reads as minus the signal (`-9`), so the default `exit_code < 0` critical catches it. 0 if it never ran |
| `most_recent_run_time`, `has_run`, `last_run_age` | When the timer last fired |
| `next_run_time` | The next elapse; a monotonic trigger (`OnBootSec=`, `OnUnitActiveSec=`) is placed on the wall clock. `none` for a stopped timer |
| `application`, `parameters`, `working_directory` | The service's `ExecStart` and `WorkingDirectory` |
| `comment` | The timer's `Description` |
| `hidden` | A transient timer (`systemd-run --on-*`). These come and go with their job and are only listed with `hidden=true` |
| `result` (Linux only) | The service's `Result`: `success`, `exit-code`, `signal`, `core-dump`, `timeout`, `oom-kill`, ... |
| `duration` (Linux only) | Seconds the last run took (so far, while it runs) |

`creator`, `priority`, `max_run_time` and `number_of_missed_runs` have no
systemd counterpart: an expression that uses one returns UNKNOWN with
"`<keyword>` is not available on Linux" rather than comparing against a made-up
0. `folder=` accepts only `system`; `computer=`, `user=`, `domain=`,
`password=` and `force-old=` are Windows options.

A host that is not running systemd has no timers, so the check returns its empty
state (`No tasks found`, WARNING by default). A systemctl that fails or times out
is an error (UNKNOWN), never an empty list.

#### Default performance data

`check_tasksched` emits `task_status` (state), `number_of_missed_runs`
(missedruns, Windows only), and `exit_code` (lasttaskresult) as perfdata by
default, one set per matched task. Suppress with `perf-config=extra()` / `perf-syntax=none`, or
narrow the matched set with `filter=`.

#### Hidden tasks

On Linux, `hidden` means a transient timer; the rest of this section is about
Windows.

Tasks marked *Hidden* (the `ITaskSettings` Hidden flag) are **excluded from
enumeration by default** — pass `hidden=true` to include them. The `hidden`
keyword then reports each task's flag, so `hidden=true "filter=hidden = 1"`
lists only the hidden tasks. Without `hidden=true` a hidden task is invisible to
the check regardless of any `hidden` reference in the filter.

**Jump to section:**

* [Sample Commands](#check_tasksched_samples)
* [Data sources and privileges](#check_tasksched_sources)
* [Command-line Arguments](#check_tasksched_options)
* [Filter keywords](#check_tasksched_filter_keys)


<a id="check_tasksched_samples"></a>
#### Sample Commands

Default check **via NRPE**::

```
check_nrpe --host 192.168.56.103 --command check_tasksched
/test: 1 != 0|'test'=1;0;0
```

**Alerting on stale tasks (last run older than a day):**

`last_run_age` is the seconds since the task last ran (`-1` if it has never run),
so you can alert on tasks that should be running regularly but have gone quiet.

```
check_tasksched "filter=title = 'Backup'" "crit=last_run_age > 86400" "detail-syntax=${title}: last ran ${most_recent_run_time}"
CRITICAL: \Backup: last ran 2026-07-04 02:00:00
```

**Alerting on missed runs and inspecting the next scheduled run:**

`number_of_missed_runs` and `next_run_time` come from the modern Task Scheduler
API. Both are also emitted as perfdata by default (alongside `task_status` state
and the `exit_code` last-run result).

```
check_tasksched "filter=folder = '\\'" "warn=number_of_missed_runs > 0" "detail-syntax=${title}: ${number_of_missed_runs} missed, next ${next_run_time}"
WARNING: \DailyReport: 2 missed, next 2026-07-07 06:00:00
'DailyReport task_status'=3;;; 'DailyReport number_of_missed_runs'=2;0;; ...
```

Equivalent semantics also work against `most_recent_run_time` directly — the
where-parser understands relative-time thresholds, so
`crit=most_recent_run_time < -1d` means "last run older than a day".

**Reporting the task path (`uri`) and listing hidden tasks:**

`uri` is the task's full path — the same identifier the Task Scheduler UI and
`schtasks` use. Hidden tasks are skipped unless `hidden=true` is passed; the
`hidden` keyword then reports the flag.

```
check_tasksched hidden=true "filter=hidden = 1" "top-syntax=${count} hidden tasks" "detail-syntax=${uri}"
OK: 7 hidden tasks
```

```
check_tasksched "filter=title = 'ScheduledDefrag'" "detail-syntax=${uri} hidden=${hidden}"
OK: \Microsoft\Windows\Defrag\ScheduledDefrag hidden=0
```

#### Linux: systemd timers

Captured on Ubuntu 24.04 (systemd 255). The default check, over every enabled
timer:

```
check_tasksched
OK: All tasks are ok|'apport-autoreport_exit_code'=0;0;0 'apport-autoreport_task_status'=1;5 'apt-daily-upgrade_exit_code'=0;0;0 'apt-daily-upgrade_task_status'=3;5 ...
```

When a job last ran, how it ended and when it runs next:

```
check_tasksched "filter=title = 'logrotate'" show-all "detail-syntax=${title}: ran ${most_recent_run_time} (${result}, ${duration}s), next ${next_run_time}"
OK: logrotate: ran 2026-12-05 23:00:12 (success, 0s), next 2026-12-06 23:00:00|'logrotate_exit_code'=0;0;0 'logrotate_task_status'=3;5
```

Timers that are enabled but stopped, so they will not fire:

```
check_tasksched "filter=enabled = 1" "warning=task_status = 'disabled'" critical=none "detail-syntax=${title} (${task_status})"
WARNING: apport-autoreport (disabled), fstrim (disabled), snapd.snap-repair (disabled), ua-timer (disabled)|...
```

What a timer runs:

```
check_tasksched "filter=title = 'apt-daily'" show-all "detail-syntax=${uri}: ${application} ${parameters}"
OK: apt-daily.timer: /usr/lib/apt/apt.systemd.daily update|'apt-daily_exit_code'=0;0;0 'apt-daily_task_status'=3;5
```

The installed timers that are not enabled (excluded by the default filter):

```
check_tasksched "filter=enabled = 0" warning=none critical=none "top-syntax=${list}" "detail-syntax=${title}"
systemd-sysupdate-reboot, systemd-sysupdate|'systemd-sysupdate-reboot_task_status'=1 'systemd-sysupdate_task_status'=1
```



<a id="check_tasksched_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                 | Provides                                                                                     | Privilege        | Requires                                                                                            | Notes  |
|----------|----------------------------------------------------------------------------------------|----------------------------------------------------------------------------------------------|------------------|-----------------------------------------------------------------------------------------------------|--------|
| Windows  | Task Scheduler 2.0 COM API (`ITaskService::Connect`, `ITaskFolder::GetTasks`)          | tasks of `folder=` with their status, last/next run time and exit code                       | conditional      | Task Scheduler (`Schedule`) service<br>RPC reachability of the remote host when `computer=` is used | note 1 |
| Windows  | Legacy Task Scheduler 1.0 COM API (`ITaskScheduler`)                                   | tasks, when `force-old=true` or the 2.0 API class is not registered                          | *not determined* |                                                                                                     |        |
| Linux    | `systemctl list-units --type=timer --all` and `systemctl list-unit-files --type=timer` | the system manager's timers, loaded or only installed                                        | none             | systemd as the init system (`/run/systemd/system`)<br>systemctl                                     | note 2 |
| Linux    | `systemctl show` on the timers and the services they activate                          | last and next run, enabled state, the service's ExecStart, exit status, Result and run times | none             |                                                                                                     | note 3 |

1. Only tasks and folders the agent's account may read are returned; LocalSystem sees them all. `computer=` connects to a remote Task Scheduler. *Without it:* "Failed to connect to task service on &lt;computer&gt;: &lt;error&gt;" or "Failed to get root folder &lt;folder&gt;: &lt;error&gt;"
2. *Without it:* no systemd means no timers (the empty state); a systemctl that fails or times out is an error
3. The properties are readable by any account over the system manager's bus. User timers (`systemctl --user`) are not read.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_tasksched_options"></a>
#### Command-line Arguments

=== "Windows"

    <a id="check_tasksched_computer"></a>
    <a id="check_tasksched_user"></a>
    <a id="check_tasksched_domain"></a>
    <a id="check_tasksched_password"></a>
    <a id="check_tasksched_folder"></a>
    <a id="check_tasksched_recursive"></a>









    | Option                                  | Default Value | Description                                                                                                                            |
    |-----------------------------------------|---------------|----------------------------------------------------------------------------------------------------------------------------------------|
    | [force-old](#check_tasksched_force-old) | false         | Use the legacy ITask API (Windows XP and 2003).                                                                                        |
    | computer                                |               | The name of the computer that you want to connect to.                                                                                  |
    | user                                    |               | The user name that is used during the connection to the computer.                                                                      |
    | domain                                  |               | The domain of the user specified in the user parameter.                                                                                |
    | password                                |               | The password that is used to connect to the computer. If the user name and password are not specified, then the current token is used. |
    | folder                                  |               | The folder in which the tasks to check reside.                                                                                         |
    | recursive                               | N/A           | Recurse sub folder (defaults to true).                                                                                                 |
    | [hidden](#check_tasksched_hidden)       | true          | Look for hidden tasks.                                                                                                                 |



    <h5 id="check_tasksched_force-old">force-old:</h5>

    Use the legacy ITask API (Windows XP and 2003).

    *Default Value:* `false`

    <h5 id="check_tasksched_hidden">hidden:</h5>

    Look for hidden tasks.

    *Default Value:* `true`


    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                          | Default Value                         |
    |-----------------------------------------------------------------------------------------------------------------|---------------------------------------|
    | <a id="check_tasksched_filter"></a>[filter](../common-options.md#filter)                                        | enabled = 1                           |
    | <a id="check_tasksched_warning"></a>[warning](../common-options.md#warning)                                     | exit_code != 0                        |
    | <a id="check_tasksched_warn"></a>[warn](../common-options.md#warn)                                              |                                       |
    | <a id="check_tasksched_critical"></a>[critical](../common-options.md#critical)                                  | exit_code < 0                         |
    | <a id="check_tasksched_crit"></a>[crit](../common-options.md#crit)                                              |                                       |
    | <a id="check_tasksched_ok"></a>[ok](../common-options.md#ok)                                                    |                                       |
    | <a id="check_tasksched_debug"></a>[debug](../common-options.md#debug)                                           | false                                 |
    | <a id="check_tasksched_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                 |
    | <a id="check_tasksched_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | warning                               |
    | <a id="check_tasksched_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                       |
    | <a id="check_tasksched_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                 |
    | <a id="check_tasksched_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                     |
    | <a id="check_tasksched_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}            |
    | <a id="check_tasksched_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All tasks are ok           |
    | <a id="check_tasksched_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No tasks found             |
    | <a id="check_tasksched_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${folder}/${title}: ${exit_code} != 0 |
    | <a id="check_tasksched_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${title}                              |
    | <a id="check_tasksched_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                 |
    | <a id="check_tasksched_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                       |
    | <a id="check_tasksched_c"></a>[c](../common-options.md#c)                                                       |                                       |
    | <a id="check_tasksched_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                       |
    | <a id="check_tasksched_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                    |
    | <a id="check_tasksched_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                       |
    | <a id="check_tasksched_w"></a>[w](../common-options.md#w)                                                       |                                       |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"

    <a id="check_tasksched_folder"></a>
    <a id="check_tasksched_recursive"></a>




    | Option                            | Default Value | Description                                                                              |
    |-----------------------------------|---------------|------------------------------------------------------------------------------------------|
    | folder                            |               | Which timers to read. Only 'system' (the system manager's timers, the default) on Linux. |
    | recursive                         | N/A           | Accepted for portability; timers have no subfolders on Linux.                            |
    | [hidden](#check_tasksched_hidden) | true          | Include transient timers (systemd-run --on-*), which come and go with their job.         |



    <h5 id="check_tasksched_hidden">hidden:</h5>

    Include transient timers (systemd-run --on-*), which come and go with their job.

    *Default Value:* `true`


    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                          | Default Value                                                          |
    |-----------------------------------------------------------------------------------------------------------------|------------------------------------------------------------------------|
    | <a id="check_tasksched_filter"></a>[filter](../common-options.md#filter)                                        | enabled = 1                                                            |
    | <a id="check_tasksched_warning"></a>[warning](../common-options.md#warning)                                     | exit_code != 0 or task_status = 'failed'                               |
    | <a id="check_tasksched_warn"></a>[warn](../common-options.md#warn)                                              |                                                                        |
    | <a id="check_tasksched_critical"></a>[critical](../common-options.md#critical)                                  | exit_code < 0                                                          |
    | <a id="check_tasksched_crit"></a>[crit](../common-options.md#crit)                                              |                                                                        |
    | <a id="check_tasksched_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                        |
    | <a id="check_tasksched_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                  |
    | <a id="check_tasksched_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                  |
    | <a id="check_tasksched_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | warning                                                                |
    | <a id="check_tasksched_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                        |
    | <a id="check_tasksched_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                  |
    | <a id="check_tasksched_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                      |
    | <a id="check_tasksched_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                                             |
    | <a id="check_tasksched_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All tasks are ok                                            |
    | <a id="check_tasksched_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No tasks found                                              |
    | <a id="check_tasksched_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${folder}/${title}: ${task_status} (${result}, exit_code ${exit_code}) |
    | <a id="check_tasksched_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${title}                                                               |
    | <a id="check_tasksched_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                  |
    | <a id="check_tasksched_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                        |
    | <a id="check_tasksched_c"></a>[c](../common-options.md#c)                                                       |                                                                        |
    | <a id="check_tasksched_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                        |
    | <a id="check_tasksched_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                     |
    | <a id="check_tasksched_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                        |
    | <a id="check_tasksched_w"></a>[w](../common-options.md#w)                                                       |                                                                        |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_tasksched_filter_keys"></a>
#### Filter keywords

| Option                | Description                                                                                                                                                                                                                                                                                                                                    |
|-----------------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| application           | The program the task runs. Windows: legacy ITask API only. Linux: the ExecStart path of the timer's service.                                                                                                                                                                                                                                   |
| comment               | The task's description. Linux: the timer's Description.                                                                                                                                                                                                                                                                                        |
| creator               | The task's author. Windows only.                                                                                                                                                                                                                                                                                                               |
| duration              | Linux only: seconds the last run of the timer's service took (still running: so far; -1 if it never ran); takes durations, e.g. duration > 1h.                                                                                                                                                                                                 |
| enabled               | 1 if the task is enabled. Linux: the timer's unit file is enabled, static or transient (it is installed to run; whether it is running now is task_status).                                                                                                                                                                                     |
| exit_code             | The last run's result. Windows: the LastTaskResult (267011 if it has never run, 267009 while running). Linux: the exit status of the timer's service, minus the signal when a signal killed it (-9), 0 if it never ran.                                                                                                                        |
| folder                | The task folder (e.g. \Microsoft\Windows\Defrag). Linux: always 'system' (the system manager's timers).                                                                                                                                                                                                                                        |
| has_run               | True if the task has ever executed. Linux: the timer has fired.                                                                                                                                                                                                                                                                                |
| hidden                | True if the task is marked hidden (ITaskSettings Hidden flag; always false on the legacy ITask API). Linux: a transient timer (systemd-run). Hidden tasks are only listed with hidden=true.                                                                                                                                                    |
| last_run_age          | Seconds since the task last ran (-1 if it has never run); takes durations, e.g. last_run_age > 1d to alert on stale tasks.                                                                                                                                                                                                                     |
| max_run_time          | The longest the task may run before Task Scheduler stops it, in seconds (0 when there is no limit); takes durations, e.g. max_run_time > 1d. Windows only.                                                                                                                                                                                     |
| most_recent_run_time  | The most recent time the task began running. Comparable to relative times, e.g. most_recent_run_time < -1d. Linux: when the timer last fired.                                                                                                                                                                                                  |
| next_run_time         | The next time the task is scheduled to run. Rendered as 'none' (value 0) when the task has no upcoming run (disabled, on-demand, or no more triggers). Linux: the timer's next elapse, monotonic triggers placed on the wall clock.                                                                                                            |
| number_of_missed_runs | Number of times the task was scheduled to run but did not (0 on the legacy ITask API). Windows only: systemd keeps no count.                                                                                                                                                                                                                   |
| parameters            | The program's arguments. Windows: legacy ITask API only. Linux: the ExecStart arguments of the timer's service.                                                                                                                                                                                                                                |
| priority              | The task's priority. Windows only.                                                                                                                                                                                                                                                                                                             |
| result                | Linux only: the Result of the timer's service: success, exit-code, signal, core-dump, timeout, oom-kill, ... (empty if it has no service).                                                                                                                                                                                                     |
| task_status           | The task state. Windows: ready, running, disabled, queued or unknown (the legacy ITask API instead uses ready, running, disabled, not_scheduled, has_not_run, no_more_runs or no_valid_triggers). Linux: running (the service is running), disabled (the timer is stopped and will not fire), failed (the service's last run failed) or ready. |
| title                 | The task name. Linux: the timer unit without .timer (logrotate for logrotate.timer).                                                                                                                                                                                                                                                           |
| uri                   | The task's full path / URI (e.g. \Microsoft\Windows\Defrag\ScheduledDefrag; empty on the legacy ITask API). Linux: the timer unit (logrotate.timer).                                                                                                                                                                                           |
| working_directory     | The working directory of the task. Windows: legacy ITask API only. Linux: the service's WorkingDirectory.                                                                                                                                                                                                                                      |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

## Configuration

| Path / Section                                                  | Description |
|-----------------------------------------------------------------|-------------|
| [/settings/task schedule/facts](#/settings/task schedule/facts) |             |


### /settings/task schedule/facts <a id="/settings/task schedule/facts"></a>



| Key                                      | Default Value | Description          |
|------------------------------------------|---------------|----------------------|
| [tasks.scheduled](#scheduled-task-facts) | false         | SCHEDULED TASK FACTS |


```ini
# 
[/settings/task schedule/facts]
tasks.scheduled=false
```

#### SCHEDULED TASK FACTS <a id="/settings/task schedule/facts/tasks.scheduled"></a>

Collect tasks.scheduled: every local task, including disabled and hidden tasks in subfolders. Records contain the full path (the check's uri), name, folder, enabled and hidden flags. No actions, arguments, accounts or run results. Collected every facts round except startup; failures retain the previous inventory. Limited to 2500 records with a truncation error.


| Key            | Description                                                     |
|----------------|-----------------------------------------------------------------|
| Path:          | [/settings/task schedule/facts](#/settings/task schedule/facts) |
| Key:           | tasks.scheduled                                                 |
| Default value: | `false`                                                         |


**Sample:**

```
[/settings/task schedule/facts]
# SCHEDULED TASK FACTS
tasks.scheduled=false
```
