---
icon: "🔒"
modules: [NCPAServer, CheckSystem, CheckSystemUnix]
action: conditional
---
**NCPA process checks list the processes and their CPU and memory.** Check
your graphs if you poll `processes`, and on Windows set `process cpu = true`.

- **More output.** A `processes` check now has NCPA's "Processes Matched" list
  below its line, with each process' id, owner, memory and CPU use and the
  totals, and four more perfdata series: `cpu`, `memory`, `memory_vms` and
  `memory_rss`. The first line, `process_count` and the status are unchanged.
  A graph template that expects one series needs a look. `short_output=1`
  leaves the list out. This is more than a check showed before; see the
  [security notice](../security/notices.md#ncpa-server-process-checks-list-process-owners).
- **The filters work.** `username=`, `cmd=`, `cpu_percent=`, `mem_percent=`,
  `mem_rss=` and `mem_vms=` used to answer UNKNOWN.
- **A walk has every field.** `cpu_percent`, `mem_percent`, `mem_rss` and
  `mem_vms`, and on Windows `username` and `cmd`. A walk of the API root leaves
  `cpu_percent` out, and on Windows `username`, as they can be slow to get.
- **Linux and macOS: a `processes` request takes a second longer**, the time
  the CPU use is measured over. Raise a `check_ncpa.py -T` of a second or two.
- **The first checks after a start can be slow** where accounts are in a
  directory (a domain, LDAP): the list names the owners. Each account is looked
  up once and remembered until the agent restarts; on Windows one that could
  not be looked up is tried again after five minutes. `short_output=1`
  looks none up, unless `username=` is asked for.
- **Windows: the CPU use needs the collector.** Set `process cpu = true` under
  `/settings/system/windows`; `nscp ncpa install` does it for a new setup. Without it
  the CPU use is shown as `Unknown` and `cpu_percent=` answers UNKNOWN.

`check_process` gains the keywords `memory_pct` and `cpu_pct` (with
`delta=true`), percentages with two decimals. On Linux and macOS
`delta=true` no longer leaves out a process that started within the second it
measures, so `count` is the same with and without it; a process whose CPU use
cannot be worked out is listed with `time`, `user` and `kernel` as `unknown`.
