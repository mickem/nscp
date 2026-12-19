---
icon: "🧙 🔒"
modules: [core, CheckSystem, CheckDisk, CheckTaskSched]
action: none
---
**`nscp setup`: a host set up for a monitoring system in one pass.** Nothing
to do: nothing changes until the command is run. `nscp setup --target <system>`
writes the settings the monitoring system needs (NRPE, NSCA, NRDP, Checkmk,
Icinga 2 as an agent or passive, Op5, Prometheus, Graphite), enables the
modules that fit the host and adds checks for what it found there - a
"running" check for each automatic service of software it recognises (SQL
Server, IIS, Docker, PostgreSQL, nginx, ...), free space for each fixed
volume, the checks of a module whose software is in use, the last result of
each scheduled task and the known-bad events of the Windows roles the host
has - as aliases for a system that calls the agent and as schedule entries
for one that is submitted to. The checks every host could have (`check_cpu`,
`check_memory`, ...) are offered and never preselected. The whole settings change is shown first and written
only with `--yes`, or a "y" at the prompt; `--dry-run` never writes, and
`nscp setup --export --target <system>` prints the service definitions or
scrape job the monitoring server needs. `nscp discovery --suggest-checks`
lists the proposed checks, each with what it was proposed for, and writes
nothing. Two presence probes are new for it, behind the `discovery.run`
grant like the others: `host.volumes` (CheckDisk) and `host.tasks`
(CheckTaskSched). The command is experimental:
its options and output may still change. `nscp nrpe install`,
`nscp nsca install`, `nscp mk install` and `nscp op5 install` write what
they wrote before, now through the code the wizard shares. See
[Setup wizard](../setup/setup-wizard.md) and the
[security notice](../security/notices.md#setup-wizard-the-host-is-read-through-admin-only-probes-and-nothing-is-written-unseen).
