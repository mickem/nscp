---
title: "Remote hosts: which servers a caller may name in a UNC path"
fixed_in: next
severity: "Low: a hardening option, off by default. Relevant on Windows where callers may pass a path to check_logfile, check_csv or the CheckDisk checks"
modules: [CheckLogFile, CheckDisk]
action: none
---
Reading a file on a share is a network logon: the agent authenticates to the
server in the path with its own account, which for a service running as
`SYSTEM` is the machine account. A caller who may name any path may therefore
name any server, and have the agent log on to a machine of the caller's
choosing. This is not new and it is not closed by default, because checking
files on a file server is a legitimate and common use - but it can now be
narrowed. `remote hosts` in `[/settings/logfile]` and `[/settings/disk]` lists
the servers a caller may name in a UNC path:

```ini
[/settings/logfile]
remote hosts = fs01, fs02.example.com
```

`*` (the default) is any server and `none` is no server. In `[/settings/disk]`
it also covers `check_uncpath` and a share named as a drive to
`check_drivesize`. A path is held against the list as written and as it
resolves, so a drive letter mapped to a share, or a link that leads to one,
counts as the server it lands on. It holds whatever `file access` is set to;
a file defined under `[/settings/logfile/files]` or `[/settings/disk/files]`
is the operator's own and is always used. A server which is not listed is
refused before anything connects to it. See
[Restricting what a check may read](../concepts/check-access.md#which-servers-a-caller-may-name).

Reaching this needs a caller who chooses the path: NRPE with
`allow arguments = true`, or a REST user not on the no-arguments
[`restricted` role](../setup/securing.md#adding-a-dedicated-user).

**What to do:** nothing required. On Windows hosts where callers may pass
arguments, set `remote hosts` to the file servers your checks actually read
from, or to `none` if they read local files only.
