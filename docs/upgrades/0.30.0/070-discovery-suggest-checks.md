---
icon: "🔎 🔒"
modules: [core, CheckSystem, CheckDisk, CheckTaskSched]
action: none
---
**`nscp discovery --suggest-checks`: checks proposed for what is on the
host.** Nothing to do: the command only prints. Where `--suggest` names the
modules that fit a host, `--suggest-checks` names the checks: a "running"
check for each automatic service of software it recognises (SQL Server, IIS,
Docker, PostgreSQL, nginx, ...), free space for each fixed volume, the checks
of a module whose software is in use, the last result of each Windows
scheduled task outside `\Microsoft\`, and the known-bad events of the Windows
roles the host has. Each says what was found that it is proposed for. The
checks every host could have (`check_cpu`, `check_memory`, ...) are listed
apart; the general `check_drivesize` is left out when every volume already
got a check of its own.
`--json` prints the list for a script. Two presence probes are new for it,
behind the `discovery.run` grant like the others: `host.volumes` (CheckDisk)
and `host.tasks` (CheckTaskSched). The command is experimental: its rules and
output may still change. See
[Discovery](../api/rest/discovery.md#proposed-checks) and the
[security notice](../security/notices.md#discovery-two-more-admin-only-probes-list-the-volumes-and-the-scheduled-tasks).
