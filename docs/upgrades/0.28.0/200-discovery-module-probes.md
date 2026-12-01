---
modules: [CheckMSSQL, CheckMySQL, CheckExternalScripts, PythonScript, LUAScript, WEBServer]
action: none
---
**Discovery: pickers for SQL servers, databases and scripts.** Six new
discovery probes answer what a module can see: `mssql.instances` (the SQL
Server instances installed on the machine), `mssql.databases` and
`mysql.databases` (what the configured login sees on the configured server),
and `scripts.external`, `scripts.python` and `scripts.lua` (the files under the
configured script root). The web UI offers them as suggestions in the MSSQL
server and database fields, the MySQL database field, and the script fields of
the external, Python and Lua script editors. The fields stay free text; the
list is fetched the first time it is opened, and a field says why it has no
suggestions. Like every probe, they need `discovery.run`. See the
[REST reference](../api/rest/discovery.md#probes).
