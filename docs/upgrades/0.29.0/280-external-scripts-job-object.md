---
icon: "⏱️"
modules: [CheckExternalScripts]
action: conditional
---
**Stopping the agent now ends external scripts that are still running.**
Before, the stop waited for the script, gave up and left it running after the
agent was gone. A check that asks for a script once the stop has begun is
answered `UNKNOWN`, "was not started: the agent is shutting down", rather than
starting one. Only check your setup if a script relies on outliving a service
stop.

Whether the processes a script started are ended with it is decided by
`kill tree`, on a timeout and on a stop alike. It is off by default: only the
script itself is ended, and what it started runs on. With `kill tree = true`
the whole tree is ended.

On Windows 8, Server 2012 and later, `kill tree = true` now runs the script in
a Windows job object together with every process it starts, which also ends
children the earlier process-list walk missed (one whose parent had already
exited). Inside a job, a process the script starts with
`CREATE_BREAKAWAY_FROM_JOB` is refused with access denied; turn `kill tree`
off for a script that needs that. A script that exits normally is not
affected: whatever it started in the background on purpose keeps running.
Scripts without `kill tree`, and every script on Windows 7, Server 2008 R2 and
older, are started as before; on those older versions a stop ends the script
only, whatever `kill tree` says.
