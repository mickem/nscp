---
title: "The agent's stored state is readable by its own account only"
fixed_in: next
severity: "Low"
modules: [core]
action: none
---
What modules and scripts keep between runs moves in this release from
`nsclient.db` to an SQLite database (see the
[upgrade note](../setup/upgrading.md)). Some of it is private: the table of web
sessions (as hashes, never a key anyone can use), what an SMTP target knows of
each check, and whatever a script chose to store. This is hardening made along
with that move, before any release has carried the database; no released
version is known to have been abused.

- **Unix:** the database, and the `-wal` and `-shm` files that hold its most
  recent writes, are created readable by their owner only (`0600`), whatever
  the umask of the process that creates them, and wider permissions are taken
  off when the agent opens them. In a folder of root's that a group may write
  to, a file of root's is open to that group too (`0660`). `nsclient.db` had the permissions the umask
  left it: `0640` from the packaged systemd unit, but readable by every account
  where the agent was started another way. What remains of it after the import,
  `nsclient.db.bak`, is made `0600` too.
- **Windows:** the database is in a `storage` folder that follows the layout.
  The agent restricts that folder to SYSTEM and Administrators, in the legacy
  layout as well, whose install folder is otherwise readable by every user of
  the machine. The configuration, the certificates and the log of a legacy
  installation are still readable there; the modern layout is what closes those
  (see [File layout](../setup/securing.md#file-layout-windows)).
- **An administrator's old file is not taken for the agent's.** On Windows
  `nsclient.db` was in the profile folder of whichever account ran `nscp`. Only
  the service's account imports its own; what another account has there is ignored.

**What to do:** nothing on a default installation. A folder you name with
`[paths] storage-path` keeps the permissions you give it: restrict it to the
service's account and administrators. If the service runs on Windows under an
account of its own, the agent does not let that account into the `storage`
folder; it warns, with the `icacls` command to run. An entry you add stays, as
described in
[this notice](notices.md#an-access-entry-for-the-services-own-account-is-left-in-place).
See also
[Permissions and ownership](../concepts/storage.md#permissions-and-ownership).
