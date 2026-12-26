---
title: "Modern layout: a reinstall keeps the folder an uninstall left, when only administrators could write to it"
fixed_in: 0.30.0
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

The installer now looks at the folder before it touches it, and keeps what is
in it only when all of this holds:

- the folder, and every file and subfolder in it, is owned by `SYSTEM` or
  `Administrators` and grants nobody else access, so that nobody but an
  administrator can have written any of it. A folder that was tightened around
  files another account still owns does not pass;
- none of it is a junction or a symbolic link;
- the install folder had no configuration, certificate or fleet identity of
  its own before this install began. A legacy installation that is being
  switched keeps its running configuration, and the install stops, as before,
  if `%ProgramData%\NSClient++` already holds another one.

Any other folder that contains files is still refused, and is now refused
*before* it is restricted, so a refused folder never looks like one of the
agent's own on the next attempt. `nscp settings --migrate-layout modern` had
the same order wrong (restrict, then refuse) and now shares the installer's
sequence; it never keeps existing content. If a file appears between the look
and the lockdown, the migration fails and the folder is handed back to the
permissions it inherits.

**What to do:** nothing on a host where no install or migration has failed
this way. If an earlier version refused a folder ("already contains files ...
refusing to migrate into it") and it is still there, move it aside before
installing: that version restricted the folder on the way, and although files
another user owns are still refused, files an administrator copied in are not.
