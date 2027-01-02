---
title: "Facts: the volumes report their mount options"
fixed_in: next
severity: "Informational"
modules: [CheckDisk, NCPAServer]
action: none
---
Each record of the `storage.volumes` fact set now carries the options the volume
is mounted with (`options`) and the longest file name and path it takes.

This is not a vulnerability, but it changes what leaves the host. A host that
already had `storage.volumes` switched on starts reporting them after the
upgrade: on `/api/v2/facts`, in the web UI, to the fleet server when one is
configured, and under `/api/disk` of the NCPA server to whoever holds its token.
The options of a network mount can name the server's address and the account it
is mounted with (`username=` on an SMB mount). They hold no password: the kernel
leaves it out of the mount table they are read from.

`nscp ncpa install` now also switches the set on. Nothing changes on a host
where it is off, which is the default. There is no switch for the new fields
alone: set `storage.volumes = false` under `[/settings/disk/facts]` to stop
reporting them.
