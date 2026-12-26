---
icon: "🆕 🔒"
modules: [NCPAServer, CheckSystem, CheckSystemUnix, CheckDisk, CheckSecurity]
action: conditional
---
**NCPAServer: the built-in nodes, `/testconnect/` and `nscp ncpa install`: the Nagios XI NCPA wizard works.** Only installs
that have enabled the experimental `NCPAServer` module are affected, and for them the change is that a token holder
can now read more: see the
[security notice](../security/notices.md#ncpa-server-the-built-in-nodes-report-host-details-to-token-holders).
The server used to answer the `plugins/` node only. It now also serves NCPA's own nodes `cpu/`, `memory/`, `disk/`,
`interface/`, `services/`, `processes/`, `system/` and `user/` with NCPA's check semantics (`-w`, `-c`, `-u`,
`aggregate=`, `delta`), and `/testconnect/`, the connection test the Nagios XI NCPA wizard starts with. So the stock
wizard runs against NSClient++, and the checks it or an existing NCPA service definition sends -
`check_ncpa.py -M cpu/percent -w 80 -c 90 -q 'aggregate=avg'`, `-M memory/virtual`, `-M 'disk/logical/|'`,
`-M interface/eth0/bytes_sent -d -u M`, `-M services -q 'service=ssh,status=running'`, `-M processes -q name=sshd` -
work unmodified.

The nodes are answered by the agent's own checks - `check_cpu`, `check_memory`, `check_pagefile`, `check_network`,
`check_service`, `check_process`, `check_uptime`, `CheckDisk`'s `check_drivesize` and `CheckSecurity`'s
`check_users` - with the request's `-w`/`-c` handed to the check, which decides the status; the `system` values that
are only shown come from the system module's `os` facts. So `CheckSystem`, `CheckDisk` and `CheckSecurity` have to be
loaded and the `os` facts switched on (`os = true` under `[/settings/system/<windows|unix>/facts]`). The new
`nscp ncpa install --token <token> [--allowed-hosts <list>]` sets all of that in one step - the modules, the facts,
the token stored hashed - and the NCPA server page of the web UI says when something is missing and switches the facts
on. Thresholds on `aggregate=max/min/sum` or `delta` values answer UNKNOWN: the check judges the value it measured.

Two new keys under `[/settings/NCPA/server]`: `default units` (`Gi`, as a stock NCPA agent ships; the prefix a
byte value is scaled to when the request names none) and `expose version` (`true`; `false` answers
`system/agent_version` with `hidden`). `nscp ncpa token` is unchanged. See the
[NCPAServer reference](../reference/client/NCPAServer.md) for the nodes and for where they differ from a real agent.
