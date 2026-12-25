---
icon: "🍎"
modules: [CheckDisk]
action: none
---
**`CheckDisk` is now built on macOS.** Nothing to do on Windows or Linux,
where nothing changes. The macOS package gains the module, so a Mac can be
asked about its disks the way every other host is:

```
check_drivesize "warning=used > 80%" "critical=used > 90%"
check_mount mount=/Volumes/Backup fstype=apfs
```

`check_drivesize`, `check_mount`, `check_files`, `check_single_file`,
`check_largest_files`, `check_disk_write`, `check_uncpath` (for a share that is
already mounted), the storage facts and the `disk.growth_spots` diagnostics
table work. The mount table comes from `getfsstat(2)` and the sizes from
`statfs`. A few things read differently than on Linux:

- **Volumes of one APFS container share its space.** The volumes macOS itself
  hides (`nobrowse`: Data, Preboot, VM, Update beside the system volume) are
  left out when all drives are listed, so `/` stands for the container. Name
  one with `drive=` to see it anyway.
- **`/` is read-only.** It is the sealed system volume, so `writable` is 0
  there on a healthy Mac; do not alert on it.
- **Purgeable space is not free.** `statfs` does not count what macOS could
  reclaim (local snapshots, caches), so `free` can be lower than Finder's
  figure.
- **`check_mount options` are the mount flags by name** (`rw`, `local`,
  `journaled`, `nobrowse`, ...), as macOS has no option string.
- **Protected folders.** macOS keeps Mail, Desktop, Documents and removable
  volumes from a process without Full Disk Access, root included; the file
  checks report such a folder as unreadable.

Two readers are not there yet, because the data is behind IOKit:
`check_disk_io` and `check_smart` answer `UNKNOWN` saying they have no reader
on macOS, never an empty and healthy-looking result, and `check_disk_health`
reports free space without I/O load. `CheckLogFile` is still not built on
macOS.
