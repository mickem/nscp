---
icon: "🐧"
modules: [CheckSystemUnix, NCPAServer]
action: conditional
---
**check_memory on Linux and macOS: `type=available`, and NCPA's memory/virtual measured as NCPA measures it.** `check_memory` has a fourth view, `available`: the installed memory, with what the kernel can hand out without swapping counted as free. On Linux that is `MemAvailable` from `/proc/meminfo` (on kernels older than 3.14, which do not report it, the `cached` view); on macOS it is the same as `cached`. Unlike `physical` it does not count the page cache as used, and unlike `cached` it does not count shared memory and tmpfs as free. It is not in the default set, so `check_memory` without `type=` answers as before; ask for it with `check_memory type=available`, or `type = available` in a real-time memory filter.

The NCPA server's `memory/virtual` node now uses it off Windows, as NCPA does (psutil's `available`): `percent`, `used` and `available` come from the available view and `free` from the physical one. On a Linux machine with a large page cache the Nagios XI wizard's memory check, and any check on `memory/virtual`, now reports a much lower usage than before - the same as a real NCPA agent - so a warning or critical that came from the cache clears. Windows agents are not affected.
