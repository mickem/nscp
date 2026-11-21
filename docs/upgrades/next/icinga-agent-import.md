---
icon: "🧪"
modules: [IcingaAgent]
action: none
---
**`nscp icinga-agent import` takes over the identity of an Icinga 2 agent.**
Nothing to do: the module is experimental and not loaded by default. On a
host that runs the Icinga 2 agent, `nscp icinga-agent import` reads that
agent's endpoint name and parent from its `constants.conf` and `zones.conf`,
checks that its certificate, key and CA belong together, and copies them
and the matching settings into NSClient++, so NSClient++ connects as the
endpoint the master already knows: no ticket, nothing to sign. `--dry-run`
shows the plan and changes nothing, and `--stop-icinga` stops and disables
the `icinga2` service once the import has succeeded. See
[Migrating from the Icinga 2 Windows Agent](../scenarios/migrating-from-icinga-agent.md).
