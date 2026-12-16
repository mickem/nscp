---
icon: "💾"
modules: [LUAScript, PythonScript]
action: none
---
**LUAScript, PythonScript: scripts can keep state in the agent's persistent store.** Nothing to do: this is a new API and no existing script changes. A script can now store values that survive a restart in `${data-path}/nsclient.db`, where the agent's own modules keep theirs, instead of writing a file of its own or misusing the settings. Lua gets a `Storage()` object and Python a `Storage` class, each with `set_string(context, key, value[, flush])`, `get_string(context, key[, default])` and `get_all(context)`. Values are UTF-8 text, written at shutdown unless the write asks for a flush. The store is kept per module, so a script reaches what the scripts of its own module stored and nothing else. See [Lua scripting](../extending/lua.md#storage) and [Python scripting](../extending/python.md#storage).
