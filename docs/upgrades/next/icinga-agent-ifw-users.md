---
icon: "🧪"
modules: [IcingaAgent]
action: conditional
---
**`IcingaAgent` answers `Invoke-IcingaCheckUsers` with `check_users`.**
Nothing to do unless a service on that plugin has thresholds: until now it
answered `Unknown command`, and it now runs `check_users` (in the
`CheckSecurity` module, which has to be loaded) with the plugin's `-Warning`
and `-Critical` on the number of sessions, and `-Username` narrowing it to one
user. The numbers are not the plugin's: it counted every logon session Windows
keeps, `SYSTEM`, `DWM-1` and service accounts included, where `check_users`
counts the sessions somebody is logged on to at the console or over Remote
Desktop. Lower a threshold that was tuned to the plugin's count. More than one
`-Username` is refused by name and the service goes `UNKNOWN`: use one service
per user. With a permission policy, grant the parent
`CheckSecurity.check_users`. See the
[IcingaAgent reference](../reference/client/IcingaAgent.md).
