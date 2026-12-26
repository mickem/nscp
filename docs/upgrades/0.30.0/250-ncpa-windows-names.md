---
icon: "🖥️"
modules: [CheckSystem, NCPAServer]
action: conditional
---
**check_process on Windows names System and Registry, and the NCPA server answers as NCPA does on Windows.** A process with no image file - `System` (pid 4), `Registry`, `Memory Compression`, `Secure System` - has no path for the agent to read, whatever its rights, and `check_process` listed it with an empty name. It is now named from the system's process snapshot, as Task Manager names it, and so is the process of another account when the agent is not elevated. A new option, `scan-idle=true`, also lists the System Idle Process (pid 0); without it `check_process` leaves pid 0 out, as before.

The NCPA server's Windows nodes now match a real NCPA agent in four places. `processes` lists the System Idle Process and names System and Registry, so a count over every process is one higher than before. A disk's `device_name` is its drive (`C:\`), not the volume label. `system/machine` is `AMD64` (`ARM64` on ARM), not `x86_64`, and on 64-bit ARM Linux it is `aarch64`.

A filter that matched these processes by their empty name (`exe = ''`) no longer matches them: match `pid` or the name. A check that counts every process over the NCPA server on Windows counts one more.
