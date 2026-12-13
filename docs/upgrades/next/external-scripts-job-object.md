---
icon: "⏱️"
modules: [CheckExternalScripts]
action: conditional
---
**External scripts on Windows no longer leave child processes behind.** Every
script now runs in a Windows job object together with every process it
starts. When the script exceeds its `timeout` the whole tree is ended. Before,
only the script itself was ended unless `kill tree = true`, so a PowerShell
child could run on as an orphan.

A script that exits normally is not affected: whatever it starts in the
background on purpose keeps running. Only check your setup if a script relies
on a child outliving a timeout. `kill tree` now only applies
where the agent cannot put a script in a job: an agent that itself runs in a
job forbidding nesting, before Windows 8.
