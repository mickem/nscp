---
title: "Facts: the os set reports the distribution, the kernel build and the time zone"
fixed_in: next
severity: "Informational"
modules: [CheckSystem, NCPAServer]
action: none
---
The `os` fact set now carries the kernel's build string (`kernel_build`), the
fields of `/etc/os-release` (`release`) and the host's time zone (`timezone`).

This is not a vulnerability, but it changes what leaves the host. A host that
already had `os` switched on starts reporting them after the upgrade: on
`/api/v2/facts`, in the web UI, to the fleet server when one is configured, and
under `/api/system` of the NCPA server to whoever holds its token. The kernel
version and the distribution's name and version were already in the set. The
time zone is new, and hints at where the host is.

Nothing changes on a host where the set is off, which is the default. There is
no switch for the new fields alone: turn the set off (`os = false` under
`[/settings/system/windows/facts]` or `[/settings/system/unix/facts]`) to stop
reporting them.
