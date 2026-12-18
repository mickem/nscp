#### About `check_vmware_guest`

`check_vmware_guest` reports host contention as a VMware guest sees it. A VM
whose host is overcommitted can be slow while every in-guest CPU and memory
check reads healthy: the guest does not see the time its vCPUs wait for a
physical CPU, nor the memory the host has taken back. VMware Tools exposes
those figures inside the guest through two performance counter sets, and this
check reads them:

| Counter set               | Used for                                                                          |
|---------------------------|-----------------------------------------------------------------------------------|
| `VM Processor` (`_Total`) | `cpu_stolen_*`, `cpu_load`, `cpu_effective_mhz`, `cpu_host_mhz`, `cpu_limit`, `cpu_reservation`, `cpu_shares` |
| `VM Memory`               | the `memory_*` keywords                                                           |

The guest is reported as one row (named `vmware`), so a single expression can
weigh CPU steal against ballooning.

##### Defaults

| State                                                                 | Result   |
|-----------------------------------------------------------------------|----------|
| `memory_ballooned > 0`                                                | WARNING  |
| `cpu_stolen_pct > 5`                                                  | WARNING  |
| `host_info != 'available'` (see below)                                | WARNING  |
| `memory_swapped > 0`                                                  | CRITICAL |
| `cpu_stolen_pct > 10`                                                 | CRITICAL |
| Not a VMware guest / no VMware Tools (no counter set found)            | UNKNOWN (the empty state; `empty-state=ok` for a mixed fleet) |

Any ballooning means the host is short of memory and is reclaiming it from
this guest; any host swapping means guest memory accesses can wait on the
host's disk, which is far worse.

##### CPU stolen time

`CPU stolen time` is a cumulative count of milliseconds the vCPUs were ready
to run but the host did not schedule them - the guest's view of what vCenter
calls *CPU ready*. The check reads it twice, at least one second apart, and
reports:

* `cpu_stolen_pct` - the stolen time as a share of the vCPU time that passed:
  the difference divided by the elapsed time **and by `vcpus`** (the logical
  processors the guest sees). 100 means every vCPU waited the whole second.
* `cpu_stolen_rate` - the same difference in milliseconds per second, not
  divided by the vCPU count.
* `cpu_stolen_ms` - the raw cumulative total.

The per-vCPU normalisation assumes the counter sums the vCPUs, as esxtop's
`%RDY` and vCenter's ready summation do, which is what VMware's "5% per vCPU"
guidance is expressed against. VMware does not document this for the guest
counter. If on your hosts it turns out to be per VM rather than summed, a
multi-vCPU guest's `cpu_stolen_pct` understates the steal by the vCPU count;
threshold on `cpu_stolen_rate` instead (for example `cpu_stolen_rate > 50`,
50 ms per second).

When the total goes backwards between the readings (VMware Tools restarted,
or the VM was migrated) the sample reads 0.

Because the check samples for a second, a single result is a one-second
snapshot: let the monitoring server confirm a steal alert over several
attempts before notifying.

##### `host_info`: when zeroes prove nothing

A guest can only report what the host shares with it. If the host withholds
its figures (the VMX option `tools.guestlib.enableHostInfo = "FALSE"`) the
counter sets still exist but read 0, and a row of zeroes would look like an
uncontended VM. The check tells these apart:

| `host_info` | Meaning |
|-------------|---------|
| `available` | The figures are real. |
| `hidden`    | The host processor speed, the effective VM speed and the mapped memory all read 0 - a running VM on a host that shares its figures always has some of each - so the host is taken to withhold them. |
| `partial`   | One of the two counter sets, CPU stolen time (either reading), `Memory Ballooned in MB` or `Memory Swapped in MB` did not resolve. `missing_counters` lists what is missing. |

The default warning includes `host_info != 'available'`, so neither case can
pass as healthy. On hosts where hiding the figures is deliberate, drop that
term from `warning`.

`hidden` is a heuristic: it cannot tell a host that withholds its figures from
one whose provider reports 0 for another reason. Either way the zeroes are not
evidence of health.

##### Limits

`cpu_limit` (MHz) and `memory_limit` (bytes) read `-1` when no limit is set:
vmGuestLib reports "unlimited" as `0xFFFFFFFF`, and that is translated rather
than shown as 4 PB. A limit is a common cause of a slow VM on an idle host:

```
check_vmware_guest "warn=cpu_limit >= 0 or memory_limit >= 0"
```

##### Counter names

The counter names are those the windows_exporter `vmware` collector reads.
They have not been verified against every VMware Tools release; a counter a
release does not have shows up in `missing_counters` rather than as a silent
0. Each counter is read in its own PDH query, so one missing counter does not
hide the others.

##### Privileges

The counters are read through PDH like `check_pdh`. The agent's default
LocalSystem account can read them; a service account needs to be in
*Performance Log Users*. A read that fails for lack of rights cannot be told
apart from a missing counter set, so it lands in the same empty state.
