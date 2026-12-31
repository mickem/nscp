---
title: "Discovery: two more admin-only probes list the volumes and the scheduled tasks"
fixed_in: 0.30.0
severity: "Informational"
modules: [CheckDisk, CheckTaskSched, WEBServer]
action: none
---
`nscp discovery --suggest-checks` works out its checks from what the
presence probes report, and two probes are new for it:

- **`host.volumes`** (CheckDisk) tells its caller which volumes the host
  has, with device, file system, label and size.
- **`host.tasks`** (CheckTaskSched) lists the scheduled tasks by path - the
  systemd timers by unit on Linux - with whether each is enabled or hidden.
  No actions, arguments, accounts or run results.

Both report what the `storage` and `tasks` fact sets hold, but they are not
governed by those settings: a probe answers whether or not its fact set is
enabled, so turning a fact set off does not hide the list from a caller who
holds the grant. `host.tasks` stops at the fact set's 2500 records. Over REST
they sit behind `discovery.run`, which only the built-in `full` role holds,
like the
[other probes](#discovery-a-new-admin-only-api-that-tells-its-caller-what-is-on-the-host).
They take no arguments, keep nothing and are not reachable over NRPE, NSCA or
the other check transports.

The proposed checks are built from a fixed table of commands. The only
things taken from the host are a service name, a drive and a task name, and
one with a quote, a backslash or a control character in it is left out
rather than written into a command line. The command writes nothing.

**What to do:** nothing. A custom role that was given `discovery.run` can
now read the volume and task lists too.
