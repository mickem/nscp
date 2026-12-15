---
title: "Modern layout: a reinstall keeps the folder an uninstall left, when only administrators could write to it"
fixed_in: next
severity: "Low"
modules: [packaging]
action: none
---
Affects the opt-in, experimental `LAYOUT=modern` install property only.

On the first switch to the modern layout the installer refuses a
`%ProgramData%\NSClient++` that already contains files, because any local user
can create that folder and put a configuration in it before the installer
first runs. An uninstall keeps the operator's `nsclient.ini` in that folder and
removes `boot.ini`, so a reinstall looked like a first switch and failed with
1603 until the folder was moved aside.

The installer now looks at the folder before it touches it. If it is owned by
`SYSTEM` or `Administrators` and grants nobody else access, which is how an
earlier installation leaves it, nobody but an administrator can have written
to it, and what is in it is kept. Any other folder that contains files is
still refused, and is now refused before the installer restricts it. If a file
appears between that look and the lockdown, the install fails and the folder
is handed back to its inherited permissions, so a refused folder never looks
like one of the agent's own on the next attempt.

One case this cannot see: an install that an **earlier** version of the
installer refused restricted the folder before refusing it. If you got that
failure and did not move the folder aside, do so before installing this
version, or the files in it are taken as the agent's configuration.
