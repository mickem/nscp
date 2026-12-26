---
icon: "🧮"
modules: [CheckSystem]
action: conditional
---
**check_cpu reads every CPU on a Windows host with more than 64 of them.** Only on hosts with more than one processor group, which Windows makes when a host has more than 64 logical CPUs. The native CPU reader only sees one group, so on those hosts check_cpu reported the wrong load, sometimes negative billions of percent (#780). The agent now reads CPU load from the PDH counters there, as if `use pdh for cpu` were set, and logs once why. It does not when `disable` lists `cpu` (check_cpu keeps refusing) or `pdh` (the agent logs that check_cpu only sees one group). If the PDH counters give no data, check_cpu falls back to the old reader.

On such a host:

- `warmup-state` is refused, as it already was with `use pdh for cpu`.
- With `cores=true` the cores are named `core 0`, `core 1`, ..., as the native reader names them.

The CPUs are now numbered across groups, so a second group's CPUs continue after the first's. This also applies with `use pdh for cpu` set. Before, each group counted from 0, and the second group's CPUs overwrote the first's rows. On a host with one group, nothing changes.

**If you set `use pdh for cpu`, the core rows are renamed.** The PDH reader used to name the cores by their bare number (`0`, `1`, ...); it now names them `core 0`, `core 1`, ..., as the default reader always has, so the names no longer depend on which reader answered. `total` is unchanged. With `use pdh for cpu` set (or on a host with more than one processor group), check:

- filters and thresholds that name a core, such as `core = '3'`: write `core = 'core 3'`;
- perfdata labels, which change from `'3 5m load'` to `'core 3 5m load'`, and so the series a graphing tool stores them under;
- metric keys, which change from `system.cpu.3.idle` to `system.cpu.core 3.idle` on `/api/v2/metrics`, `/metrics`, Graphite and the other consumers of the key. The `core` label on `/api/v2/openmetrics` stays `core="3"`.
