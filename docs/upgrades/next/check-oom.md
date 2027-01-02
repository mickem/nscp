---
icon: "🧪"
modules: [CheckSystemUnix]
action: none
---
**New check: `check_oom` tells when Linux has killed a process for lack of
memory (experimental).** Nothing to do: this is a new command in `CheckSystem`
on Linux. It warns when the kernel's OOM killer has killed anything within the
last hour, a container or service that hit its own memory limit included.

```
check_oom window=15m "crit=victims like 'postgres'"
```

It needs no privilege to count the kills. Naming the processes takes access to
the kernel log, which many distributions reserve for administrators; the
service can be given `CAP_SYSLOG` for that. On macOS the check is always
`UNKNOWN`. The count since boot is also a new metric,
`system.pressure.oom_kills`. See
[check_oom](../reference/check/CheckSystem.md#check_oom).
