---
icon: "🗄️ 🔧"
modules: [core]
action: none
---
**Core: `nscp storage` lists, exports, imports, deletes, renames and prunes what modules keep in the agent's store.** Nothing to do. The state modules and scripts keep for themselves (log and event log bookmarks, CheckDisk trends, web sessions, Lua and Python script state) can now be handled from the command line of the host: `list` shows owners, contexts or entries with when each was created, written and last read and when it expires (values only with `--values`, private ones only with `--show-private` as well, and a listing never counts as a read); `export` writes a versioned JSON backup, private values included and owner-only on Unix; `import` reads it back in one transaction, keeping what is already stored unless `--overwrite`; `delete` removes entries by module, alias, context or key (everything only with `--all`); `rename` moves an instance's state to a new alias (`--to-alias`) or module (`--to-plugin`), or a context or key to a new name, refusing on a conflict unless `--merge` or `--overwrite`; `prune` deletes expired entries now. Every change can be tried with `--dry-run`, and `--json` gives machine-readable output.

- **Renaming an alias:** `nscp storage rename --plugin CheckLogFile --alias logs_a --to-alias app_logs`, then rename the alias in the configuration and restart the service. See [Stored state and `nscp storage`](../concepts/storage.md#renaming-an-alias).
- **Beside a running agent:** safe with the SQLite store; a database the service holds is reported as busy (exit code 4) and nothing changes. The legacy Windows XP build (and `-DNSCP_WITH_SQLITE=OFF`) keeps `nsclient.db`, which the running service writes over at shutdown: stop the service before changing the store there.
- **Local only:** the command is not a module command, so it cannot be run through NRPE, the REST API or `nscp client --exec`; it relies on the permissions of the data directory, as the service does.
