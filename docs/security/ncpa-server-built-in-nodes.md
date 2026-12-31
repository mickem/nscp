---
title: "NCPA server: the built-in nodes report host details to token holders"
fixed_in: 0.30.0
severity: "Low (requires the NCPA token and an allowed address)"
modules: [NCPAServer]
action: conditional
---
The experimental `NCPAServer` module used to answer one thing: the `plugins/`
node, which runs the queries the `plugins` setting exposes. It now also
serves NCPA's built-in `cpu/`, `memory/`, `disk/`, `interface/`,
`services/`, `processes/`, `system/` and `user/` nodes, and they are **not**
covered by the `plugins` setting. A caller that holds the
token and connects from an allowed address can read:

- the host name, operating system, kernel release (the build on Windows)
  and machine type (`system/`; all but the host name only while the `os`
  facts are collected),
- the NSClient++ version (`system/agent_version`),
- the **names of the users logged on** (`user/list`) and how many there are,
- CPU load per core, memory and swap usage, and the uptime,
- the mount points, devices and file system types of the disks and how full
  they are (`disk/`), and the network interfaces and their traffic
  (`interface/`),
- the **services** and whether each runs (`services/`),
- the **processes**: their names, paths, ids and, off Windows, the user each
  runs as and its **full command line** (`processes/`). A command line can
  hold what was passed on it - a password given as an argument, for one.

  Off Windows, a local user can also put entries of their choosing in that
  list: the list is read as records split on the ASCII record and unit
  separators, and a command line may contain both, so a process started with
  them in its arguments can add rows for processes that do not exist (any
  user name, path and id). A `processes` check is not affected: its status and
  the count it prints are `check_process`'s own. Treat the walked list as
  information, not proof that a process runs as a given user.

This is what a real NCPA agent reports to the same caller, and it is read-only:
the nodes run no command and take no arguments (`services/` and `processes/`
take a name to filter by, nothing else). The access controls are the
ones the listener already had - the token (hashed at rest, rate limited),
`allowed hosts`, and TLS that has to load - and nothing is served without
them. Installs that restricted the server to a short `plugins` list should
know that the list no longer describes everything a token holder can read.

**What to do:** nothing if the token holders are your monitoring servers.
Set `expose version = false` to answer `system/agent_version` with `hidden`.
There is no switch for the other nodes; if the user names, command lines or
host details must not reach a token holder, do not give that poller the NCPA token - use
NRPE or the REST API with a role limited to the queries it needs.
