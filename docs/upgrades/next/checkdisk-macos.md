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
already mounted), `check_disk_io`, `check_disk_health`, the storage facts and
the `disk.growth_spots` diagnostics table work. The mount table comes from `getfsstat(2)` and the sizes from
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

- **Disk I/O is per whole disk.** `check_disk_io` reads the IOKit block
  storage drivers, as `iostat` does, so its rows are whole disks (`disk0`, `disk4`, ...)
  and `_Total`. `check_disk_health` puts a disk's
  I/O on the rows of the volumes that live on it, through the APFS container.
  macOS counts the time spent on requests, not the time the disk was busy:
  `percent_disk_time` is that time as a share of the interval, capped at 100,
  so a disk serving requests in parallel reads busier than it would on Linux -
  100% on a fast SSD that is coping easily. Graph it, but do not alert on it:
  the default thresholds of `check_disk_io` and the load clause of
  `check_disk_health` are on latency on macOS (`total_latency > 20` warning,
  `> 50` critical, in milliseconds) where the other platforms use
  `percent_disk_time > 80` / `> 95`. A command line that sets its own
  `percent_disk_time` threshold for every host wants a latency one for the
  Macs. `queue_length` is always 0 - use `avg_queue_length`.

One reader is not there yet: `check_smart` answers `UNKNOWN` saying it has no
reader on macOS, never an empty and healthy-looking result. `CheckLogFile` is
still not built on macOS.
