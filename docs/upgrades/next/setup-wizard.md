---
icon: "🧙 🔒"
modules: [core, CheckSystem, CheckDisk]
action: none
---
**`nscp setup`: a host set up for a monitoring system in one pass.** Nothing
to do: nothing changes until the command is run. `nscp setup --target <system>`
writes the settings the monitoring system needs (NRPE, NSCA, NRDP, Checkmk,
Icinga 2 as an agent or passive, Op5, Prometheus, Graphite), enables the
modules that fit the host and adds the checks those modules propose, as
aliases for a system that calls the agent and as schedule entries for one
that is submitted to. The whole settings change is shown first and written
only with `--yes`, or a "y" at the prompt; `--dry-run` never writes, and
`nscp setup --export --target <system>` prints the service definitions or
scrape job the monitoring server needs. `nscp discovery --suggest-checks`
lists the proposed checks and writes nothing. The command is experimental:
its options and output may still change. `nscp nrpe install`,
`nscp nsca install`, `nscp mk install` and `nscp op5 install` write what
they wrote before, now through the code the wizard shares. See
[Setup wizard](../setup/setup-wizard.md) and the
[security notice](../security/notices.md#setup-wizard-check-proposals-are-admin-only-probes-and-nothing-is-written-unseen).
