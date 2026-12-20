---
icon: "🗄️"
modules: [core, WEBServer, LUAScript, PythonScript]
action: none
---
**Core: stored entries can expire, and the store records when each was written and read.** Nothing to do. An entry in the agent's store (`${data-path}/nsclient.sqlite3`) is now either *persistent*, kept until it is written over (the default, and what every entry was before), or *transient*: deleted once it has gone unused, neither written nor read, for its time-to-live (30 days unless the write gives another). An expired entry is never handed back, and expired entries are deleted when the store is opened and at most hourly after that. The store also keeps when each entry was created, last written and last read; the storage protocol returns these with each entry, though the Lua and Python `Storage` objects do not expose them.

- **WEBServer:** the stored session table (`persist sessions`) is now transient, with a time-to-live of nine hours: a login key is valid for eight hours, so a table nobody has written or read for longer than that holds nothing that could still be restored, and it no longer stays in the store for good after WEBServer is disabled or the agent is left stopped. Sessions survive a restart exactly as before. Every other module's state stays persistent.
- **Lua and Python scripts:** `Storage` `set_string` takes an optional `transient` flag and `ttl` (seconds): `store:set_string(context, key, value, flush, transient, ttl)` in Lua, `store.set_string(context, key, value, transient=True, ttl=3600)` in Python. Existing calls are unchanged and store persistent entries. See [Lua scripting](../extending/lua.md#storage) and [Python scripting](../extending/python.md#storage).
- **Windows XP:** the legacy XP build, and any build configured with `-DNSCP_WITH_SQLITE=OFF`, keeps the older `nsclient.db` file, which has no notion of age: there every entry is kept for good, a transient write is stored like any other, and the dates read back as 0.
