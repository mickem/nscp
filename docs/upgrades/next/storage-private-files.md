---
icon: "🗄️ 🔒"
modules: [core]
action: conditional
---
**Core: on Unix only the service's account can read the agent's stored state, and a command says when the service cannot use it.** Nothing to do for most installations; check backup jobs that read the store as another account, and a service that runs under an account of its own.

- **Who can read it, on Unix:** the database `nsclient.sqlite3` and its `-wal` and `-shm` files are `0600`, whatever the umask, and an existing database with wider permissions is tightened when the agent opens it. A backup job or script that read it through the group (`0640` under the packaged systemd unit) no longer can: run it as root or as the service's account, or have one of them run `nscp storage export`. In a folder of root's that a group may write to, a database root creates is `0660`, so a service that reaches it through that group still does. A build without SQLite writes `nsclient.db` the same way. See the [security notice](../security/notices.md#on-unix-the-agents-stored-state-is-readable-by-its-own-account-only).
- **Run as root on Unix:** a folder created for the store is handed to the owner of `${data-path}`, as the database already was to the owner of its folder. When the service cannot use a folder that was there already, a warning names the `chown` that repairs it.
- **Windows, a service with an account of its own:** a command that creates, moves or writes to the store, and the service itself, warns when that account cannot use the `storage` folder, with the `icacls` command to run. Nothing is granted for you. The commands are in [User account](securing.md#user-account).
- **Migrating the layout on Windows:** `nscp settings --migrate-layout`, and an upgrade with `LAYOUT=modern`, now fail with nothing moved when the `storage` folder cannot be restricted to SYSTEM and Administrators at its new place. That was a warning.
- **`nscp storage --database <file>` in a build without SQLite** keeps the owner, group and mode of the file it changes.
