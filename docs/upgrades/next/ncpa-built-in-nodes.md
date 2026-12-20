---
icon: "🆕 🔒"
modules: [NCPAServer, CheckSystem, CheckSystemUnix]
action: conditional
---
**NCPAServer: the built-in `cpu`, `memory`, `system` and `user` nodes, and `nscp ncpa install`.** Only installs
that have enabled the experimental `NCPAServer` module are affected, and for them the change is that a token holder
can now read more: see the
[security notice](../security/notices.md#ncpa-server-the-built-in-nodes-report-host-details-to-token-holders).
The server used to answer the `plugins/` node only. It now also serves NCPA's own nodes `cpu/`, `memory/`,
`system/` and `user/` with NCPA's check semantics (`-w`, `-c`, `-u`, `aggregate=`), so the checks a Nagios XI wizard
or an existing NCPA service definition sends - `check_ncpa.py -M cpu/percent -w 80 -c 90 -q 'aggregate=avg'`,
`-M memory/virtual`, `-M system/uptime`, `-M user/count` - work unmodified. `disk/`, `interface/`, `services/` and
`processes/` follow.

The cpu and memory nodes and `system/uptime` are answered from the metrics the system module publishes, so
`CheckSystem` has to be loaded with its `cpu`, `mem` and `uptime` metrics sections at `full` (the default). The new
`nscp ncpa install --token <token> [--allowed-hosts <list>]` sets all of that in one step - both modules, the three
metrics sections, the token stored hashed - and the NCPA server page of the web UI shows whether the sections are
published and sets them. An agent where they are missing says so in the log once after start.

Two new keys under `[/settings/NCPA/server]`: `default units` (`Gi`, as a stock NCPA agent ships; the prefix a
byte value is scaled to when the request names none) and `expose version` (`true`; `false` answers
`system/agent_version` with `hidden`). `nscp ncpa token` is unchanged. See the
[NCPAServer reference](../reference/client/NCPAServer.md) for the nodes and for where they differ from a real agent.
