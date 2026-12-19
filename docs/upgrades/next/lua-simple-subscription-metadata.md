---
icon: "📤"
modules: [LUAScript]
action: none
---
**LUAScript: a `simple_subscription` handler can tell schedules apart.** Nothing to do: existing handlers keep working unchanged. The handler is now called with a fifth argument, a table with `alias` (for a scheduled check, the schedule's alias: its section name, unless the schedule sets `alias`; the command name when there is none), `command` and, when the result names one, `source`. When the result carries `nscp.notification.*` header metadata (what changed, as a producer that tracks state records it) the table also has `kind`, `previous`, `since` and `incident`; a plain scheduled result has none. A script sets all of these on a result it submits with a new optional sixth argument to `Core:simple_submit`, a table: `core:simple_submit(channel, command, code, message, perf, {alias = 'nightly backup', kind = 'problem', since = os.time()})`; the five-argument call is unchanged. Before, several schedules running the same command were indistinguishable to the handler, since it only received the command name. See [Lua scripting](../extending/lua.md#registrysimple_subscription).
