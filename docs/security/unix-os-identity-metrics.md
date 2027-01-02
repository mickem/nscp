---
title: "CheckSystem on Linux and macOS: the kernel and distribution are published as metrics"
fixed_in: next
severity: "Low"
modules: [CheckSystemUnix, WEBServer]
action: conditional
---
`CheckSystem` on Linux and macOS publishes a new `system.os` metrics section:
the kernel's name, release, build and architecture, the name the host knows
itself by, and the distribution and its version. Until now the metrics
described how loaded a host was, not what it ran.

Whoever can read the metrics can therefore read the exact kernel release and
distribution version of the host, which is what tells an attacker which known
vulnerabilities apply to it:

* `/api/v2/metrics` and `/api/v2/openmetrics` need the `metrics.list` and
  `openmetrics.list` grants, which the built-in `metrics`, `monitoring` and
  `full` roles hold. Nothing is readable without a login.
* A metrics client the agent is configured with is sent what the agent
  publishes, these strings included where the client carries strings
  (collectd does), and a failure reported to a fleet server carries the
  metrics snapshot it was recorded with.

The same change publishes `/proc/meminfo`, the counters of `/proc/stat` and
the CPU time per mode, none of which identify the host or its software.

**What to do:** nothing, if everything that reads the agent's metrics may know
what the host runs. Otherwise leave the section out:

```ini
[/settings/system/unix/metrics]
os = off
```
