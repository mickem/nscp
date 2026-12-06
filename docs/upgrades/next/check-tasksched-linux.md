---
icon: "⏰ 🔒"
modules: [CheckTaskSched]
action: none
---
**`check_tasksched` runs on Linux, over systemd timers.** CheckTaskSched now
builds on Linux, where `check_tasksched` reports the system manager's timers:
did the job run, did it succeed, when does it run next. The `exit_code != 0`
warning and `enabled = 1` filter carry over, so a Windows configuration keeps
its meaning; a run killed by a signal reads as a negative exit code and is
critical. The default warning on Linux also catches a failed service whose
main process never ran or exited 0 (`or task_status = 'failed'`). Two keywords are new and Linux only: `result` (the
service's `Result`) and `duration` (how long the last run took). Transient
timers (`systemd-run`) are listed with `hidden=true`. The `tasks.scheduled`
facts inventory covers the timers too. Nothing to do on Windows; on Linux, load
the module (`CheckTaskSched = enabled`). The check exposes the timers' service
command lines - see the
[security notice](../security/notices.md#check_tasksched-on-linux-reports-the-command-lines-of-timer-services).

The module's reference page moved with it, from `reference/windows/CheckTaskSched/` to
`reference/check/CheckTaskSched/`: update bookmarks to the old address.
