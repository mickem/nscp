---
icon: "🔒"
modules: [CheckSystemUnix]
action: conditional
---
**Linux and macOS: more of what the kernel counts, as metrics.** `CheckSystem` publishes five more things on
`/api/v2/metrics`, `/api/v2/openmetrics`, the web UI dashboard and to every metrics client (Graphite, collectd, ...).
Nothing that was published before has moved or changed name.

| Section | Metrics | Platforms |
|---------|---------|-----------|
| `system.cpu` | `system.cpu.<core>.time.<mode>`: the time spent in each mode since boot, as one counter family `system_cpu_time_seconds_total{core,mode}`. Modes are `user`, `nice`, `system`, `idle` and, on Linux, `iowait`, `irq`, `softirq`, `steal` | Linux, macOS |
| `system.load` | `load1`, `load5`, `load15` | Linux, macOS |
| `system.os` | the kernel (`sysname`, `release`, `version`, `machine`, `nodename`) and the distribution, as strings: one `system_os_info` series | Linux, macOS |
| `system.kernel` | `context_switches`, `forks`, `interrupts` (counters), `procs_running`, `procs_blocked` | Linux |
| `system.meminfo` | every line of `/proc/meminfo` under the kernel's name, in bytes where the kernel gives a size | Linux |
| `system.uptime` | `boot_time`: when the machine booted, in seconds since the Unix epoch | Linux |

- **How much more.** Eight series per core (four on macOS), about fifty for `/proc/meminfo`, and a dozen others. Each
  new section has a level of its own under `[/settings/system/unix/metrics]` (`load`, `kernel`, `meminfo`, `os`), so
  `meminfo = off` leaves that one out; the CPU modes follow `cpu` and the boot time `uptime`.
- **`summary` keeps every mode of the total.** A metrics level of `summary` keeps a sample whose first label, the
  thing it was measured on, is an aggregate (`core="total"`), so the total row of the new CPU time family survives with
  its modes. Before, every label of a sample had to be an aggregate; no metric the agent publishes had more than one.
- **Counters that cannot fall.** The kernel takes time back from a core now and then (iowait, idle on a tickless
  kernel, steal under some hypervisors). The agent holds each mode at the highest value it has published rather than
  let a counter dip, which a scraper would read as a restart.
- **The OS section says what the host runs.** Anything that reads the metrics can now read the kernel release and the
  distribution version; `os = off` leaves them out. See the
  [security notice](../security/notices.md#checksystem-on-linux-and-macos-the-kernel-and-distribution-are-published-as-metrics).
- **Failure snapshots.** `prune metrics = duplicates` leaves the CPU time per mode out, as it does the other counters
  since boot.
