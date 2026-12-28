---
icon: "🔧"
modules: [CommandClient]
action: none
---
**`nscp test` runs a check whose name starts like a built-in command.** An alias
or script named for example `load_average` or `settings_age` was taken for the
built-in `load` or `settings`; it now runs. The same goes for names starting
with `unload`, `enable`, `disable`, `desc` and `metrics`. `metrics <text>` now
filters as its help says: it included the space in what it looked for, so it
never found anything.
