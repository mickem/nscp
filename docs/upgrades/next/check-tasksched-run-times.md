---
icon: "⏱️"
modules: [CheckTaskSched]
action: conditional
---
**`check_tasksched`: run times across daylight saving, `max_run_time` in
seconds, no next run for disabled tasks, `password` is sent.** Three keywords
now report what the task actually holds:

| Keyword | Before | Now |
|---------|--------|-----|
| `next_run_time`, `most_recent_run_time` | Converted to UTC with today's offset, so a time on the other side of a daylight-saving change was an hour off | Converted with the offset in force on that date |
| `max_run_time` | Always `0` (milliseconds on the legacy `force-old` API) | The task's execution time limit in seconds, `0` for no limit; takes durations (`max_run_time > 1d`) |
| `next_run_time` of a disabled task | The time its trigger would next fire | `none` (value 0) |

Check any `warning`/`critical` expression that compares `max_run_time`: it
used to match against 0 for every task.

The `password` option was never passed to the Task Scheduler service: a check
against a remote `computer` with `user` and `password` connected without the
password. It is now sent; a check that only worked because the password was
dropped (the current token was accepted instead) may now be refused if the
password is wrong.
