---
icon: "📊"
modules: [CheckSystem, CheckSystemUnix, CheckDisk, CheckHyperV, CheckMSSQL, CheckProxmox, GearmanClient, Scheduler, PythonScript, core]
action: none
---
**Metrics: each module can publish its metrics in full, as a summary or not at all.**
Nothing to do: the default level is `full`, which publishes every metric key
it did before. Every module that publishes metrics gained a `metrics` section
under its own settings, and the core one for its `workers` bundle:
`CheckSystem` (`/settings/system/windows/metrics`), `CheckSystemUnix`
(`/settings/system/unix/metrics`), `CheckDisk` (`/settings/disk/metrics`),
`CheckProxmox` (`/settings/proxmox/metrics`), `CheckMSSQL`
(`/settings/mssql/metrics`), `CheckHyperV` (`/settings/hyperv/metrics`),
`Scheduler` (`/settings/scheduler/metrics`), `GearmanClient`
(`/settings/gearman/worker/metrics`), `PythonScript`
(`/settings/python/metrics`) and the core (`/settings/core/metrics`).
`default` sets the level for the whole module (`off`, `summary` or `full`),
and where the module publishes sections, one key per section (`cpu`,
`network`, `free`, `node`, `guest`, …) overrides it, empty meaning inherit.
`summary` keeps only the aggregate row of a per-instance section
(`core="total"`, `nic="total"`, `drive="total"`, `disk="_Total"`,
`node="total"`, `vmid="total"`; Hyper-V's host counters and VM counts; a
script's unlabelled metrics); `off` leaves the section out. The level only
decides what reaches `/api/v2/metrics`, `/api/v2/openmetrics` and the metrics
clients — checks read the collectors as before, and the Proxmox, SQL Server
and Hyper-V walks keep running while their `metrics` switches are on.
Additive keys, published at `full` and `summary` alike:
`system.network.total.*`, the summed rates of the physical interfaces (the
loopback and anything stacked on a NIC - a bond, bridge, VLAN, veth pair or
team - is left out, so traffic is counted once); `disk.free.total.*`, the
summed space of every filesystem (one mounted at several places counted
once); `proxmox.node.total.*`, the nodes in scope added up (CPUs, memory, root
file system, and the CPU share recomputed from the sums); and
`proxmox.guest.total.*`, what is allocated to every guest in scope (vCPUs,
memory, root disk) and the memory they use. A PromQL sum over `nic`, `drive`,
`node` or `vmid` should exclude them, as it already excludes `core="total"`.
See [Publishing levels](../api/rest/metrics.md#publishing-levels).
