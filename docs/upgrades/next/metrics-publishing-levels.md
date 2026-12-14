---
icon: "📊"
modules: [CheckSystem, CheckSystemUnix, CheckDisk]
action: none
---
**Metrics: each module can publish its metrics in full, as a summary or not at all.**
Nothing to do: the default level is `full`, which publishes every metric key
it did before. `CheckSystem` (`/settings/system/windows/metrics`),
`CheckSystemUnix` (`/settings/system/unix/metrics`) and `CheckDisk`
(`/settings/disk/metrics`) gained a `metrics` section: `default` sets the level
for the whole module (`off`, `summary` or `full`), and one key per section
(`cpu`, `network`, `free`, …) overrides it, empty meaning inherit. `summary`
keeps only the aggregate row of a per-instance section (`core="total"`,
`nic="total"`, `drive="total"`, `disk="_Total"`); `off` leaves the section out.
The level only decides what reaches `/api/v2/metrics`, `/api/v2/openmetrics`
and the metrics clients — checks read the collectors as before. Two additive
keys are published at `full` and `summary` alike: `system.network.total.*`, the
summed rates of every interface except the loopback, and `disk.free.total.*`,
the summed space of every volume (a bind mount counted once). A PromQL sum over
`nic` or `drive` should exclude them, as it already excludes `core="total"`.
See [Publishing levels](../api/rest/metrics.md#publishing-levels).
