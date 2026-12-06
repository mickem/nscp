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
