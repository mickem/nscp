#### About `check_proxmox_nodes`

`check_proxmox_nodes` reports one row per cluster node from
`GET /api2/json/cluster/resources?type=node`: whether it is online, and its
CPU, memory and root file system use. It is a filter check: every keyword can
be used in `filter`, `warning`, `critical` and the syntax options.

Which nodes take part is the `node` setting under `[/settings/proxmox]`, as
for `check_proxmox_vms`: empty means this host when the agent runs on a node
of the cluster (otherwise every node), `*` every node, or a list of names.
Resolving an empty or named `node` costs one extra request
(`GET /cluster/status`); `*` does not.

`check_proxmox` answers "is the cluster healthy" with node counts;
`check_proxmox_nodes` answers "which node, and how loaded" with a row each.

#### Default thresholds

| Default  | Expression                            | Why |
|----------|----------------------------------------|-----|
| warning  | `memory_pct > 90 or disk_pct > 80`    | Memory and the root file system filling up are the slow failures worth hearing about first. |
| critical | `online = 0 or disk_pct > 90`         | A node that is not online runs none of its guests; a full root file system stops the node's services. |

CPU is not in the defaults: the API's figure is a short sample, and a busy
hypervisor is not by itself a fault. Add `warning=cpu > 80` if you want it.
With no node in scope the check is UNKNOWN (`No nodes found`): there is always
at least one node, so an empty list means the token cannot see them.

#### Notes on the values

- `cpu` is the share of all the node's logical CPUs in use, as a percentage
  rounded to two decimals (the API reports a fraction); `cpus` is the number
  of logical CPUs.
- `memory` and `memory_max` are the node's memory use and size; `disk` and
  `disk_max` its root file system (not its guest storage - see
  `check_proxmox_storage`). All four take size units in thresholds
  (`memory > 48G`).
- A node that is not online keeps its row, with `state` `offline` (or
  `unknown`), so `online = 0` still makes it critical. The API has no usage
  for it, so `cpu`, `memory`, `memory_max`, `memory_pct`, `disk`, `disk_max`,
  `disk_pct` and `uptime` read `unknown` rather than 0: no threshold on them
  matches the row, in either direction (`memory_pct < 50` does not match it
  any more than `memory_pct > 90`), and they emit no performance data, so a
  graph shows a gap instead of a node that dropped to zero. The default
  detail line shows it as `pve3: offline, no usage reported`.
- `memory_pct` and `disk_pct` are also `unknown` for an online node that
  reports no `maxmem` or `maxdisk`: a share of nothing is not 0%, which would
  pass every threshold. The `usage` keyword, which the default detail line
  uses, says `memory unknown` there.
- `cpu`, `memory` and `disk` are always emitted as performance data, per
  online node; other keywords are when a threshold names them (the defaults
  name `memory_pct` and `disk_pct`).
- Load average, kernel and Proxmox VE version are not reported: the cluster
  resource list does not carry them, and reading them would take one
  `GET /nodes/{node}/status` per node on every check, each proxied to that
  node and waiting out the timeout when it is down.
