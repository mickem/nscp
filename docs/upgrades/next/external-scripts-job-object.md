---
icon: "⏱️"
modules: [CheckExternalScripts]
action: conditional
---
**External scripts on Windows no longer leave child processes behind.** Every
script now runs in a Windows job object together with every process it
starts. When the script exceeds its `timeout` the whole tree is ended. Before,
only the script itself was ended unless `kill tree = true`, so a PowerShell
child could run on as an orphan. Stopping the agent while a script runs now
ends it the same way, on every platform; before, the stop waited for the
script and then left it running. A check that asks for a script once the stop
has begun is answered `UNKNOWN`, "was not started: the agent is shutting
down", rather than starting one.

A script that exits normally is not affected: whatever it starts in the
background on purpose keeps running. Only check your setup if a script relies
on a child outliving a timeout or a service stop.

Windows 7, Server 2008 R2 and older are left as they were. Jobs do not nest
there, so a script inside one could not start anything that uses a job of its
own (an installer, a browser, a build tool). Scripts run without a job on
those versions, and `kill tree` still decides whether a timeout ends the
script's children; a stop ends the script only. From Windows 8 and Server 2012
on, `kill tree` no longer matters on Windows.
