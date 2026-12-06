#### About `check_proxmox_storage`

`check_proxmox_storage` reports Proxmox VE storage - the entries under
Datacenter > Storage - from `GET /api2/json/cluster/resources?type=storage`:
whether each storage is available, and how full it is. It is a filter check:
every keyword can be used in `filter`, `warning`, `critical` and the syntax
options.

Which nodes' storage takes part is the `node` setting under
`[/settings/proxmox]`, as for `check_proxmox_vms`: empty means this host when
the agent runs on a node of the cluster (otherwise every node), `*` every
node, or a list of names. Resolving an empty or named `node` costs one extra
request (`GET /cluster/status`); `*` does not.

#### One row per storage, not per node

The API lists every storage once **per node**, shared storage included: a
Ceph pool or an NFS export reachable from five nodes appears five times, with
the same usage each time. The check folds that:

| Storage                    | Rows                              | `label`         | `node`                            |
|----------------------------|-----------------------------------|-----------------|-----------------------------------|
| node-local (`shared = 0`)  | one per node that has it          | `pve1/local`    | that node                         |
| shared (`shared = 1`)      | one, however many nodes report it | `ceph-vm`       | the nodes in scope, comma separated |

`label` is what the default output and the performance data use, so a
`local` storage on every node gets a distinct series per node, and a shared
storage one series rather than one per node. `storage` is the bare name for
filters (`filter=storage = 'local'`).

A shared storage is `available` only when every node in scope that reports it
has it available. When one does not - its node is offline, or the mount failed
there - `state` is that node's status (`unknown`) and `unavailable_on` names
the nodes, while the usage still comes from a node that has it. When no node
in scope has it available (a node-local storage of an offline node, or a
storage inactive everywhere), there is no usage to report: `used`, `size`,
`free`, `used_pct` and `free_pct` read `unknown` rather than 0, match no
threshold, and emit no performance data. The `state != 'available'` in the
default warning is what flags such a row.

#### Default thresholds

| Default  | Expression                                 | Why |
|----------|--------------------------------------------|-----|
| warning  | `used_pct > 80 or state != 'available'`    | Filling up; or not available on a node in scope, which then cannot write backups or disks to it. |
| critical | `used_pct > 90`                            | Nearly full: thin pools and Ceph misbehave well before 100%. |

An unavailable storage is a warning rather than critical because `unknown` is
also what every storage of an offline node reports, and `check_proxmox` /
`check_proxmox_nodes` already alert on the node itself.

With no storage in scope the check is UNKNOWN (`No storage found`): every node
has at least `local`, so an empty list means the token cannot see storage (it
lacks `Datastore.Audit`) or the filter matched nothing.

#### Notes on the values

- `used`, `size` and `free` are bytes and take size units in thresholds
  (`free < 50G`); `used_pct` and `free_pct` are percentages of `size`, and 0
  when the size is not known (a storage no node in scope has available).
- `type` is the storage plugin (`dir`, `lvmthin`, `zfspool`, `nfs`, `cifs`,
  `rbd`, `cephfs`, `pbs`, ...) and `content` what it may hold, comma
  separated: match one with `content like 'backup'`.
- `used` and `used_pct` are always emitted as performance data, per row;
  other keywords are when a threshold names them.
