---
icon: "📦"
modules: [packaging]
action: conditional
---
**Building from source on Linux: the systemd units go where the distribution
keeps them.** Nothing to do when installing a released package. The build now
takes the unit directory from `systemd.pc` when it is installed (`systemd-dev`
on recent Debian and Ubuntu), so the units may end up in
`/usr/lib/systemd/system` instead of `/lib/systemd/system`: check packaging
files that list the old path. Without `systemd.pc` nothing changes, and
`-DNSCP_SYSTEMD_UNITDIR=...` still overrides both.
