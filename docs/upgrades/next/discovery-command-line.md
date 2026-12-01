---
modules: [core, CheckSystem, WEBServer]
action: none
icon: "🔧"
---
**Discovery from the command line: `nscp discovery`.** The discovery API is
now a command as well, with no web server, login or running service needed:
`nscp discovery --list` lists the probes, `--run <probe>` runs one,
`--suggest` shows the modules worth enabling on this host and why, and
`--enable-suggested` enables them in the configuration (restart the service to
load them). `--json` prints what the REST API answers. The command loads
CheckSystem for the run when the configuration does not enable it, since the
suggestions come from its `host.services` and `host.software` probes, so a
fresh install gets suggestions straight away. The suggestions are worked out
by the same code as `GET /api/v2/discovery/recommendations`, whose answer
gained an `enabled` field beside `loaded`: whether the module is enabled in
the configuration and so survives a restart. See the
[discovery reference](../api/rest/discovery.md#from-the-command-line).
