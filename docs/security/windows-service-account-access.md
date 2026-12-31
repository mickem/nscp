---
title: "An access entry for the service's own account is left in place"
fixed_in: 0.30.0
severity: "Low"
modules: [core, packaging]
action: conditional
---
On Windows the agent restricts the modern layout's shared folder to SYSTEM and
Administrators, and used to remove every other entry it found there. An
administrator who had let the account of a service that does not run as
LocalSystem into the folder lost that entry to the next elevated `nscp` command.
What is accepted on the folder is now wider in two cases. This is a change of
what is enforced, not a fix for a known vulnerability.

- **The service's account is known:** an entry for exactly that account, the one
  the installed service is configured to run as, is accepted and stays. Any other
  entry is removed as before, and so is a well-known group (Users, Everyone,
  Authenticated Users) whatever the service is configured with.
- **The service's account cannot be determined:** a folder that SYSTEM or
  Administrators owns, that inherits nothing, and that lets in only single
  accounts or groups of the machine or the domain is not rewritten. The agent
  cannot tell whether one of them is the service, so it leaves the list as it is
  and logs a warning that names them. Any other folder with more on its list than
  SYSTEM and Administrators is restricted as before.

The agent never adds an entry for the service's account. It prints the `icacls`
command instead, and running it is an administrator's decision. A folder an
uninstall left behind is still only adopted when nobody but SYSTEM and
Administrators could write to it.

**What to do:** nothing when the service runs as LocalSystem. Otherwise, check
the shared folder's entries when the agent warns about them. An account you let
into the folder can read the agent's passwords and private keys, so use one that
nothing else logs on with, and keep it out of the private key of a CA the agent
generated: see [User account](../setup/securing.md#user-account).
