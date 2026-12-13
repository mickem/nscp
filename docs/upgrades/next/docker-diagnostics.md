---
icon: "🆕 🔒"
modules: [CheckDocker]
action: conditional
---
**New: a `docker.containers` diagnostics table - the containers on the host,
the ones in trouble first, kept with each failed check.** Nothing changes
until you turn it on. With `containers = true` under
`[/settings/docker/diagnostics]` (and `capture diagnostics` on in
`[/settings/core/failed checks]`), CheckDocker reads the daemon on a thread of
its own every `containers interval` (default `30s`, at least `10s`) and
produces one row per container: its names (the same value `check_docker`
calls `names`), image, state and the daemon's own status line, how often it
has been restarted, how it last exited and whether that exit was an
out-of-memory kill, and when it last started. The rows are ordered by trouble
- killed for their memory, restarting or dead, exited with an error,
restarted, not running, running - so what the row cap keeps is what explains
a failure. A refresh is one listing plus one inspect per container, at most
100 inspects a round. Never a command line, environment or mount. The table
rides everywhere the others do: `GET /api/v2/diagnostics/docker.containers`,
a failure's `context`, a fleet failure-context report, `nscp test
diagnostics` and the web UI's **Diagnostics** page, where the Docker module
page gained the switch. See the
[REST reference](../api/rest/diagnostics.md#the-tables) and the
[security notice](../security/notices.md#the-docker-containers-diagnostics-table-reports-container-names-images-and-states).
