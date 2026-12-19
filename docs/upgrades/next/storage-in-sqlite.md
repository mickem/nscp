---
icon: "🗄️"
modules: [core]
action: conditional
---
**Core: the agent's stored state moves from `nsclient.db` to an SQLite database, `nsclient.sqlite3`.** Nothing to do for most installations; check your backups and any downgrade plan. What modules and scripts keep through the storage API (CheckDisk drive trends, CheckLogFile and CheckEventLog bookmarks, WEBServer sessions, SMTPClient state, Lua and Python script state) is now kept in `${data-path}/nsclient.sqlite3`. Every write is committed to the database as it is made, rather than the whole store being rewritten at shutdown, so state is no longer lost when the agent is killed or crashes; a write that asks for a flush is also synced to disk at once. The file is created by the first write (or by importing an existing `nsclient.db`), so an agent that stores nothing still leaves no file behind.

- **Upgrade:** at its first start the agent imports the old `${data-path}/nsclient.db` into the database, once, logs how many entries it imported, and renames the old file `nsclient.db.bak`. It is not read again, even if a file of that name appears later.
- **Backups:** the database runs in write-ahead-log mode, so recent writes may be in `nsclient.sqlite3-wal` beside it (with `nsclient.sqlite3-shm`). Back up all three files together, or stop the agent first (a clean stop folds the log back into `nsclient.sqlite3`), or use `sqlite3 nsclient.sqlite3 ".backup copy.sqlite3"`.
- **Downgrade:** an older agent does not read `nsclient.sqlite3`. Stop the agent and rename `nsclient.db.bak` back to `nsclient.db`; whatever was stored since the upgrade is lost. To have the old file imported again on a later upgrade, remove `nsclient.sqlite3` (and its `-wal`/`-shm`) as well.
- **A database the agent cannot use** (not a database, or written by a newer agent) is moved aside as `nsclient.sqlite3.corrupt-<time>` or `nsclient.sqlite3.newer-<time>`, never deleted, and the agent starts with an empty store; if no file can be created at all it keeps the store in memory and logs that stored state will not survive a restart.
- **Windows XP:** the legacy XP build, and any build configured with `-DNSCP_WITH_SQLITE=OFF`, has no SQLite and keeps `nsclient.db` exactly as before.
