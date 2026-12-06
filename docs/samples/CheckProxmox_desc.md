## Metrics

With `metrics = true` under `[/settings/proxmox]` (off by default),
CheckProxmox publishes the cluster, and the nodes, guests and storage on the
nodes in scope (the `node` setting, as for the checks), under `proxmox` on
`/api/v2/metrics` and `/api/v2/openmetrics`. A thread of the module's own
walks the API every `metrics interval` seconds (default 60, at least 10):
one GET each of `/version`, `/cluster/status` and
`/cluster/resources?type=node|vm|storage`, to the configured urls with the
configured token. The core gathers every module's metrics on every
`metrics interval` under `[/settings/core]` whether or not anything reads
them, so while `metrics` is on the walk runs for as long as the agent does;
while it is off nothing polls. The core's metrics collection only ever
reads the last walk, and never waits on the API.

| Key (`/api/v2/metrics`)               | OpenMetrics family                          | Labels                         | Unit    |
|---------------------------------------|---------------------------------------------|--------------------------------|---------|
| `proxmox.up`                          | `proxmox_up`                                |                                |         |
| `proxmox.last_success_age`            | `proxmox_last_success_age_seconds`          |                                | seconds |
| `proxmox.cluster.quorate`             | `proxmox_cluster_quorate`                   |                                |         |
| `proxmox.cluster.nodes`, `nodes_online` | `proxmox_cluster_nodes`, `..._nodes_online` |                              |         |
| `proxmox.cluster.<type>.guests`, `guests_running` | `proxmox_cluster_guests`, `..._guests_running` | `type` (`qemu`, `lxc`) |       |
| `proxmox.cluster.guests_unpublished`  | `proxmox_cluster_guests_unpublished`        |                                |         |
| `proxmox.cluster.version`, `release`, `cluster` | `proxmox_cluster_info`            | `version`, `release`, `cluster` |        |
| `proxmox.node.<node>.online`, `cpus`  | `proxmox_node_online`, `proxmox_node_cpus`  | `node`                         |         |
| `proxmox.node.<node>.cpu`             | `proxmox_node_cpu_percent`                  | `node`                         | percent |
| `proxmox.node.<node>.memory_used`, `memory_total`, `rootfs_used`, `rootfs_total` | `proxmox_node_memory_used_bytes`, ... | `node` | bytes |
| `proxmox.node.<node>.uptime`          | `proxmox_node_uptime_seconds`               | `node`                         | seconds |
| `proxmox.guest.<vmid>.running`, `vcpus` | `proxmox_guest_running`, `proxmox_guest_vcpus` | `vmid`, `name`, `node`, `type` |   |
| `proxmox.guest.<vmid>.cpu`            | `proxmox_guest_cpu_percent`                 | `vmid`, `name`, `node`, `type` | percent |
| `proxmox.guest.<vmid>.memory_used`, `memory_max`, `disk_max` | `proxmox_guest_memory_used_bytes`, ... | `vmid`, `name`, `node`, `type` | bytes |
| `proxmox.guest.<vmid>.uptime`         | `proxmox_guest_uptime_seconds`              | `vmid`, `name`, `node`, `type` | seconds |
| `proxmox.guest.<vmid>.state`          | `proxmox_guest_info`                        | `vmid`, `name`, `node`, `type`, `state` |  |
| `proxmox.storage.<label>.available`   | `proxmox_storage_available`                 | `storage`, `node`              |         |
| `proxmox.storage.<label>.used`, `total` | `proxmox_storage_used_bytes`, `proxmox_storage_total_bytes` | `storage`, `node` | bytes |

Every value is a gauge. A node's `cpu` is the share of all its logical CPUs in
use; a guest's is the share of its virtual CPUs, so a guest using two of its
four vCPUs flat out is at 50. Both are rounded to two decimals, as in the
checks.

- **A guest is keyed by its VMID**, unique in a cluster and stable across a
  rename; its name is the `name` label. Templates are left out: they never
  run. A guest moved to another node keeps its key and changes its `node`
  label, which is a new series to a scraper.
- **A storage is keyed as check_proxmox_storage labels it**: the name for a
  shared storage, `node/name` for a node-local one. Only a node-local storage
  has a `node` label. A shared storage is `available` only when every node in
  scope that has it says so.
- **At most 2500 guests get series of their own** (the first 2500 by VMID).
  The rest are still counted in `proxmox_cluster_guests` and
  `..._guests_running`, and `proxmox_cluster_guests_unpublished` says how
  many there are.

#### When the API cannot be read

Nothing is published before the first walk has finished. After that,
`proxmox_up` is 1 while the latest walk succeeded and finished at most three
intervals ago, and `proxmox_last_success_age_seconds` says how long ago the
last successful walk finished. The values of that walk are published for up
to three intervals after it, so one or two failed walks leave no gap; after
that only `proxmox_up` (0) and the age remain, until a walk succeeds again.
`proxmox_up` drops with the values even when no walk fails: a walk that
hangs (name resolution has no timeout) produces no failure, only silence,
and so does a first walk that never finishes (`proxmox_up` 0 three
intervals after the walks started). Should the walking thread itself die,
its death is logged and the next metrics collection starts it again, at most
once per interval. An alert on `proxmox_up == 0` therefore covers all of
these.
A dashboard tells "API unreachable" (`proxmox_up == 0`) from "no guests"
(`proxmox_cluster_guests == 0` with `proxmox_up == 1`) that way. A walk
failing is logged once, and its recovery once, not every interval.

The module publishes no value it does not have. A node that is not online
publishes `online` 0 (and its CPU count) but no usage. A guest whose node is
offline (state `unknown`) publishes its state but not `running`, CPU, memory
or uptime. A storage that no node in scope has available publishes
`available` 0 but no usage. In each case a 0 would read as idle or empty.

A settings reload starts the walks over with the new settings. Stopping the
module (or the reload) waits for the request in flight, if any: up to
`timeout` for each of its network steps against the one url it is trying.
