---
icon: "💾"
modules: [LUAScript, PythonScript]
action: none
---
**LUAScript, PythonScript: scripts can keep state in the agent's persistent store.** Nothing to do: this is a new API and no existing script changes. A script can now store values that survive a restart in the agent's store (`${storage-path}/nsclient.sqlite3`), where the agent's own modules keep theirs, instead of writing a file of its own or misusing the settings. Lua gets a `Storage()` object and Python a `Storage` class (`Storage.get()`), each with `set_string(context, key, value[, flush])`, `get_string(context, key[, default])` and `get_all(context)`. Values are UTF-8 text, written as they are set; a write that asks for a flush is also synced to disk at once. Each script has a store of its own, kept under its script alias (its file name when it has none), so two scripts using the same context do not collide; and the agent keeps the store per module, so a script never reaches what another module stored. See [Lua scripting](../extending/lua.md#storage) and [Python scripting](../extending/python.md#storage).
