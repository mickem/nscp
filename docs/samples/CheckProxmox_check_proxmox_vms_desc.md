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
