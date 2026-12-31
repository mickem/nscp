---
icon: "💾"
modules: [CheckDisk, NCPAServer]
action: conditional
---
**check_drivesize on Linux and macOS: `drive=all-mounts` and `exclude-type=`, and the NCPA disk node lists the mounts NCPA lists.** `drive=*` leaves out pseudo filesystems: kernel interfaces, memory-backed ones, snap images, and on macOS the APFS volumes the system hides from the Finder. `drive=all-mounts` lists every mount whose mount point is a directory, those included. `exclude-type=` leaves filesystem types out of either one, by name or by the part before the first dot (`fuse` covers `fuse.sshfs`), before anything is read from them, so an automounter's mount is not triggered. `drive=*` itself is unchanged.

The NCPA server's `disk/logical` node off Windows now uses `drive=all-mounts`, with NCPA's own excluded types, so it lists what a real NCPA agent lists. On macOS that adds `disk/logical/|System|Volumes|Data`, the volume the user's files are on: `/` is the read-only system volume, whose used share stays low however full the disk is, so a disk check meant to catch a full Mac belongs on the Data volume. On Linux the node can now also list mounts such as `cgroup2`, `ramfs`, snap images (`squashfs`, always 100% full) and an `overlay` root in a container, as NCPA does. A walk shows more disks than before; a check on a disk that was listed already is unchanged. A mount without a device, such as `cgroup2`, has an empty `device_name`, as in NCPA, instead of `none`.
