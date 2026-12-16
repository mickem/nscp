---
icon: "🗄️"
modules: [core]
action: none
---
**Core: stored entries whose context or key contain a dot no longer overwrite each other.** Nothing to do. The agent's persistent store (`${data-path}/nsclient.db`) told a module's entries apart by joining context and key with a dot, so two entries of one module such as context `app`, key `db.host` and context `app.db`, key `host` were the same entry and the later write replaced the earlier one. They are now kept apart, and the file format is unchanged. A module is also told when the store did not take a write, or could not write a flush it asked for to disk: before, both were reported as stored.
