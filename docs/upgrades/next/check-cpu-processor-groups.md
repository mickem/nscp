---
icon: "🧮"
modules: [CheckSystem]
action: conditional
---
**check_cpu reads every CPU on a Windows host with more than 64 of them.** Only on hosts with more than one processor group, which Windows makes when a host has more than 64 logical CPUs. The native CPU reader only sees one group, so on those hosts check_cpu reported the wrong load, sometimes negative billions of percent (#780). The agent now reads CPU load from the PDH counters there, as if `use pdh for cpu` were set, and logs once why. It does not when `disable` lists `cpu` (check_cpu keeps refusing) or `pdh` (the agent logs that check_cpu only sees one group). If the PDH counters give no data, check_cpu falls back to the old reader.

On such a host:

- `warmup-state` is refused, as it already was with `use pdh for cpu`.
- With `cores=true` the cores are named by their number (`0`, `1`, ...), not `core 0`, as with `use pdh for cpu`.

The CPUs are now numbered across groups, so a second group's CPUs continue after the first's. This also applies with `use pdh for cpu` set. Before, each group counted from 0, and the second group's CPUs overwrote the first's rows. On a host with one group, nothing changes.
