---
title: "check_tasksched on Linux reports the command lines of timer services"
fixed_in: 0.29.0
severity: "Informational"
modules: [CheckTaskSched]
action: conditional
---
`check_tasksched` now runs on Linux, where it reads the system manager's
systemd timers and the services they start. Its `application`, `parameters`
and `working_directory` keywords carry each service's `ExecStart` path and
arguments, which on Windows the modern Task Scheduler API never exposed. A
caller that may run `check_tasksched` (over NRPE, REST or any other channel)
can therefore read every timer job's command line, including anything a unit
passes as an argument, such as a token or a password.

Nothing leaves the host unless a caller asks for these keywords in a syntax
option, and the same properties are readable by any local account through
`systemctl show`. The opt-in `tasks.scheduled` facts inventory publishes no
command lines.

**What to do:** if your timers pass secrets as arguments, move them to an
`EnvironmentFile=` or a credential (`LoadCredential=`), or restrict which
callers may run `check_tasksched` (for NRPE, `allow arguments = false`; for
REST, a role without the query grant).
