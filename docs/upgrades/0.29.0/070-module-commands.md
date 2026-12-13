---
icon: "🔧 🔒"
modules: [core, WEBServer, PythonScript, LUAScript]
action: conditional
---
**Module commands: `nscp <module>` lists what a module can do, and an exec
says who is asking.** Nothing to do unless a script of yours runs a WEBServer
command through `simple_exec` with `web` as the command and the real one as
its first argument (`core.simple_exec('any', 'web', ['install', ...])`): name
the module and the command instead
(`core.simple_exec('WEBServer', 'install', [...])`). The `nscp web ...`
command line is unchanged. A module can now declare
the commands behind `nscp <module> <command>` (a `"cli"` map in its
`module.json`), and for such a module the core works out which command is
meant instead of each module doing so in its own way. `WEBServer` is the
first: `nscp web` and `nscp web help` print its commands with a line on each,
a misspelled command is answered `Unknown command: <name>` with the list
rather than a usage line, and `nscp web <command> --help` is unchanged. Every
other module behaves as before. Separately, exec requests made by modules,
scripts and the `/api/v2/scripts` endpoints now carry the caller, so
`[/settings/permissions] log allows = true` logs each one with its subject
(`permissions: allowed WEBServer:admin -> exec CheckExternalScripts.list`).
Out-of-tree modules need no change; `"command line exec"` keeps working. See
the [security notice](../security/notices.md#module-commands-an-exec-request-names-its-caller-and-a-broadcast-no-longer-reaches-a-declared-command-by-accident).
