---
icon: "📊"
modules: [CheckSystem]
action: conditional
---
**Linux `check_hardware` emits perf data only for a complete memory
inventory.** `hardware_memory` and `hardware_modules` are now emitted only when
the module count and the memory total both come from a complete SMBIOS read
(`memory_source` `smbios`). An agent that may not read the SMBIOS table (not
root), a table that is damaged or lists no populated module, a module that does
not report its size, and the UNKNOWN results emit no perf data at all, where
0.28.0 graphed the kernel's memory-block total as `hardware_memory`. That total
is not the installed memory, and mixing the two stepped the series whenever
the agent gained or lost access to the table. If you graph `hardware_memory`
from an unprivileged Linux agent, that series stops; run the agent as root for
the SMBIOS figures, or read `memory` from `detail-syntax` instead. `help` and
argument errors are now also answered on hosts with no DMI data, and on macOS.
