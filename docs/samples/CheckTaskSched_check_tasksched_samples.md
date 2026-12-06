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
