---
title: "On Unix, the agent's stored state is readable by its own account only"
fixed_in: next
severity: "Low"
modules: [core]
action: conditional
---
What modules and scripts keep between runs is partly private: the table of web
sessions (as hashes, never a key anyone can use), what an SMTP target knows of
each check, and whatever a script chose to store. On Unix the file it is in,
`nsclient.sqlite3` since 0.30.0 and `nsclient.db` before that, had the
permissions the umask left it: `0640` from the packaged systemd unit, but
readable by every account where the agent was started another way. This is
hardening; no abuse is known.

- **The files are private.** The database, and the `-wal` and `-shm` files that
  hold its most recent writes, are created readable by their owner only
  (`0600`), whatever the umask, and wider permissions are taken off files that
  are there already when the agent opens them. So is what remains of an
  imported file, `nsclient.db.bak`, when the import is done by this version.
- **A folder shared through its group stays shared.** In a folder of root's that
  a group may write to (`root:nsclient`, `2770`), a file of root's is open to
  that group too (`0660`), since that is how the service reaches it.

On Windows the folder decides, see
[this notice](notices.md#on-windows-the-agents-stored-state-is-restricted-to-system-and-administrators).

**What to do:** nothing on a default installation. If you upgraded to 0.30.0
with an agent that was not started by the packaged systemd unit, check the
permissions of `nsclient.db.bak` and delete it, or make it `0600`: it is not
changed afterwards. If a backup job or a script reads the store as another
account, see the [upgrade note](../setup/upgrading.md). See also
[Permissions and ownership](../concepts/storage.md#permissions-and-ownership).
