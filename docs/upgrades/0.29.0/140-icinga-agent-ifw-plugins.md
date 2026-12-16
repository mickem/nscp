---
icon: "🧪 🔒"
modules: [IcingaAgent]
action: none
---
**`IcingaAgent` answers seven Icinga for Windows plugins from their own parameters.**
Nothing to do: the module is experimental and not loaded by default. A
service on `Invoke-IcingaCheckCPU`, `Invoke-IcingaCheckMemory`,
`Invoke-IcingaCheckPartitionSpace`, `Invoke-IcingaCheckUsedPartitionSpace`,
`Invoke-IcingaCheckUptime`, `Invoke-IcingaCheckService` or
`Invoke-IcingaCheckProcessCount` is now answered by the matching query, with
the plugin's thresholds and units converted (`80%`, `5GB`, `20d`, `20:`,
`@10:20`), whether its `CheckCommand` is the one the plugins ship
(`PowerShell Base`) or imports `ifw-api`. Until now such a service answered
`Unknown command`. A parameter that has no counterpart in the query - the page
file thresholds of the memory plugin, `-SocketFilter`, `-Process` - is
refused by name and the service goes `UNKNOWN`, rather than run as a check
that watches something else. Other `Invoke-IcingaCheck*` plugins are passed
on as before; map them under `/settings/Icinga/agent/commands` or move the
service to a native command. `translate commands = false` turns these
translations off as well. See
[Migrating from the Icinga 2 Windows Agent](../scenarios/migrating-from-icinga-agent.md).
The query that results is what the permission policy sees; see the
[security notice](../security/notices.md#icingaagent-icinga-commands-answered-under-their-own-names).
