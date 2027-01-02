#### About `check_pressure`

`check_pressure` reports how much of the time tasks are held up waiting for the
CPU, for memory or for I/O. It reads the kernel's pressure stall information
(PSI), one row per `resource`: `cpu`, `memory` and `io`. Load average and free
memory say how busy a host is; this says whether the work on it is suffering.

Each row has two kinds of figure, averaged over the last 10, 60 and 300 seconds:

- **`some_*`**: the percentage of time *at least one* task was stalled on the
  resource. Work is being delayed, but other tasks may still have been running.
- **`full_*`**: the percentage of time *every* non-idle task was stalled at
  once, so nothing useful got done. This is the serious one for `memory` and
  `io`.

For the whole system `full` has no meaning for the CPU: the kernel reports it as
0, and not at all before Linux 5.13, where the keyword is `unknown` and matches
no numeric threshold.

There are **no default thresholds**, because how much stalling is normal depends
on the workload: a backup server waits for its disks all night. Sustained
`full` pressure on memory is rarely normal, so it is a good first thing to alert
on. The 60 and 300 second averages suit alerting; the 10 second ones move a lot.

Name the `resource` in a threshold that is meant for one of them. Without it the
threshold applies to all three rows. The values are percentages written as plain
numbers: `some_avg60 > 10`, not `10%`.

##### Requirements

The kernel has to be 4.20 or later with PSI enabled. Some distributions build it
in but leave it off; it is then switched on with the kernel parameter `psi=1`.
Without it the check is `UNKNOWN` and says so, rather than reporting 0.

Inside a container `/proc/pressure` normally shows the host's pressure, not the
container's.

macOS has no such information and the check is always `UNKNOWN` there.

The same figures are published as the metrics
`system.pressure.<resource>.some_avg10` and so on, for graphing.
