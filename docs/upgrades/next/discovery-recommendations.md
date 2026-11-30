---
modules: [CheckSystem, WEBServer]
action: none
icon: "🔎"
---
**Discovery: the agent suggests modules from what is on the host.** Two new
presence probes in CheckSystem, `host.services` and `host.software`, list the
services (and whether they run) and the installed software. From them the
agent suggests modules worth enabling - SQL Server, MySQL/MariaDB, Docker, IIS
and Hyper-V to begin with - each with the checks that apply and a sentence
saying why, followed by the basic health modules every host wants
(CheckSystem, CheckDisk, CheckEventLog). Ask with
`GET /api/v2/discovery/recommendations` or `discover recommendations` in
`nscp test`. The web UI has a new *Suggestions* page that loads and enables a
suggested module with one click, and the module list marks what was found
*Found on this host*. Like every probe it needs
`discovery.run`, so a role without it sees no marks. See the
[REST reference](../api/rest/discovery.md#suggested-modules).
