---
title: "On Windows, the agent's stored state is restricted to SYSTEM and Administrators"
fixed_in: 0.30.0
severity: "Low"
modules: [core]
action: conditional
---
What modules and scripts keep between runs moves in this release from
`nsclient.db` to an SQLite database (see the
[upgrade note](../setup/upgrading.md)). Some of it is private: the table of web
sessions (as hashes, never a key anyone can use), what an SMTP target knows of
each check, and whatever a script chose to store. On Windows it also moves out
of LocalSystem's profile folder, which other users cannot read, into a `storage`
folder that follows the layout. No released version kept it there.

- **The folder is restricted.** The agent restricts `storage` to SYSTEM and
  Administrators when it creates or migrates it, in the legacy layout as well,
  whose install folder is otherwise readable by every user of the machine. The
  configuration, the certificates and the log of a legacy installation are still
  readable there; the modern layout is what closes those (see
  [File layout](../setup/securing.md#file-layout-windows)).
- **An administrator's old file is not taken for the agent's.** `nsclient.db`
  was in the profile folder of whichever account ran `nscp`. Only the service's
  account imports its own; what another account has there is ignored.

**What to do:** nothing on a default installation. A folder you name with
`[paths] storage-path` keeps the permissions you give it: restrict it to the
service's account and administrators. Do the same when the log says that the
folder could not be restricted, or was created without administrator rights. If
the service runs under an account of its own, give that account access as
described in [User account](../setup/securing.md#user-account). See also
[Permissions and ownership](../concepts/storage.md#permissions-and-ownership).
