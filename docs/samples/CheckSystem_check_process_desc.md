#### Cross-agent portability keywords

`check_process` keeps a shared keyword vocabulary across the Windows and Linux
agents: `rss` is a straight alias for `working_set` (same bytes and human
value), and `state` accepts `running` as a synonym for `started` (the rendered
value stays `started`), so the same expressions work on both platforms.

#### Share of the machine (`memory_pct`, `cpu_pct`)

`memory_pct` is a process's resident memory as a percentage of the installed
memory, and `cpu_pct` its CPU use over the last second as a percentage of
every core. Both have two decimals, so a small process on a large machine does
not read as 0, and both can be used in thresholds:

```
check_process process=* delta=true "warn=memory_pct > 10 or cpu_pct > 50" "detail-syntax=%(exe) mem=%(memory_pct)% cpu=%(cpu_pct)%"
```

`cpu_pct` is only measured with `delta=true` and is `unknown` without it. On
Linux and macOS the check then waits a second to measure; a process that
started within that second is listed too, with the CPU time it has used since.
On Windows the value comes from the collector (see below), and is `unknown`
for a process that the collector has not sampled yet, for a second or two after
the process or the agent started.

#### `command_line` may carry secrets

The `command_line` keyword returns each process's full command line, read with
the agent's privileges (`SYSTEM` or `root`). Command lines routinely carry
passwords, API tokens and connection strings, and none of it is redacted. The
default syntax does not render it, but a caller who may pass arguments can ask
for it with `detail-syntax=${command_line}`, and `fetch-only` (the check_mk
`<<<ps>>>` feed) lists every process's command line and owner unconditionally. Use them
in your own aliases rather than exposing them to callers; see
[Data disclosure](../../setup/securing.md#data-disclosure-restricting-what-a-check-may-read).

#### Process owner (`username` / `uid`)

##### Windows

**`resolve-owner`** (default `false`) turns on owner resolution: it reads each
matching process's token to populate `username`/`uid`. It is opt-in because
`LookupAccountSid` can block for seconds on domain / Azure-AD accounts. Scope the
check to specific processes when using it on a busy host.

Each account is looked up once and its name is then remembered until the agent
restarts, for every check that asks for it. An account that could not be
resolved, because a domain controller did not answer or the account has been
deleted, leaves `username` empty and is looked up again when it is asked for
after five minutes.

```
check_process process=sqlservr.exe resolve-owner=true "crit=username not like 'NT SERVICE'" "detail-syntax=%(exe) owner=%(username)"
check_process process=nginx.exe "warn=state != 'running'" "crit=rss > 2G"
```

##### Linux

`uid` is **always** populated — it is read out of a file the check already
opens, so it costs nothing — and it is numeric, so it can be thresholded
directly:

```
check_process process=* "crit=uid = 0 and working_set > 1G" "detail-syntax=%(exe) uid=%(uid) ws=%(working_set)"
```

```
check_process process=* "filter=uid >= 1000" "warn=count > 200" "top-syntax=%(status): %(count) user processes"
```

**`resolve-owner`** (default `false`) additionally turns each uid into a user
name. It is opt-in because the lookup goes through NSS, which can block for
seconds when it is backed by a remote directory (LDAP/SSSD) — the same reason
the Windows check gates owner resolution. Names are cached per uid for the
lifetime of the agent, so the cost is one lookup per *distinct* owner, not per
process.

```
check_process process=postgres resolve-owner=true "crit=username != 'postgres'" "detail-syntax=%(exe) owner=%(username)"
```

##### macOS

The process list comes from the kernel's process table (`sysctl KERN_PROC`,
what `ps` reads) and the executable path from libproc. `pid`, `ppid`, `uid`,
`username`, `creation`, `elapsed`, `filename` and `exe` are readable for every
process.
The memory, fault and CPU counters (`virtual`, `working_set`, `rss`,
`memory_pct`, `page_faults`, `user`, `kernel`, `time`, `cpu_pct`) and
`command_line` are not: macOS
gives them only to the process's owner and to root, and the agent runs as the
unprivileged `_nsclient` account. For other users' processes those keywords
render `unknown`, never satisfy a threshold and emit no performance data, and
`command_line` is empty; a `total=true` row over such a process is `unknown`
too, rather than an undercount. `peak_virtual` and `peak_working_set` are
always `unknown`, since macOS keeps no per-process peaks. `page_faults` counts
pageins, the faults that had to read from disk.

`fetch-only`, the check_mk `<<<ps>>>` feed, is the one exception. Its
format has no way to say unknown and a missing row would undercount the
processes check_mk matches, so for those processes it lists `vsz`, `rss` and
`cputime` as `0`. Put thresholds on them in `check_process` itself.

`proc_state` maps the BSD process states: `running`, `sleeping`, `zombie` and
`stopped`. Telling running from sleeping needs the counters above, so for
other users' processes it is `unknown`. `delta=true` measures against
wall-clock time on every core.

To see every process's counters, the agent has to run as root; see [Installing
on macOS](../../setup/installing.md#what-is-not-in-the-macos-build-yet) for the
trade-off.

#### Protected and other users' processes (Windows)

The agent opens every process with full query rights where it can. Protected
processes — `csrss.exe`, `smss.exe`, `wininit.exe`, `services.exe`,
`MsMpEng.exe` and other anti-malware services — refuse that even to
`SYSTEM`, and so do other users' processes when the agent runs under an
unprivileged account. Those are opened with Windows' *limited* query right
instead: they are listed and their `state` is `started` as usual, and the
`limited` keyword is `true` for them. What can be read through that right:

| Keywords | For a `limited` process |
|----------|-------------------------|
| `exe`, `filename`, `pid`, `state`, `started`, `thread_count` | always read |
| `kernel`, `user`, `time` (also with `delta=true`), `cpu_pct`, `creation` | read |
| `handles` | read |
| `gdi_handles`, `user_handles` | tried: Microsoft does not document whether the limited right is enough, so they read `unknown` where Windows refuses |
| `username`, `uid` (with `resolve-owner=true`) | read when Windows hands out the process token; empty for some protected processes |
| `virtual`, `peak_virtual`, `working_set`, `rss`, `peak_working_set`, `working_set_pct`, `memory_pct`, `page_fault`, `pagefile`, `peak_pagefile`, `pagefile_pct` | tried: read where the Windows version allows the memory query through the limited right, `unknown` where it does not |
| `command_line` | always empty: it is read out of the process's memory, which the limited right does not allow |

A counter that could not be read renders `unknown`, never satisfies a
threshold in either direction and emits no performance data, rather than
reporting a `0` that reads like a measurement: `crit=working_set > 2G` cannot
fire on an `unknown` working set, and neither can `warn=working_set < 1M`.
Test for it explicitly where it matters, with `= 'unknown'`:

```
check_process process=MsMpEng.exe delta=true "warn=time > 50" "crit=working_set > 2G or working_set = 'unknown'"
```

The same applies to a process that cannot be opened at all (only visible
with `filter=none`, since the default filter drops `unreadable` processes) and
to every process when `scan-info=false`, where no counter is read. A
`total=true` row is `unknown` for a counter as soon as one of the processes it
sums is, rather than an undercount.

`fetch-only`, the check_mk `<<<ps>>>` feed, is the exception, as on macOS: its
format has no way to say unknown and leaving the process out would undercount
what check_mk matches, so it lists an unread `vsz`, `rss` or `cputime` as `0`.
Put thresholds on those values in `check_process` itself.

To keep such processes out of a check altogether, filter on `limited`:

```
check_process process=* "filter=limited = 0" "crit=working_set > 2G"
```

#### Process state: `state` vs `proc_state` (Linux)

Two different questions, two keywords: `state` is the cross-platform
started/stopped verdict (also available on Windows), `proc_state` the raw Linux
scheduler state.

`state` answers "is this process there and alive"; a zombie reports `stopped`
there. `proc_state` answers "what is it *doing*", which is what the two classic
Linux alerts need:

```
check_process process=* "crit=proc_state = 'zombie'" "detail-syntax=%(exe) (pid %(pid)) is a zombie"
```

```
check_process process=* "warn=proc_state = 'disk_sleep'" "detail-syntax=%(exe) is blocked in uninterruptible I/O"
```

`disk_sleep` (`D`) is the useful I/O-hang signal: a process stuck there cannot
be killed and usually means a wedged disk or an unresponsive NFS mount.

For readability the parser also accepts `uninterruptible` for `disk_sleep`,
`defunct` for `zombie` and `traced` for `tracing_stop`.

Note that `proc_state = 'stopped'` means SIGSTOP'd / job-control stopped (`T`),
which is **not** the same as `state = 'stopped'` (process not running).

#### `ppid` (Linux)

The parent process id, so process trees can be expressed:

```
check_process process=* "filter=ppid = 1" "warn=count < 10" "top-syntax=%(status): %(count) processes reparented to init"
```

It is also how kernel threads are excluded: on a standard Linux kernel every
kernel thread is a child of `kthreadd`, which is pid 2, so

```
check_process process=* "filter=ppid != 2 and pid != 2" "warn=count > 500"
```

drops them all. (Note that some environments — WSL, and some container
runtimes — do not run a `kthreadd` at pid 2, so check what pid 2 is on the host
before relying on this.)

#### `elapsed` and `rss` (Linux)

`elapsed` is the "has this been running long enough / too long" check, which
`creation` (an absolute timestamp) makes awkward:

```
check_process process=my-batch-job "crit=elapsed > 3600" "detail-syntax=%(exe) has been running for %(elapsed)s"
```

```
check_process process=nginx "crit=elapsed < 300" "top-syntax=%(status): nginx restarted recently"
```

```
check_process process=* "crit=rss > 2G" "detail-syntax=%(exe) rss=%(rss)"
```

#### Showing only the top processes (sorting and limiting)

`check_process` does not sort or limit its output: every matching process is evaluated and
returned. To report only the few most interesting processes (for example the 10 biggest
memory consumers) wrap the check in
[`filter_perf`](../check/CheckHelpers.md#filter_perf), which post-processes the performance
data produced by a check, sorting it (`sort=normal`, biggest first) and limiting it
(`limit=N`).

For example, the top 10 processes by working set (RAM), excluding SQL Server:

```
filter_perf sort=normal limit=10 command=check_process arguments "filter=working_set > 0 and exe not in ('sqlservr.exe')" "warn=working_set > 3G" "crit=working_set > 5G" "detail-syntax=%(exe) ws=%(working_set)"
```

The same approach works for CPU usage. Pass `delta=true` so that `%(time)` (and
`%(kernel)` / `%(user)`) report CPU usage over a one second window as a whole
percentage of total CPU, instead of the cumulative CPU seconds since the process
started, for example the top 10 processes by CPU:

```
filter_perf sort=normal limit=10 command=check_process arguments delta=true "warn=time > 50" "crit=time > 90" "detail-syntax=%(exe) cpu=%(time)%"
```

Note that `limit` only trims the performance data; the warning/critical status is still
evaluated against every matching process, so an alert is raised even if the offending
process is not among the items shown.

#### `delta=true` and the per-process CPU collector (Windows)

Unlike earlier releases, `delta=true` no longer samples, sleeps a second, then
samples again inside the check. Instead the CPU percentage is taken from a
background collector that diffs the system process table once a second, so the
check returns immediately with a always-fresh rolling one-second reading (and
memory/handle fields report their real absolute values, not a one-second change).

Because that collector is off by default, you must enable it once:

```ini
[/settings/system/windows]
process cpu = true
```

Until it is enabled, `check_process delta=true` returns `UNKNOWN` with a message
naming the setting (it fails fast on the flag, whether or not `time`/`kernel`/
`user` appear in the syntax) rather than reporting misleading numbers.
Cumulative CPU seconds (`delta` omitted) need no collector and are unaffected.
