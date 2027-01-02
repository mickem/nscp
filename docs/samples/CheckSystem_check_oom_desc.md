#### About `check_oom`

When Linux runs out of memory the kernel picks a process and kills it: the OOM
killer. The same happens to a container or service that reaches its own memory
limit. The process is gone without a word in its own log, and if systemd
restarts it nobody may notice. `check_oom` warns when it has happened within the
last hour, or the time given with `window`.

`recent` is the number of processes killed within the window and `since_boot`
the number since the machine started. The default is a warning on `recent > 0`.
A threshold on `since_boot` stays exceeded until the next reboot.

Set `window` to at least the time between two checks, or a kill between them can
be missed. It can be at most 24 hours.

##### How it knows when, and which

The kernel counts its kills for anyone to read, but not when they happened. The
agent therefore notes when the count goes up: on every metrics round (every ten
seconds by default), and when the check runs.

Kills from before the agent started have no such time. Until the agent has run
for the whole window they are counted in `undated` and mentioned in the message,
but do not alert by themselves. Use `warning=recent > 0 or undated > 0` to be
told about them too. After a reboot inside the window there is no doubt: every
kill is recent.

The kernel log has the exact time and the name of each process, and the check
uses it where the agent may read it. Many distributions reserve it for
administrators (`kernel.dmesg_restrict = 1`), so the packaged service, which
runs as `nsclient`, then counts the kills but cannot name them. To allow it, give
the service the one capability that is needed with `systemctl edit nsclient`:

```ini
[Service]
AmbientCapabilities=CAP_SYSLOG
```

This lets the agent, and every script it runs, read the whole kernel log. With
it `victims` names the processes, newest first and at most ten, and a threshold
can use it: `critical=victims like 'postgres'`.

##### Requirements

Linux 4.13 or later. In a container the count is normally the host's. macOS
keeps no such count and the check is always `UNKNOWN` there.

The count since boot is also published as the metric
`system.pressure.oom_kills`.
