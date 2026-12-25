---
title: "A Windows service with its own account is let into what nscp restricts"
fixed_in: next
severity: "Low"
modules: [core, NRPEClient, WEBServer, IcingaAgent, packaging]
action: none
---
On Windows the agent restricts the modern layout's shared folder and the private
keys `nscp` generates to SYSTEM and Administrators (a key also names the account
that generated it). A service set to run as an account of its own was shut out
by that, and the way around it was to open the folder by hand. The access list
now names that account too. This is a change of who can read these files, not a
fix for a known vulnerability.

- **One account, with *Modify*:** the account the installed service is configured
  to run as. The entry does not carry the right to change who else has access.
  LocalSystem, the default, gets no extra entry.
- **Never a group, and never on a guess:** Users, Everyone and Authenticated Users
  are not let in whatever the service is configured with, and nobody is when the
  account cannot be determined; the command then prints a warning instead.
- **What it covers:** the shared folder and what it holds (the configuration, the
  fleet identity, the log), generated certificates and their keys, and the files
  `nscp icinga-agent import` and `nscp enroll` write.
- **What it does not cover:** the private key of a generated CA stays with SYSTEM
  and Administrators, also when a layout migration moves it. A folder an
  uninstall left behind is still only adopted when SYSTEM and Administrators
  alone could write to it.

**What to do:** nothing on a default installation. An account you give the
service can read the agent's passwords and private keys, so use one that nothing
else logs on with. See [User account](../setup/securing.md#user-account).
