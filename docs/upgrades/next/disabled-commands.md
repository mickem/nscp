---
icon: "🔧 🔒"
modules: [core]
action: none
---
**Single checks can be removed with `disabled commands`.** A module used to be
all or nothing: enabling it for one check made every check it provides
available. `[/settings/core]` gained `disabled commands`, a comma-separated
list of check commands to remove from the agent
(`disabled commands = check_process, check_nscp*`). A disabled command is
gone for every caller, whatever its permissions: it is not listed by
`nscp test`, the REST API or the web UI, and running it over NRPE, REST, the
scheduler, a script or `nscp client` answers `Unknown command(s): …`, exactly
as for a command nothing provides - only the agent's log says it is disabled.
Names are matched without regard to case and may use `*` and `?`; disabling a
command also disables its alternative names. The list is re-read on a settings
reload. See
[Removing single checks](../concepts/settings.md#removing-single-checks) and the
[security notice](../security/notices.md#single-checks-can-be-removed-from-an-agent).
Nothing to do: the list is empty by default and every command stays available.
