---
title: "NCPA server: the built-in nodes report host details to token holders"
fixed_in: next
severity: "Low (requires the NCPA token and an allowed address)"
modules: [NCPAServer]
action: conditional
---
The experimental `NCPAServer` module used to answer one thing: the `plugins/`
node, which runs the queries the `plugins` setting exposes. It now also
serves NCPA's built-in `cpu/`, `memory/`, `system/` and `user/` nodes, and
they are **not** covered by the `plugins` setting. A caller that holds the
token and connects from an allowed address can read:

- the host name, operating system, kernel release (the build on Windows)
  and machine type (`system/`; all but the host name only while the `os`
  facts are collected),
- the NSClient++ version (`system/agent_version`),
- the **names of the users logged on** (`user/list`) and how many there are,
- CPU load per core, memory and swap usage, and the uptime.

This is what a real NCPA agent reports to the same caller, and it is read-only:
the nodes run no command and take no arguments. The access controls are the
ones the listener already had - the token (hashed at rest, rate limited),
`allowed hosts`, and TLS that has to load - and nothing is served without
them. Installs that restricted the server to a short `plugins` list should
know that the list no longer describes everything a token holder can read.

**What to do:** nothing if the token holders are your monitoring servers.
Set `expose version = false` to answer `system/agent_version` with `hidden`.
There is no switch for the other nodes; if the user names or host details
must not reach a token holder, do not give that poller the NCPA token - use
NRPE or the REST API with a role limited to the queries it needs.
