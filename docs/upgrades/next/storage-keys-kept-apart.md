---
icon: "🗄️"
modules: [core]
action: none
---
**Core: stored entries whose context or key contain a dot no longer overwrite each other.** Nothing to do. The agent's persistent store told a module's entries apart by joining context and key with a dot, so two entries of one module such as context `app`, key `db.host` and context `app.db`, key `host` were the same entry and the later write replaced the earlier one. They are now kept apart (the store itself has moved to SQLite in this release, see the note on `nsclient.sqlite3`). A module is also told when the store did not take a write, or could not write a flush it asked for to disk: before, both were reported as stored. The modules that keep state there (CheckDisk drive trends, CheckLogFile and CheckEventLog bookmarks, WEBServer sessions) now also tell a store that could not be read from an empty one: they log it, and CheckDisk and WEBServer leave the stored history and sessions as they are rather than replace them with this run's.
