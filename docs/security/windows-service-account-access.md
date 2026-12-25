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
  account cannot be determined; the command then prints a warning instead. One
  account that already has an entry on a folder that is otherwise restricted keeps
  it in that case: only an administrator, or the agent, can have put it there.
- **What it covers:** the shared folder and what it holds (the configuration, the
  fleet identity, the log), generated certificates and their keys, and the files
  `nscp icinga-agent import` and `nscp enroll` write.
- **What it does not cover:** the private key of a generated CA stays with SYSTEM
  and Administrators, also when a layout migration moves it. One that an earlier
  version migrated (`security\ca-key.pem` in the shared folder) inherits the
  folder's access, so it is restricted to SYSTEM and Administrators before the
  folder gets the service's entry. If that fails, an administrator's command or
  the installer stops, names the key, and leaves the folder as it was. A service
  that is not an administrator and restricts its own folder logs a warning
  instead, because it may not be able to give the key away. A folder an uninstall
  left behind is still only adopted when SYSTEM and Administrators alone could
  write to it.

**What to do:** nothing on a default installation. An account you give the
service can read the agent's passwords and private keys, so use one that nothing
else logs on with. See [User account](../setup/securing.md#user-account).

If you gave the service's account access to the modern shared folder yourself
before this version, a `ca-key.pem` in it has that entry too, and the agent leaves
such a folder as it is. Restrict the key from an elevated prompt; this is also the
fix when one of the messages above names it:

```batch
icacls "%ProgramData%\NSClient++\security\ca-key.pem" /setowner *S-1-5-32-544
icacls "%ProgramData%\NSClient++\security\ca-key.pem" /reset
icacls "%ProgramData%\NSClient++\security\ca-key.pem" /inheritance:r /grant:r *S-1-5-18:F *S-1-5-32-544:F
```
