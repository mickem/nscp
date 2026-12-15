---
icon: "📤"
modules: [LUAScript]
action: none
---
**LUAScript: a `simple_subscription` handler can tell schedules apart.** Nothing to do: existing handlers keep working unchanged. The handler is now called with a fifth argument, a table with `alias` (for a scheduled check, the schedule's alias: its section name, unless the schedule sets `alias`; the command name when there is none), `command` and, when the result names one, `source`. Before, several schedules running the same command were indistinguishable to the handler, since it only received the command name. See [Lua scripting](../extending/lua.md#registrysimple_subscription).
