# CheckProxmox

!!! warning "Experimental"

    This module is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check a Proxmox VE node or cluster through its REST API: cluster quorum, its nodes, its storage and the state of its VMs and containers.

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


## Enable module

To enable this module and allow using the commands you need to add `CheckProxmox = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
CheckProxmox = enabled
```

## Queries

A quick reference for all available queries (check commands) in the CheckProxmox module.

**List of commands:**

A list of all available queries (check commands)

| Command                                                          | Description                                                                                                       |
|------------------------------------------------------------------|-------------------------------------------------------------------------------------------------------------------|
| [check_proxmox](#check_proxmox) *(experimental)*                 | Check that the Proxmox VE API is reachable and the cluster is quorate with every node online.                     |
| [check_proxmox_nodes](#check_proxmox_nodes) *(experimental)*     | Check the nodes of a Proxmox VE cluster: online state, CPU, memory and root file system usage.                    |
| [check_proxmox_storage](#check_proxmox_storage) *(experimental)* | Check Proxmox VE storage: whether each storage is available on its nodes and how full it is.                      |
| [check_proxmox_vms](#check_proxmox_vms) *(experimental)*         | Check the state of Proxmox VE guests (QEMU VMs and LXC containers): power state, HA state, locks, CPU and memory. |

### check_proxmox

Check that the Proxmox VE API is reachable and the cluster is quorate with every node online.

#### About `check_proxmox`

`check_proxmox` is the "is the cluster there" check for Proxmox VE: it reads
`GET /api2/json/version` and `GET /api2/json/cluster/status` from the API
configured under `[/settings/proxmox]` and reports the version that answered,
whether the cluster is quorate and how many of its nodes are online.

| Situation                                   | Default result |
|---------------------------------------------|----------------|
| Cluster quorate, every node online          | OK             |
| A node offline (`nodes_offline > 0`)        | WARNING        |
| Cluster lost quorum (`quorate = 0`)         | CRITICAL       |
| A standalone node (no cluster configured)   | OK - it is trivially quorate, `cluster` reads `standalone` |
| API unreachable, token rejected, privilege missing | UNKNOWN, with what to fix |

Losing quorum is critical because a non-quorate cluster stops every write: no
guest can be started or changed. The answer comes from whichever node the
agent reached, so on an isolated node it is that node's view - which is the
problem worth knowing about. `nodes` and `nodes_online` are always emitted as
performance data; `nodes_offline` is emitted while a `warning` or `critical`
expression names it - which the default `warning` does, so replacing that
threshold with one that does not mention it drops `nodes_offline` from the
performance data.

#### Connecting: one-time setup on the Proxmox VE side

The agent authenticates with an API token and needs read access only. On any
node of the cluster, as root:

```
pveum user add nscp@pve --comment "NSClient++ monitoring"
pveum acl modify / --users nscp@pve --roles PVEAuditor
pveum user token add nscp@pve monitoring --privsep 0
```

The last command prints the token id (`nscp@pve!monitoring`, its
`full-tokenid`) and the secret (a UUID, shown only once). With
`--privsep 1` the token gets no permissions of its own until you grant them:
`pveum acl modify / --tokens 'nscp@pve!monitoring' --roles PVEAuditor`.

Then, on the agent:

```ini
[/modules]
CheckProxmox = enabled

[/settings/proxmox]
url = https://pve1.example.com:8006, https://pve2.example.com:8006
token id = nscp@pve!monitoring
token file = /etc/nsclient/pve-token
ca = /etc/nsclient/pve-root-ca.pem
```

`token file` holds the secret only (or put it in `token secret`, which the
agent redacts wherever settings are listed). The node certificates are signed
by the cluster's own CA, which the system trust store does not know: copy it
from any node (`/etc/pve/pve-root-ca.pem`, e.g.
`scp root@pve1:/etc/pve/pve-root-ca.pem /etc/nsclient/`) and point `ca` at it,
or leave `ca` out if the nodes carry a publicly trusted (ACME) certificate:
left out, it is the system CA bundle. Do not set it empty - an empty `ca`
trusts nothing, and every connection fails verification.
Verification stays on (`verify mode = peer`) because the token crosses the
network; use the node names in `url` - a certificate is only valid for the
names and addresses it was issued for.

On a PVE node the defaults already point at the node itself
(`url = https://localhost:8006`), and an empty `node` scopes the guest checks
to that node. An agent elsewhere lists every node it can use in `url`: they
are tried in order until one answers, and the next check starts at the node
that answered last, so a node that is down costs one `timeout`, not one per
check. Only a node that cannot be reached, answers 502/503/504, or stops part
way through its answer (nothing for `timeout` seconds, or the connection
closed before the whole body arrived) is skipped; a 401 or 403 is the
cluster's answer and is reported, not retried elsewhere, and so is a complete
answer that is not the JSON expected.

The server and the token are chosen by the operator, once, in the settings.
No command in this module takes a `url=`, `host=` or `token=` argument: a
caller who can run checks over REST (anyone holding `queries.execute`) must
not be able to point the agent - and the token it sends - at a server of their
choosing. `url` must be `https://`; the secret never appears in check output,
error text or the log.

| Situation                         | Result  | Message starts with                                                                   |
|-----------------------------------|---------|----------------------------------------------------------------------------------------|
| No token configured               | UNKNOWN | `No API token configured for Proxmox VE: set `token id` ...`                          |
| Every `url` unreachable           | UNKNOWN | `Failed to connect to ...`, each url with its reason; a certificate failure adds where the cluster CA is |
| Every `url` answers 502, 503 or 504 | UNKNOWN | `The Proxmox VE API at '...' is unavailable: ...` (one url) or `Every Proxmox VE API endpoint (<n> tried) is unavailable: ...` |
| Every `url` stops part way through its answer | UNKNOWN | `The Proxmox VE API at '...' did not answer in full: ...` (one url) or `No Proxmox VE API endpoint (<n> tried) answered in full: ...`, each url with how far it got (`HTTP response read timed out after 10s, 20 of 1000 body bytes received`, `Incomplete HTTP response: the connection closed after ...`) |
| Some unreachable, the rest 502/503/504 or cut short | UNKNOWN | `No Proxmox VE API endpoint (<n> tried) could serve the request: ...` |
| An answer larger than `max response size` | UNKNOWN | `The answer of the Proxmox VE API at '...' to GET <path> is larger than `max response size` under [/settings/proxmox] (<n> MB): raise it, ...` (the next url is not asked) |
| A complete answer that is not JSON | UNKNOWN | `Failed to parse the answer of the Proxmox VE API at '...' to GET <path>: ...` (the next url is not asked) |
| HTTP 401                          | UNKNOWN | `Proxmox VE API at '...' rejected the API token '<id>' ...`, naming the setting holding the secret |
| HTTP 403                          | UNKNOWN | `Proxmox VE API at '...' denied GET <path> (HTTP 403 <reason>): grant ...`            |

**Jump to section:**

* [Sample Commands](#check_proxmox_samples)
* [Data sources and privileges](#check_proxmox_sources)
* [Command-line Arguments](#check_proxmox_options)
* [Filter keywords](#check_proxmox_filter_keys)


<a id="check_proxmox_samples"></a>
#### Sample Commands

The output below was captured from the agent running these commands against
the fake Proxmox VE API of the integration suite
(`tests/checkproxmox-commands.test.ts`), which answers with PVE 9-shaped
payloads on a local port; against a real cluster only the address, the names
and the numbers differ.

**Check that the API answers and the cluster is quorate:**

```
check_proxmox
OK: Proxmox VE 9.0.3 at https://127.0.0.1:33323: cluster prod quorate, 3/3 nodes online|'prod nodes'=3 'prod nodes offline'=0;0 'prod nodes online'=3
```

**A node that is offline is a warning:**

```
check_proxmox
WARNING: Proxmox VE 9.0.3 at https://127.0.0.1:33323: cluster prod quorate, 2/3 nodes online|'prod nodes'=3 'prod nodes offline'=1;0 'prod nodes online'=2
```

**A cluster without quorum is critical:**

```
check_proxmox
CRITICAL: Proxmox VE 9.0.3 at https://127.0.0.1:33323: cluster prod NOT quorate, 2/3 nodes online|'prod nodes'=3 'prod nodes offline'=1;0 'prod nodes online'=2
```

**Failover: with `url = https://127.0.0.1:1, https://127.0.0.1:33323` the first node is down and the second answers:**

```
check_proxmox
OK: Proxmox VE 9.0.3 at https://127.0.0.1:33323: cluster prod quorate, 3/3 nodes online|'prod nodes'=3 'prod nodes offline'=0;0 'prod nodes online'=3
```

**A rejected token (UNKNOWN) names the setting, never the secret:**

```
check_proxmox
Proxmox VE API at 'https://127.0.0.1:33323' rejected the API token 'nscp@pve!monitoring' (HTTP 401 invalid token value! for GET /version): the token id or secret is wrong, or the token was removed or has expired - check `token id` and `token secret` under [/settings/proxmox]
```

**A token without read access (UNKNOWN) is told what to grant:**

```
check_proxmox
Proxmox VE API at 'https://127.0.0.1:33323' denied GET /cluster/status (HTTP 403 Permission check failed (/, Sys.Audit)): grant the API token 'nscp@pve!monitoring' read access, e.g. the PVEAuditor role on / (`pveum acl modify / --users nscp@pve --roles PVEAuditor`; a token created with privilege separation needs the role itself: `--tokens 'nscp@pve!monitoring'`)
```

**No CA is trusted (`ca` set empty; UNKNOWN):**

```
check_proxmox
Failed to connect to the Proxmox VE API at 'https://127.0.0.1:33323': https://127.0.0.1:33323: Failed to connect to 127.0.0.1:33323: certificate verify failed (SSL routines) - `ca` under [/settings/proxmox] is set empty, which trusts no certificate: point it at the cluster CA (/etc/pve/pve-root-ca.pem on any node) for the certificate Proxmox VE generates, or the system CA bundle (/etc/ssl/certs/ca-certificates.crt on Debian) for a publicly trusted (ACME) one, or remove the key to use the system CA bundle
```

The HTTP 401 and 403 reasons above are the ones the fake server sends; a real
pveproxy words its own.



<a id="check_proxmox_sources"></a>
#### Data sources and privileges

| Source                                                                                                    | Provides                                                                                    | Privilege        | Requires                                                                                                                                                                                                                                                                                                                                                 | Notes  |
|-----------------------------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------|------------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------|
| Proxmox VE API `GET /api2/json/version` and `GET /api2/json/cluster/status`, over HTTPS with an API token | version, release, cluster name, quorum, node count and online state, the node that answered | *not determined* | Network reachability of at least one node's pveproxy (port 8006) over HTTPS (built with OpenSSL)<br>`token id` plus `token secret` or `token file` under `/settings/proxmox`<br>Read access, for the agent account, to the `token file` and `ca` it is configured with<br>A Proxmox VE API token with read access to `/` (the PVEAuditor role covers it) | note 1 |

1. The API urls and the token come only from settings; no check argument selects the server or the token. The urls are tried in order until one answers. *Without it:* No token configured is UNKNOWN naming what to set; every url unreachable is UNKNOWN naming each url and its reason; HTTP 401 is UNKNOWN naming the token setting, HTTP 403 is UNKNOWN naming the role to grant.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_proxmox_options"></a>
#### Command-line Arguments

        
| Option                            | Default Value | Description                                                                                                                            |
|-----------------------------------|---------------|----------------------------------------------------------------------------------------------------------------------------------------|
| [timeout](#check_proxmox_timeout) | 10            | Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number. |



<h5 id="check_proxmox_timeout">timeout:</h5>

Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number.

*Default Value:* `10`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                        | Default Value                                                                            |
|---------------------------------------------------------------------------------------------------------------|------------------------------------------------------------------------------------------|
| <a id="check_proxmox_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                          |
| <a id="check_proxmox_warning"></a>[warning](../common-options.md#warning)                                     | nodes_offline > 0                                                                        |
| <a id="check_proxmox_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                          |
| <a id="check_proxmox_critical"></a>[critical](../common-options.md#critical)                                  | quorate = 0                                                                              |
| <a id="check_proxmox_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                          |
| <a id="check_proxmox_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                          |
| <a id="check_proxmox_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                    |
| <a id="check_proxmox_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                    |
| <a id="check_proxmox_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                                  |
| <a id="check_proxmox_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                          |
| <a id="check_proxmox_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                    |
| <a id="check_proxmox_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                        |
| <a id="check_proxmox_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                       |
| <a id="check_proxmox_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                                                                                          |
| <a id="check_proxmox_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No cluster information returned                                               |
| <a id="check_proxmox_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | Proxmox VE ${version} at ${url}: ${cluster_state}, ${nodes_online}/${nodes} nodes online |
| <a id="check_proxmox_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${cluster}                                                                               |
| <a id="check_proxmox_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                    |
| <a id="check_proxmox_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                          |
| <a id="check_proxmox_c"></a>[c](../common-options.md#c)                                                       |                                                                                          |
| <a id="check_proxmox_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                          |
| <a id="check_proxmox_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                       |
| <a id="check_proxmox_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                          |
| <a id="check_proxmox_w"></a>[w](../common-options.md#w)                                                       |                                                                                          |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_proxmox_filter_keys"></a>
#### Filter keywords

| Option        | Description                                                                                                 |
|---------------|-------------------------------------------------------------------------------------------------------------|
| cluster       | Cluster name, or 'standalone' for a node that is not part of a cluster                                      |
| cluster_state | One-phrase summary: cluster <name> quorate, cluster <name> NOT quorate, or standalone node <name>           |
| clustered     | True when the node is part of a cluster                                                                     |
| node          | Name of the node that answered                                                                              |
| nodes         | Number of nodes in the cluster (1 when standalone)                                                          |
| nodes_offline | Number of nodes the cluster reports offline                                                                 |
| nodes_online  | Number of nodes the cluster reports online                                                                  |
| offline_nodes | Names of the nodes the cluster reports offline, comma separated                                             |
| quorate       | True when the cluster has quorum (always true for a standalone node)                                        |
| release       | Proxmox VE release reported by /version (e.g. 9.0)                                                          |
| url           | The API endpoint that answered (never the credential); with several `url`s, the first that could be reached |
| version       | Proxmox VE version reported by /version (e.g. 9.0.3)                                                        |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_proxmox_nodes

Check the nodes of a Proxmox VE cluster: online state, CPU, memory and root file system usage.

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

**Jump to section:**

* [Sample Commands](#check_proxmox_nodes_samples)
* [Data sources and privileges](#check_proxmox_nodes_sources)
* [Command-line Arguments](#check_proxmox_nodes_options)
* [Filter keywords](#check_proxmox_nodes_filter_keys)


<a id="check_proxmox_nodes_samples"></a>
#### Sample Commands

The output below was captured from the agent running these commands against
the fake Proxmox VE API of the integration suite
(`tests/checkproxmox-commands.test.ts`). Its cluster `prod` has three nodes
with 16 logical CPUs and 64 GiB of memory each: pve1 is idle, pve2 has 92% of
its memory in use, and pve3 is online in the first samples and offline in the
second.

**Every node, default thresholds (`node = *`):**

```
check_proxmox_nodes
WARNING: pve2: online, memory 92.1875%, root fs 30%|'pve1 cpu'=4.12% 'pve1 disk'=12000000000B 'pve1 disk pct'=12%;80;90 'pve1 memory'=21474836480B 'pve1 memory pct'=31.25%;90 'pve2 cpu'=35.18% 'pve2 disk'=30000000000B 'pve2 disk pct'=30%;80;90 'pve2 memory'=63350767616B 'pve2 memory pct'=92.1875%;90 'pve3 cpu'=1% 'pve3 disk'=10000000000B 'pve3 disk pct'=10%;80;90 'pve3 memory'=8589934592B 'pve3 memory pct'=12.5%;90
```

**The same with pve3 offline:**

```
check_proxmox_nodes
CRITICAL: pve2: online, memory 92.1875%, root fs 30%, pve3: offline, no usage reported|'pve1 cpu'=4.12% 'pve1 disk'=12000000000B 'pve1 disk pct'=12%;80;90 'pve1 memory'=21474836480B 'pve1 memory pct'=31.25%;90 'pve2 cpu'=35.18% 'pve2 disk'=30000000000B 'pve2 disk pct'=30%;80;90 'pve2 memory'=63350767616B 'pve2 memory pct'=92.1875%;90
```

**One node (`node = pve1`, or empty on the node pve1 itself):**

```
check_proxmox_nodes
OK: All 1 node(s) are ok|'pve1 cpu'=4.12% 'pve1 disk'=12000000000B 'pve1 disk pct'=12%;80;90 'pve1 memory'=21474836480B 'pve1 memory pct'=31.25%;90
```

**A CPU threshold and a detail line listing every node:**

```
check_proxmox_nodes "warning=cpu > 30 or memory_pct > 90" "critical=online = 0" "detail-syntax=%(node): %(state), cpu %(cpu)% of %(cpus), memory %(memory_pct)%, root fs %(disk_pct)%, up %(uptime)" "top-syntax=${status}: ${list}"
WARNING: pve1: online, cpu 4.12% of 16, memory 31.25%, root fs 12%, up 1209600, pve2: online, cpu 35.18% of 16, memory 92.1875%, root fs 30%, up 86400, pve3: online, cpu 1% of 16, memory 12.5%, root fs 10%, up 3600|'pve1 cpu'=4.12%;30 'pve1 disk'=12000000000B 'pve1 memory'=21474836480B 'pve1 memory pct'=31.25%;90 'pve2 cpu'=35.18%;30 'pve2 disk'=30000000000B 'pve2 memory'=63350767616B 'pve2 memory pct'=92.1875%;90 'pve3 cpu'=1%;30 'pve3 disk'=10000000000B 'pve3 memory'=8589934592B 'pve3 memory pct'=12.5%;90
```



<a id="check_proxmox_nodes_sources"></a>
#### Data sources and privileges

| Source                                                                                    | Provides                                                                                                                      | Privilege        | Requires                                                                                                                                                                                                                                                                                                                                                                      | Notes  |
|-------------------------------------------------------------------------------------------|-------------------------------------------------------------------------------------------------------------------------------|------------------|-------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------|
| Proxmox VE API `GET /api2/json/cluster/resources?type=node`, over HTTPS with an API token | one row per cluster node - name, status, CPU, logical CPUs, memory, root file system, uptime                                  | *not determined* | Network reachability of at least one node's pveproxy (port 8006) over HTTPS (built with OpenSSL)<br>`token id` plus `token secret` or `token file` under `/settings/proxmox`<br>Read access, for the agent account, to the `token file` and `ca` it is configured with<br>A Proxmox VE API token that may audit the nodes (`Sys.Audit`; the PVEAuditor role on `/` covers it) | note 1 |
| Proxmox VE API `GET /api2/json/cluster/status`                                            | the cluster's node names and which node answered, to resolve an empty or named `node` setting (not requested when `node = *`) | *not determined* | Read access to `/` for the API token (the PVEAuditor role covers it)                                                                                                                                                                                                                                                                                                          | note 2 |

1. The API urls and the token come only from settings; no check argument selects the server or the token. *Without it:* No token configured is UNKNOWN naming what to set; every url unreachable is UNKNOWN naming each url and its reason; HTTP 401 is UNKNOWN naming the token setting, HTTP 403 is UNKNOWN naming the role to grant.
2. *Without it:* HTTP 403 is UNKNOWN naming the role to grant; a `node` the cluster does not know is UNKNOWN listing the cluster's nodes.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_proxmox_nodes_options"></a>
#### Command-line Arguments

        
| Option                                  | Default Value | Description                                                                                                                            |
|-----------------------------------------|---------------|----------------------------------------------------------------------------------------------------------------------------------------|
| [timeout](#check_proxmox_nodes_timeout) | 10            | Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number. |



<h5 id="check_proxmox_nodes_timeout">timeout:</h5>

Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number.

*Default Value:* `10`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                              | Default Value                          |
|---------------------------------------------------------------------------------------------------------------------|----------------------------------------|
| <a id="check_proxmox_nodes_filter"></a>[filter](../common-options.md#filter)                                        |                                        |
| <a id="check_proxmox_nodes_warning"></a>[warning](../common-options.md#warning)                                     | memory_pct > 90 or disk_pct > 80       |
| <a id="check_proxmox_nodes_warn"></a>[warn](../common-options.md#warn)                                              |                                        |
| <a id="check_proxmox_nodes_critical"></a>[critical](../common-options.md#critical)                                  | online = 0 or disk_pct > 90            |
| <a id="check_proxmox_nodes_crit"></a>[crit](../common-options.md#crit)                                              |                                        |
| <a id="check_proxmox_nodes_ok"></a>[ok](../common-options.md#ok)                                                    |                                        |
| <a id="check_proxmox_nodes_debug"></a>[debug](../common-options.md#debug)                                           | false                                  |
| <a id="check_proxmox_nodes_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                  |
| <a id="check_proxmox_nodes_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                |
| <a id="check_proxmox_nodes_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                        |
| <a id="check_proxmox_nodes_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                  |
| <a id="check_proxmox_nodes_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                      |
| <a id="check_proxmox_nodes_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}             |
| <a id="check_proxmox_nodes_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) node(s) are ok |
| <a id="check_proxmox_nodes_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No nodes found              |
| <a id="check_proxmox_nodes_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${node}: ${state}, ${usage}            |
| <a id="check_proxmox_nodes_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${node}                                |
| <a id="check_proxmox_nodes_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                  |
| <a id="check_proxmox_nodes_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                        |
| <a id="check_proxmox_nodes_c"></a>[c](../common-options.md#c)                                                       |                                        |
| <a id="check_proxmox_nodes_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                        |
| <a id="check_proxmox_nodes_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                     |
| <a id="check_proxmox_nodes_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                        |
| <a id="check_proxmox_nodes_w"></a>[w](../common-options.md#w)                                                       |                                        |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_proxmox_nodes_filter_keys"></a>
#### Filter keywords

| Option     | Description                                                                                                                                                                                                                                |
|------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| cpu        | CPU in use, in % of all the node's logical CPUs (unknown when the node is not online)                                                                                                                                                      |
| cpus       | Logical CPUs of the node (the API's maxcpu)                                                                                                                                                                                                |
| disk       | Root file system in use, in bytes (unknown when not online; thresholds take units)                                                                                                                                                         |
| disk_max   | Size of the root file system, in bytes (unknown when not online; thresholds take units)                                                                                                                                                    |
| disk_pct   | Root file system in use, in % of disk_max (unknown when not online, or when the node reports no disk_max)                                                                                                                                  |
| memory     | Memory in use, in bytes (unknown when not online); thresholds take units, e.g. memory > 48G                                                                                                                                                |
| memory_max | Memory of the node, in bytes (unknown when not online; thresholds take units)                                                                                                                                                              |
| memory_pct | Memory in use, in % of memory_max (unknown when not online, or when the node reports no memory_max)                                                                                                                                        |
| node       | Node name                                                                                                                                                                                                                                  |
| online     | True when the node is online                                                                                                                                                                                                               |
| state      | The API's status of the node: online, offline or unknown                                                                                                                                                                                   |
| uptime     | Seconds since the node booted (unknown when not online); takes durations, e.g. uptime < 10m                                                                                                                                                |
| usage      | Memory and root fs in use as text, e.g. 'memory 45.5%, root fs 30%' ('memory unknown' for a share the node does not report; 'no usage reported' when the node is not online). For the detail line; compare memory_pct and disk_pct instead |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_proxmox_storage

Check Proxmox VE storage: whether each storage is available on its nodes and how full it is.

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

**Jump to section:**

* [Sample Commands](#check_proxmox_storage_samples)
* [Data sources and privileges](#check_proxmox_storage_sources)
* [Command-line Arguments](#check_proxmox_storage_options)
* [Filter keywords](#check_proxmox_storage_filter_keys)


<a id="check_proxmox_storage_samples"></a>
#### Sample Commands

The output below was captured from the agent running these commands against
the fake Proxmox VE API of the integration suite
(`tests/checkproxmox-commands.test.ts`). Its cluster `prod` has three nodes,
each with a node-local `local` directory storage (pve2's is 85% full), and a
Ceph RBD storage `ceph-vm` shared by all three. pve3 is online in the first
samples and offline in the second.

**Every node's storage, default thresholds (`node = *`):**

```
check_proxmox_storage
WARNING: pve2/local: available, 85% used|'ceph-vm used'=4000000000000B 'ceph-vm used pct'=40%;80;90 'pve1/local used'=20000000000B 'pve1/local used pct'=20%;80;90 'pve2/local used'=85000000000B 'pve2/local used pct'=85%;80;90 'pve3/local used'=20000000000B 'pve3/local used pct'=20%;80;90
```

`ceph-vm` is one row, not three: a shared storage is the same space whichever
node reports it.

**The same with pve3 offline:**

```
check_proxmox_storage "detail-syntax=%(label): %(state) (unavailable on %(unavailable_on))"
WARNING: ceph-vm: unknown (unavailable on pve3), pve2/local: available (unavailable on ), pve3/local: unknown (unavailable on pve3)|'ceph-vm used'=4000000000000B 'ceph-vm used pct'=40%;80;90 'pve1/local used'=20000000000B 'pve1/local used pct'=20%;80;90 'pve2/local used'=85000000000B 'pve2/local used pct'=85%;80;90
```

**One node's storage (`node = pve1`, or empty on the node pve1 itself):**

```
check_proxmox_storage
OK: All 2 storage(s) are ok|'ceph-vm used'=4000000000000B 'ceph-vm used pct'=40%;80;90 'pve1/local used'=20000000000B 'pve1/local used pct'=20%;80;90
```

**Free space thresholds with units on node-local storage only:**

```
check_proxmox_storage "filter=shared = 0" "warning=free < 50G" "critical=free < 10G" "detail-syntax=%(label) (%(type)): %(free) free of %(size)"
WARNING: pve2/local (dir): 15000000000 free of 100000000000|'pve1/local free'=80000000000B;53687091200;10737418240 'pve1/local used'=20000000000B 'pve1/local used pct'=20% 'pve2/local free'=15000000000B;53687091200;10737418240 'pve2/local used'=85000000000B 'pve2/local used pct'=85% 'pve3/local free'=80000000000B;53687091200;10737418240 'pve3/local used'=20000000000B 'pve3/local used pct'=20%
```

**The storage that holds backups, listed:**

```
check_proxmox_storage "filter=content like 'backup'" "top-syntax=${status}: ${list}" "detail-syntax=%(label) %(used_pct)% used, on %(node)"
WARNING: pve1/local 20% used, on pve1, pve2/local 85% used, on pve2, pve3/local 20% used, on pve3|'pve1/local used'=20000000000B 'pve1/local used pct'=20%;80;90 'pve2/local used'=85000000000B 'pve2/local used pct'=85%;80;90 'pve3/local used'=20000000000B 'pve3/local used pct'=20%;80;90
```



<a id="check_proxmox_storage_sources"></a>
#### Data sources and privileges

| Source                                                                                       | Provides                                                                                                                      | Privilege        | Requires                                                                                                                                                                                                                                                                                                                                                                              | Notes  |
|----------------------------------------------------------------------------------------------|-------------------------------------------------------------------------------------------------------------------------------|------------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------|
| Proxmox VE API `GET /api2/json/cluster/resources?type=storage`, over HTTPS with an API token | one entry per storage per node - name, node, plugin type, content types, shared flag, status, used and total bytes            | *not determined* | Network reachability of at least one node's pveproxy (port 8006) over HTTPS (built with OpenSSL)<br>`token id` plus `token secret` or `token file` under `/settings/proxmox`<br>Read access, for the agent account, to the `token file` and `ca` it is configured with<br>A Proxmox VE API token that may audit the storage (`Datastore.Audit`; the PVEAuditor role on `/` covers it) | note 1 |
| Proxmox VE API `GET /api2/json/cluster/status`                                               | the cluster's node names and which node answered, to resolve an empty or named `node` setting (not requested when `node = *`) | *not determined* | Read access to `/` for the API token (the PVEAuditor role covers it)                                                                                                                                                                                                                                                                                                                  | note 2 |

1. The API urls and the token come only from settings; no check argument selects the server or the token. The API filters the list by the token's permissions, so storage the token may not see is simply absent. *Without it:* No token configured is UNKNOWN naming what to set; every url unreachable is UNKNOWN naming each url and its reason; HTTP 401 is UNKNOWN naming the token setting, HTTP 403 is UNKNOWN naming the role to grant; a token that sees no storage gets UNKNOWN "No storage found".
2. *Without it:* HTTP 403 is UNKNOWN naming the role to grant; a `node` the cluster does not know is UNKNOWN listing the cluster's nodes.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_proxmox_storage_options"></a>
#### Command-line Arguments

        
| Option                                    | Default Value | Description                                                                                                                            |
|-------------------------------------------|---------------|----------------------------------------------------------------------------------------------------------------------------------------|
| [timeout](#check_proxmox_storage_timeout) | 10            | Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number. |



<h5 id="check_proxmox_storage_timeout">timeout:</h5>

Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number.

*Default Value:* `10`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                                | Default Value                             |
|-----------------------------------------------------------------------------------------------------------------------|-------------------------------------------|
| <a id="check_proxmox_storage_filter"></a>[filter](../common-options.md#filter)                                        |                                           |
| <a id="check_proxmox_storage_warning"></a>[warning](../common-options.md#warning)                                     | used_pct > 80 or state != 'available'     |
| <a id="check_proxmox_storage_warn"></a>[warn](../common-options.md#warn)                                              |                                           |
| <a id="check_proxmox_storage_critical"></a>[critical](../common-options.md#critical)                                  | used_pct > 90                             |
| <a id="check_proxmox_storage_crit"></a>[crit](../common-options.md#crit)                                              |                                           |
| <a id="check_proxmox_storage_ok"></a>[ok](../common-options.md#ok)                                                    |                                           |
| <a id="check_proxmox_storage_debug"></a>[debug](../common-options.md#debug)                                           | false                                     |
| <a id="check_proxmox_storage_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                     |
| <a id="check_proxmox_storage_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                   |
| <a id="check_proxmox_storage_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                           |
| <a id="check_proxmox_storage_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                     |
| <a id="check_proxmox_storage_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                         |
| <a id="check_proxmox_storage_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                |
| <a id="check_proxmox_storage_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) storage(s) are ok |
| <a id="check_proxmox_storage_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No storage found               |
| <a id="check_proxmox_storage_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${label}: ${state}, ${usage}              |
| <a id="check_proxmox_storage_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${label}                                  |
| <a id="check_proxmox_storage_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                     |
| <a id="check_proxmox_storage_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                           |
| <a id="check_proxmox_storage_c"></a>[c](../common-options.md#c)                                                       |                                           |
| <a id="check_proxmox_storage_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                           |
| <a id="check_proxmox_storage_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                        |
| <a id="check_proxmox_storage_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                           |
| <a id="check_proxmox_storage_w"></a>[w](../common-options.md#w)                                                       |                                           |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_proxmox_storage_filter_keys"></a>
#### Filter keywords

| Option         | Description                                                                                                                                                                                 |
|----------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| content        | Content types the storage holds, comma separated: images, rootdir, iso, vztmpl, backup, snippets, ...                                                                                       |
| free           | Free space, in bytes (unknown when no node in scope has the storage available; thresholds take units)                                                                                       |
| free_pct       | Free space, in % of the size (unknown when no node in scope has the storage available, or it reports no size)                                                                               |
| label          | What the check calls the row: node/storage for a node-local storage (local exists on every node), the storage name for a shared one                                                         |
| node           | Node the storage is on; for a shared storage the nodes in scope that report it, comma separated                                                                                             |
| nodes          | Number of nodes in scope that report the storage (1 for a node-local storage)                                                                                                               |
| shared         | True for a storage every node reaches (NFS, Ceph, ...)                                                                                                                                      |
| size           | Size of the storage, in bytes (unknown when no node in scope has it available; thresholds take units)                                                                                       |
| state          | available when every node in scope that reports the storage has it available; otherwise the status another node gave (unknown when that node is offline or the storage is not active there) |
| storage        | Storage name, as configured in Datacenter > Storage (storage.cfg)                                                                                                                           |
| type           | Storage type (the API's plugintype): dir, lvm, lvmthin, zfspool, nfs, cifs, rbd, cephfs, pbs, ...                                                                                           |
| unavailable_on | Nodes that report the storage but do not have it available, comma separated; empty when it is available everywhere                                                                          |
| usage          | Space in use as text, e.g. '85% used', or 'usage unknown'. For the detail line; compare used_pct instead                                                                                    |
| used           | Space in use, in bytes (unknown when no node in scope has the storage available); thresholds take units, e.g. used > 500G                                                                   |
| used_pct       | Space in use, in % of the size (unknown when no node in scope has the storage available, or it reports no size)                                                                             |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_proxmox_vms

Check the state of Proxmox VE guests (QEMU VMs and LXC containers): power state, HA state, locks, CPU and memory.

#### About `check_proxmox_vms`

`check_proxmox_vms` reports one row per guest - QEMU virtual machine (`type`
`qemu`) or LXC container (`type` `lxc`) - from
`GET /api2/json/cluster/resources?type=vm`, the same list the web interface's
resource tree shows. It is a filter check: every keyword can be used in
`filter`, `warning`, `critical` and the syntax options.

Which nodes' guests take part is the `node` setting under
`[/settings/proxmox]`, not a check argument:

| `node`        | Guests checked                                                                                      |
|---------------|------------------------------------------------------------------------------------------------------|
| empty (default) | This host's, when the agent runs on a node of the cluster (matched on the short host name); otherwise every node's |
| `*`           | Every node's                                                                                         |
| `pve1, pve2`  | Those nodes'; a name the cluster does not know is UNKNOWN, so a typo does not turn into an empty, green check |

Resolving an empty or named `node` costs one extra request
(`GET /cluster/status`); `*` does not.

#### Default thresholds, and why they are conservative

The resource list says what a guest is doing, not what it should be doing:
whether a guest is meant to run (its `onboot` flag) lives in each guest's own
configuration, and how long a lock has been held is not in the answer at all.
So the defaults only flag what is wrong whatever the operator intended:

| Default  | Expression                                                                 | Why |
|----------|-----------------------------------------------------------------------------|-----|
| filter   | `template = 0 or required = 1`                                              | Templates never run, so they are left out - unless named in `vm=`. |
| warning  | `state = 'unknown' or ha_state = 'fence' or ha_state = 'recovery'`         | `unknown`: the guest's node is offline, so nobody knows. `fence`/`recovery`: the HA manager is moving it off a failed node. |
| critical | `state = 'missing' or ha_state = 'error' or (required = 1 and state != 'running')` | The HA manager gave up on the guest (`error`); or a guest named in `vm=` is missing or not running. |

Not flagged by default:

- **A stopped guest**, unless it is named in `vm=`. Plenty of guests are
  stopped on purpose. Name the ones that must run (`vm=web01 vm=db01`), or
  add your own rule, e.g. `critical=state != 'running' and tags like 'prod'`.
- **A lock** (`backup`, `migrate`, `snapshot`, ...). Backups lock every guest
  nightly, and the answer does not say since when. `warning=lock != ''` is
  there for the setups that want it.
- **An HA-managed guest that is stopped while HA wants it started**
  (`ha_state = 'started' and state = 'stopped'`): it is usually being
  recovered, which the warning above already covers. Add it as a rule if
  you want it on its own.

With no guest in scope the check is OK (`No guests found`): a node whose
guests have all been migrated away is a valid state.

#### Guests that must exist: `vm=`

`vm=` names a guest by name or by VMID and is repeatable. Only the named
guests take part, and they are looked up across the **whole cluster**,
whatever `node` says, so a guest that HA or an operator migrated to another
node is still found rather than reported missing. A name the API does not
return gets `state` `missing` (critical by default); a named guest that is not
`running` is critical by default (`required` is 1 for the named guests).

The default filter keeps a named template (naming one is asking about it).
A `filter=` of your own applies to the named guests too, and a named guest -
found or missing - that it drops cannot be reported on, so the check refuses
rather than answer `OK: No guests found`:

```
The filter excludes a guest named in vm= (dns), so the check cannot report on it: widen `filter` or drop the name from vm=
```

That is UNKNOWN. Keep `required = 1` in your filter
(`filter=node = 'pve1' or required = 1`) or name only guests it keeps.

A guest the token is not allowed to see is not returned at all - the API
filters the list by permission rather than refusing it - so it shows up as
`missing`, and a token without `VM.Audit` sees an empty list. Grant the
PVEAuditor role on `/` (see `check_proxmox`) to see every guest.

#### Notes on the values

- `cpu` is the share of the guest's allocated vCPUs in use, as a percentage
  rounded to two decimals (100 = every vCPU busy); the API reports it as a
  fraction.
- A stopped guest uses nothing: its `cpu`, `memory` and `uptime` are a real 0.
  A guest whose node is offline (`state` `unknown`) and a `vm=` name the API
  did not return (`missing`) have no usage at all: `cpu`, `memory`,
  `memory_pct`, `disk` and `uptime` read `unknown`, match no threshold in
  either direction, and emit no performance data; the state is what flags
  them. `memory_max` and `disk_max` read `unknown` when the API does not
  report them.
- `memory` is the guest's memory use as the API reports it (`mem`);
  `memory_pct` is `memory` over `memory_max`. `memory`, `memory_max`, `disk`
  and `disk_max` take size units in thresholds (`memory > 4G`).
- `disk` is reported for containers; the API reports 0 for a VM.
- `tags` are as the API gives them, separated by `;`: match one with
  `tags like 'prod'`.
- `cpu` and `memory` are always emitted as performance data, per guest that
  reports usage; other keywords are when a threshold names them.

**Jump to section:**

* [Sample Commands](#check_proxmox_vms_samples)
* [Data sources and privileges](#check_proxmox_vms_sources)
* [Command-line Arguments](#check_proxmox_vms_options)
* [Filter keywords](#check_proxmox_vms_filter_keys)


<a id="check_proxmox_vms_samples"></a>
#### Sample Commands

The output below was captured from the agent running these commands against
the fake Proxmox VE API of the integration suite
(`tests/checkproxmox-commands.test.ts`). Its cluster `prod` has three nodes;
pve1 runs `web01`, `files` (locked by a backup) and the stopped `db01` plus a
template, pve2 runs the container `dns` and the stopped, HA-managed container
`mail` whose HA state is `error`, and pve3 is offline with `legacy` on it.

**Every node's guests, default thresholds (`node = *`):**

```
check_proxmox_vms
CRITICAL: mail: stopped, legacy: unknown|'web01 cpu'=25.12% 'web01 memory'=4294967296B 'db01 cpu'=0% 'db01 memory'=0B 'files cpu'=3.12% 'files memory'=1073741824B 'dns cpu'=0.20999% 'dns memory'=104857600B 'mail cpu'=0% 'mail memory'=0B
```

The stopped `db01` and the locked `files` are not flagged, and the template is
filtered out (see the description).

**One node's guests (`node = pve1`, or empty on the node pve1 itself):**

```
check_proxmox_vms
OK: All 3 guest(s) are ok|'web01 cpu'=25.12% 'web01 memory'=4294967296B 'db01 cpu'=0% 'db01 memory'=0B 'files cpu'=3.12% 'files memory'=1073741824B
```

**Guests that must exist and run:**

```
check_proxmox_vms vm=web01 vm=db01 vm=ghost
CRITICAL: db01: stopped, ghost: missing|'web01 cpu'=25.12% 'web01 memory'=4294967296B 'db01 cpu'=0% 'db01 memory'=0B
```

**CPU and memory thresholds with a custom detail line:**

```
check_proxmox_vms "filter=node = 'pve1' and template = 0" "warning=cpu > 20" "critical=memory_pct > 90" "detail-syntax=%(vm) (%(type) %(vmid)): %(state), cpu %(cpu)% of %(vcpus) vCPUs, memory %(memory_pct)%" "top-syntax=${status}: ${list}"
WARNING: web01 (qemu 100): running, cpu 25.12% of 4 vCPUs, memory 50%, db01 (qemu 101): stopped, cpu 0% of 8 vCPUs, memory 0%, files (qemu 102): running, cpu 3.12% of 2 vCPUs, memory 25%|'web01 cpu'=25.12%;20 'web01 memory'=4294967296B 'web01 memory pct'=50%;;90 'db01 cpu'=0%;20 'db01 memory'=0B 'db01 memory pct'=0%;;90 'files cpu'=3.12%;20 'files memory'=1073741824B 'files memory pct'=25%;;90
```

**A `node` setting naming a node the cluster does not have (UNKNOWN):**

```
check_proxmox_vms
Invalid `node` under [/settings/proxmox]: 'pve9' is not a node of this cluster (nodes: pve1, pve2, pve3). Leave it empty for this host (or every node when the agent is not on one), or use * for every node
```



<a id="check_proxmox_vms_sources"></a>
#### Data sources and privileges

| Source                                                                                  | Provides                                                                                                                                                 | Privilege        | Requires                                                                                                                                                                                                                                                                                                                                                                      | Notes  |
|-----------------------------------------------------------------------------------------|----------------------------------------------------------------------------------------------------------------------------------------------------------|------------------|-------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------|
| Proxmox VE API `GET /api2/json/cluster/resources?type=vm`, over HTTPS with an API token | one row per QEMU VM and LXC container - name, VMID, type, node, status, lock, HA state, template flag, tags, pool, CPU, vCPUs, memory, disk size, uptime | *not determined* | Network reachability of at least one node's pveproxy (port 8006) over HTTPS (built with OpenSSL)<br>`token id` plus `token secret` or `token file` under `/settings/proxmox`<br>Read access, for the agent account, to the `token file` and `ca` it is configured with<br>A Proxmox VE API token that may audit the guests (`VM.Audit`; the PVEAuditor role on `/` covers it) | note 1 |
| Proxmox VE API `GET /api2/json/cluster/status`                                          | the cluster's node names, to resolve an empty or named `node` setting (not requested when `node = *` or with `vm=`)                                      | *not determined* | Read access to `/` for the API token (the PVEAuditor role covers it)                                                                                                                                                                                                                                                                                                          | note 2 |

1. The API urls and the token come only from settings; no check argument selects the server or the token. The API filters the list by the token's permissions, so a guest the token may not see is simply absent (and reported `missing` when named in `vm=`). *Without it:* No token configured is UNKNOWN naming what to set; every url unreachable is UNKNOWN naming each url and its reason; HTTP 401 is UNKNOWN naming the token setting, HTTP 403 is UNKNOWN naming the role to grant.
2. *Without it:* HTTP 403 is UNKNOWN naming the role to grant; a `node` the cluster does not know is UNKNOWN listing the cluster's nodes.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_proxmox_vms_options"></a>
#### Command-line Arguments

<a id="check_proxmox_vms_vm"></a>

        
        
| Option                                | Default Value | Description                                                                                                                                                                                                                                                                                                                                       |
|---------------------------------------|---------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| vm                                    |               | Name or VMID of a guest that must exist (repeatable). Only the named guests take part in the check, looked up across the whole cluster whatever the `node` setting says (so a migrated guest is still found); a name the API does not return gets state 'missing', and a named guest that is not running is critical with the default thresholds. |
| [timeout](#check_proxmox_vms_timeout) | 10            | Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number.                                                                                                                                                                                                            |



<h5 id="check_proxmox_vms_timeout">timeout:</h5>

Timeout in seconds for each network step of an API request (connect, TLS handshake, each read), per endpoint tried. A positive number.

*Default Value:* `10`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                            | Default Value                                                                    |
|-------------------------------------------------------------------------------------------------------------------|----------------------------------------------------------------------------------|
| <a id="check_proxmox_vms_filter"></a>[filter](../common-options.md#filter)                                        | template = 0 or required = 1                                                     |
| <a id="check_proxmox_vms_warning"></a>[warning](../common-options.md#warning)                                     | state = 'unknown' or ha_state = 'fence' or ha_state = 'recovery'                 |
| <a id="check_proxmox_vms_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                  |
| <a id="check_proxmox_vms_critical"></a>[critical](../common-options.md#critical)                                  | state = 'missing' or ha_state = 'error' or (required = 1 and state != 'running') |
| <a id="check_proxmox_vms_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                  |
| <a id="check_proxmox_vms_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                  |
| <a id="check_proxmox_vms_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                            |
| <a id="check_proxmox_vms_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                            |
| <a id="check_proxmox_vms_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                                                               |
| <a id="check_proxmox_vms_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                  |
| <a id="check_proxmox_vms_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                            |
| <a id="check_proxmox_vms_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                |
| <a id="check_proxmox_vms_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                                                       |
| <a id="check_proxmox_vms_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) guest(s) are ok                                          |
| <a id="check_proxmox_vms_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No guests found                                                       |
| <a id="check_proxmox_vms_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${vm}: ${state}                                                                  |
| <a id="check_proxmox_vms_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${vm}                                                                            |
| <a id="check_proxmox_vms_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                            |
| <a id="check_proxmox_vms_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                  |
| <a id="check_proxmox_vms_c"></a>[c](../common-options.md#c)                                                       |                                                                                  |
| <a id="check_proxmox_vms_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                  |
| <a id="check_proxmox_vms_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                               |
| <a id="check_proxmox_vms_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                  |
| <a id="check_proxmox_vms_w"></a>[w](../common-options.md#w)                                                       |                                                                                  |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_proxmox_vms_filter_keys"></a>
#### Filter keywords

| Option     | Description                                                                                                                                                                                |
|------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| cpu        | CPU in use, in % of the guest's allocated vCPUs (100 = all of them busy; 0 when stopped; unknown when its node is offline)                                                                 |
| disk       | Root disk in use, in bytes - reported for containers; the API reports 0 for a VM; unknown when its node is offline (thresholds take units)                                                 |
| disk_max   | Size of the guest's root disk, in bytes (unknown when the API does not report it; thresholds take units)                                                                                   |
| ha_state   | HA manager state of the guest (started, stopped, disabled, ignored, error, fence, freeze, migrate, relocate, recovery, ...); empty when the guest is not HA-managed                        |
| id         | Resource id as the API names it: qemu/<vmid> or lxc/<vmid>                                                                                                                                 |
| lock       | Lock held on the guest's configuration (backup, migrate, snapshot, rollback, clone, create, disk, ...); empty when unlocked                                                                |
| memory     | Memory in use, in bytes (0 when stopped; unknown when its node is offline); thresholds take units, e.g. memory > 4G                                                                        |
| memory_max | Memory allocated to the guest, in bytes (unknown when the API does not report it; thresholds take units)                                                                                   |
| memory_pct | Memory in use, in % of memory_max (unknown when either is)                                                                                                                                 |
| node       | Node the guest is on                                                                                                                                                                       |
| pool       | Resource pool the guest belongs to; empty when none                                                                                                                                        |
| required   | True when the guest was named in vm=                                                                                                                                                       |
| state      | The API's status of the guest: running or stopped; unknown when its node is offline; missing for a vm= name the API did not return (the guest does not exist, or the token may not see it) |
| tags       | Tags, as the API gives them: separated by ';'                                                                                                                                              |
| template   | True for a template                                                                                                                                                                        |
| type       | qemu for a virtual machine, lxc for a container                                                                                                                                            |
| uptime     | Seconds since the guest was started (0 when stopped; unknown when its node is offline); takes durations, e.g. uptime < 10m                                                                 |
| vcpus      | vCPUs allocated to the guest (the API's maxcpu)                                                                                                                                            |
| vm         | Guest name (the VMID when the guest has no name)                                                                                                                                           |
| vmid       | Numeric guest id (VMID)                                                                                                                                                                    |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

## Configuration

| Path / Section                                          | Description |
|---------------------------------------------------------|-------------|
| [/settings/proxmox](#/settings/proxmox)                 |             |
| [/settings/proxmox/facts](#/settings/proxmox/facts)     |             |
| [/settings/proxmox/metrics](#/settings/proxmox/metrics) |             |


### /settings/proxmox <a id="/settings/proxmox"></a>



| Key                                     | Default Value          | Description           |
|-----------------------------------------|------------------------|-----------------------|
| [ca](#certificate-authority)            | ${ca-path}             | CERTIFICATE AUTHORITY |
| [max response size](#max-response-size) | 16                     | MAX RESPONSE SIZE     |
| [metrics](#publish-metrics)             | false                  | PUBLISH METRICS       |
| [metrics interval](#metrics-interval)   | 60                     | METRICS INTERVAL      |
| [node](#node)                           |                        | NODE                  |
| [timeout](#timeout)                     | 10                     | TIMEOUT               |
| [tls version](#tls-version)             | tlsv1.2+               | TLS VERSION           |
| [token file](#api-token-secret-file)    |                        | API TOKEN SECRET FILE |
| [token id](#api-token-id)               |                        | API TOKEN ID          |
| [token secret](#api-token-secret)       |                        | API TOKEN SECRET      |
| [url](#api-url)                         | https://localhost:8006 | API URL               |
| [verify mode](#tls-peer-verify-mode)    | peer                   | TLS PEER VERIFY MODE  |


```ini
# 
[/settings/proxmox]
ca=${ca-path}
max response size=16
metrics=false
metrics interval=60
timeout=10
tls version=tlsv1.2+
url=https://localhost:8006
verify mode=peer
```

#### CERTIFICATE AUTHORITY <a id="/settings/proxmox/ca"></a>

CA bundle (a PEM file or a hashed directory) used to verify the API certificate. Left out, it is ${ca-path}: the system CA bundle (on Linux the distribution's, /etc/ssl/certs/ca-certificates.crt on Debian and Proxmox VE; on Windows the agent's export of the trusted root store), which verifies a publicly trusted (ACME) certificate but not the one Proxmox VE generates, signed by the cluster's own CA: for that, point it at /etc/pve/pve-root-ca.pem (copied from any node). An empty value trusts nothing: every connection then fails verification.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | ca                                      |
| Default value: | `${ca-path}`                            |


**Sample:**

```
[/settings/proxmox]
# CERTIFICATE AUTHORITY
ca=${ca-path}
```

#### MAX RESPONSE SIZE <a id="/settings/proxmox/max response size"></a>

Largest API response the agent will buffer, in megabytes; 0 removes the cap. A larger answer is reported as UNKNOWN naming this setting, and the next url is not tried: every node would send the same.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | max response size                       |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | `16`                                    |


**Sample:**

```
[/settings/proxmox]
# MAX RESPONSE SIZE
max response size=16
```

#### PUBLISH METRICS <a id="/settings/proxmox/metrics"></a>

Publish the \`proxmox\` metrics (cluster quorum, and the state and usage of every node, guest and storage in scope) to the agent's metrics consumers: /api/v2/metrics, /api/v2/openmetrics, the web UI and any metrics submitter. The core collects every module's metrics on every \`metrics interval\` under [/settings/core] whether or not anything reads them, so while this is on the module walks the API every \`metrics interval\` below, on a thread of its own, for as long as the agent runs. Nothing is polled while this is off.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | metrics                                 |
| Default value: | `false`                                 |


**Sample:**

```
[/settings/proxmox]
# PUBLISH METRICS
metrics=false
```

#### METRICS INTERVAL <a id="/settings/proxmox/metrics interval"></a>

Seconds between two walks of the API for the \`proxmox\` metrics (five GETs: /version, /cluster/status and /cluster/resources for the nodes, guests and storage), while \`metrics\` is on. At least 10. The metrics publish the last walk; when walks fail they keep publishing it for up to three intervals, then only \`proxmox.up\` (0) and \`proxmox.last_success_age\`.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | metrics interval                        |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | `60`                                    |


**Sample:**

```
[/settings/proxmox]
# METRICS INTERVAL
metrics interval=60
```

#### NODE <a id="/settings/proxmox/node"></a>

Which nodes' guests the checks look at. Empty: this host when it is one of the cluster's nodes (an agent on a PVE node watches its own guests), otherwise every node. * for every node, or a comma separated list of node names.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | node                                    |
| Default value: | _N/A_                                   |


**Sample:**

```
[/settings/proxmox]
# NODE
node=
```

#### TIMEOUT <a id="/settings/proxmox/timeout"></a>

Timeout in seconds for each network step of an API request: the connect, the TLS handshake and each read. A node that is down costs up to this much before the next url is tried. Must be positive: the checks refuse 0 or less rather than wait forever.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | timeout                                 |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | `10`                                    |


**Sample:**

```
[/settings/proxmox]
# TIMEOUT
timeout=10
```

#### TLS VERSION <a id="/settings/proxmox/tls version"></a>

Minimum TLS protocol version accepted: tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+ (the default: TLS 1.2 and 1.3), tlsv1.3.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | tls version                             |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | `tlsv1.2+`                              |


**Sample:**

```
[/settings/proxmox]
# TLS VERSION
tls version=tlsv1.2+
```

#### API TOKEN SECRET FILE <a id="/settings/proxmox/token file"></a>

Path to a file holding only the token secret, read at check time so a rotated secret works without a reload. Takes precedence over \`token secret\`.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | token file                              |
| Default value: | _N/A_                                   |


**Sample:**

```
[/settings/proxmox]
# API TOKEN SECRET FILE
token file=
```

#### API TOKEN ID <a id="/settings/proxmox/token id"></a>

The API token to authenticate with, as user@realm!tokenid (e.g. nscp@pve!monitoring) - what \`pveum user token add\` prints as full-tokenid. Read-only access is enough: the PVEAuditor role on /.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | token id                                |
| Default value: | _N/A_                                   |


**Sample:**

```
[/settings/proxmox]
# API TOKEN ID
token id=
```

#### API TOKEN SECRET <a id="/settings/proxmox/token secret"></a>

The secret of the API token (the UUID \`pveum user token add\` prints once). Prefer \`token file\` to keep it out of the configuration.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | token secret                            |
| Default value: | _N/A_                                   |


**Sample:**

```
[/settings/proxmox]
# API TOKEN SECRET
token secret=
```

#### API URL <a id="/settings/proxmox/url"></a>

The Proxmox VE API, e.g. https://pve1.example.com:8006. Give several, comma separated, and they are tried in order until one answers: every node of a cluster serves the whole cluster's API, so an agent watching a cluster from outside does not go blind when one node is down. https only (port 8006 unless given). Which server the agent talks to is an operator decision: a check request cannot choose another one.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | url                                     |
| Default value: | `https://localhost:8006`                |


**Sample:**

```
[/settings/proxmox]
# API URL
url=https://localhost:8006
```

#### TLS PEER VERIFY MODE <a id="/settings/proxmox/verify mode"></a>

Comma separated list of options: none, peer (or certificate), peer-cert, fail-if-no-cert (or fail-if-no-peer-cert, client-certificate). The default verifies the certificate chain and the host name; none disables verification and sends the API token to an unverified peer.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/proxmox](#/settings/proxmox) |
| Key:           | verify mode                             |
| Default value: | `peer`                                  |


**Sample:**

```
[/settings/proxmox]
# TLS PEER VERIFY MODE
verify mode=peer
```

### /settings/proxmox/facts <a id="/settings/proxmox/facts"></a>



| Key                                               | Default Value | Description                |
|---------------------------------------------------|---------------|----------------------------|
| [proxmox](#proxmox-ve-facts)                      | false         | PROXMOX VE FACTS           |
| [proxmox.containers](#proxmox-ve-container-facts) | false         | PROXMOX VE CONTAINER FACTS |
| [proxmox.vms](#proxmox-ve-vm-facts)               | false         | PROXMOX VE VM FACTS        |


```ini
# 
[/settings/proxmox/facts]
proxmox=false
proxmox.containers=false
proxmox.vms=false
```

#### PROXMOX VE FACTS <a id="/settings/proxmox/facts/proxmox"></a>

Collect the cluster record of the \`proxmox\` fact set: the Proxmox VE version and release, whether the node is clustered, the cluster name and the nodes in scope (the \`node\` setting). Not quorum or which nodes are online: that is monitoring, and it lives in check_proxmox. One GET /version and one GET /cluster/status per facts round, to the configured urls with the configured token. Nothing is collected while this is off.


| Key            | Description                                         |
|----------------|-----------------------------------------------------|
| Path:          | [/settings/proxmox/facts](#/settings/proxmox/facts) |
| Key:           | proxmox                                             |
| Default value: | `false`                                             |


**Sample:**

```
[/settings/proxmox/facts]
# PROXMOX VE FACTS
proxmox=false
```

#### PROXMOX VE CONTAINER FACTS <a id="/settings/proxmox/facts/proxmox.containers"></a>

Collect the \`proxmox.containers\` fact set: one record per LXC container on the nodes in scope, with the same fields and record id as \`proxmox.vms\`. Nothing is collected while this is off.


| Key            | Description                                         |
|----------------|-----------------------------------------------------|
| Path:          | [/settings/proxmox/facts](#/settings/proxmox/facts) |
| Key:           | proxmox.containers                                  |
| Default value: | `false`                                             |


**Sample:**

```
[/settings/proxmox/facts]
# PROXMOX VE CONTAINER FACTS
proxmox.containers=false
```

#### PROXMOX VE VM FACTS <a id="/settings/proxmox/facts/proxmox.vms"></a>

Collect the \`proxmox.vms\` fact set: one record per QEMU virtual machine on the nodes in scope (the \`node\` setting), templates included - its name (the record id, the same value check_proxmox_vms calls \`vm\`; the VMID is appended when several guests share a name, and to a guest named exactly like such an id, until every id is unique), VMID, node, vCPUs, memory and disk size, tags, pool, whether it is a template or HA-managed, and its SMBIOS UUID (\`smbios_uuid\`, the key that joins the record to the agent running inside the guest). Not its state, uptime, load, lock or HA state: that is monitoring, and it lives in check_proxmox_vms. One GET /cluster/resources?type=vm per facts round (shared with \`proxmox.containers\`), plus GET /cluster/status unless \`node\` is *, plus GET /nodes/{node}/qemu/{vmid}/config for the UUID: at most 32 per round, each VM read once a day (and on a manual refresh), never for a template or a guest on an offline node. The inventory is sent to the fleet server when one is configured. Nothing is collected while this is off.


| Key            | Description                                         |
|----------------|-----------------------------------------------------|
| Path:          | [/settings/proxmox/facts](#/settings/proxmox/facts) |
| Key:           | proxmox.vms                                         |
| Default value: | `false`                                             |


**Sample:**

```
[/settings/proxmox/facts]
# PROXMOX VE VM FACTS
proxmox.vms=false
```

### /settings/proxmox/metrics <a id="/settings/proxmox/metrics"></a>



| Key                         | Default Value | Description     |
|-----------------------------|---------------|-----------------|
| [cluster](#cluster-metrics) |               | CLUSTER METRICS |
| [default](#metrics-level)   | full          | Metrics level   |
| [guest](#guest-metrics)     |               | GUEST METRICS   |
| [node](#node-metrics)       |               | NODE METRICS    |
| [storage](#storage-metrics) |               | STORAGE METRICS |


```ini
# 
[/settings/proxmox/metrics]
default=full
```

#### CLUSTER METRICS <a id="/settings/proxmox/metrics/cluster"></a>

Level for proxmox.cluster: quorum, node counts, the version and the guest counts per type. The section is already the cluster as a whole, so summary publishes it in full. Empty (the default) inherits 'default'.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/proxmox/metrics](#/settings/proxmox/metrics) |
| Key:           | cluster                                                 |
| Default value: | _N/A_                                                   |


**Sample:**

```
[/settings/proxmox/metrics]
# CLUSTER METRICS
cluster=
```

#### Metrics level <a id="/settings/proxmox/metrics/default"></a>

How much of this module's metrics to publish (on /api/v2/metrics, /api/v2/openmetrics, the web UI dashboard and every metrics consumer): full (the default) publishes everything; summary keeps each section's totals and drops its per-instance samples (per node, per guest), and is a strict subset of full - no key moves; off publishes nothing. The other keys in this section override it for one section, and an empty one inherits it. Also accepted: true, on, yes, 1 (full) and false, no, 0 (off). Only what is published changes: collectors keep running and checks see the same data. Applies while \`metrics\` under [/settings/proxmox] is on; the API is walked at every level, off included, so to stop the walks turn \`metrics\` off.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/proxmox/metrics](#/settings/proxmox/metrics) |
| Key:           | default                                                 |
| Default value: | `full`                                                  |


**Sample:**

```
[/settings/proxmox/metrics]
# Metrics level
default=full
```

#### GUEST METRICS <a id="/settings/proxmox/metrics/guest"></a>

Level for proxmox.guest, one set of rows per VM and container in scope, plus proxmox.guest.total.{vcpus,memory_max,disk_max,memory_used}: what is allocated to every guest in scope, templates excluded and those past the 2500 published one by one included, and the memory the guests that report usage use. No state, running, cpu or uptime total. The total is published at full and at summary; summary keeps only it and drops the per-guest rows. Empty (the default) inherits 'default'.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/proxmox/metrics](#/settings/proxmox/metrics) |
| Key:           | guest                                                   |
| Default value: | _N/A_                                                   |


**Sample:**

```
[/settings/proxmox/metrics]
# GUEST METRICS
guest=
```

#### NODE METRICS <a id="/settings/proxmox/metrics/node"></a>

Level for proxmox.node, one set of rows per node in scope, plus proxmox.node.total.{cpus,cpu,memory_used,memory_total,rootfs_used,rootfs_total}: the nodes added up, each family over the nodes that publish it (cpus over every node that reports a count, the rest over the online nodes, which are the ones that report usage), with cpu recomputed as the busy share of those nodes' CPUs. Every node's root file system is its own, so nothing is counted twice. No online or uptime total. The total is published at full and at summary; summary keeps only it and drops the per-node rows. It is left out when a node is itself named total. Empty (the default) inherits 'default'.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/proxmox/metrics](#/settings/proxmox/metrics) |
| Key:           | node                                                    |
| Default value: | _N/A_                                                   |


**Sample:**

```
[/settings/proxmox/metrics]
# NODE METRICS
node=
```

#### STORAGE METRICS <a id="/settings/proxmox/metrics/storage"></a>

Level for proxmox.storage, one set of rows per storage (a shared one once, a node-local one per node). There is no total: two storages can be the same space (a ZFS pool behind both \`local\` and \`local-zfs\` reports its free space to each, and two storage ids can point at one export), so a sum would count it twice. Summary publishes the section in full. Empty (the default) inherits 'default'.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/proxmox/metrics](#/settings/proxmox/metrics) |
| Key:           | storage                                                 |
| Default value: | _N/A_                                                   |


**Sample:**

```
[/settings/proxmox/metrics]
# STORAGE METRICS
storage=
```
