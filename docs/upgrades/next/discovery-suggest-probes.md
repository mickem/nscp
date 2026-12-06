---
icon: "🔎"
modules: [CheckSystem, CheckDisk, WEBServer]
action: none
---
**Discovery probes of a new kind, `suggest`: the checks a module proposes.**
Nothing to do. CheckSystem answers `system.checks` and CheckDisk
`disk.checks`: one record per proposed check, with the command, its
arguments, a sentence saying why and a tier (`recommended`, `optional` or
`noisy`). They are listed and run like every other probe, at
`/api/v2/discovery` under the `discovery.run` grant and with
`nscp discovery --run`, and a client that shows a probe's `kind` now meets a
third value. An out-of-tree module declares one in its `module.json` with
`"kind": "suggest"` and answers it with
`nscapi::discovery::response::propose()`. See
[Discovery](../api/rest/discovery.md#proposed-checks).
