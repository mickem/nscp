---
icon: "🔢"
modules: [NCPAServer]
action: conditional
---
**NCPA interface values are counters since boot, as in NCPA.** Add `-d` to a
bandwidth check that does not have it.

- **`interface/<name>`** without `-d` used to serve the bytes and packets per
  second (on Windows also the errors). It is now the total since boot, and with
  `-d` the rate, both as NCPA has them. The checks the Nagios XI wizard
  generates use `-d` and are unchanged. One without it compares its
  thresholds with a number that only grows, so add `-d`.
- **`errin` and `errout` with `-d`** are errors per second. Off Windows, `-d`
  with a threshold on them answered UNKNOWN before.
- **New nodes:** `dropin` and `dropout` on an interface, `disk/physical` with a
  disk's bytes, operations and time (Linux and macOS; empty on Windows), and
  `memory/swap/swapped_in` and `swapped_out` (Linux and macOS). A walk
  (`check_ncpa.py -l`) shows them too.
- **A walk with `-d`** compared `used` and the like of one volume with that of
  another, and `virtual` memory with `swap`. Each value now has its own change.

`disk/physical` and the swap counters are answered by `check_disk_io` and
`check_swap_io`, so `CheckDisk` and `CheckSystem` have to be enabled, as
`nscp ncpa install` leaves them.
