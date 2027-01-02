---
icon: "🧪"
modules: [CheckSystemUnix]
action: none
---
**New check: `check_pressure` tells a starved Linux host from a merely busy one
(experimental).** Nothing to do: this is a new command in `CheckSystem` on
Linux. It reports the kernel's pressure stall information: the percentage of
time at least one task (`some_*`) or every non-idle task (`full_*`) was held up
waiting for `cpu`, `memory` or `io`, over the last 10, 60 and 300 seconds.

```
check_pressure "warn=resource = 'memory' and some_avg60 > 10" "crit=resource = 'memory' and full_avg60 > 10"
```

There are no default thresholds, since how much stalling is normal depends on
the workload. It needs Linux 4.20 or later with pressure stall information
enabled; some distributions need the kernel parameter `psi=1`. Without it, and
on macOS, the check is `UNKNOWN` and says why. The same figures were already
published as the `system.pressure` metrics. See
[check_pressure](../reference/check/CheckSystem.md#check_pressure).
