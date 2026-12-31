---
icon: "💽"
modules: [CheckDisk]
action: none
---
**Disk counters since boot.** The rates are unchanged; beside them there is now
what they are taken from.

- **`check_disk_io`** has `read_bytes_total`, `write_bytes_total`,
  `reads_total`, `writes_total`, `read_time_total`, `write_time_total` and, on
  Linux, `busy_time_total`.
- **Metrics.** Each disk publishes them as counters
  (`disk_io_read_bytes_total`, ...), so Prometheus can use `rate()` over any
  period. That is seven more series per disk; the `metrics` settings leave
  sections out. `_Total` has none, and `prune metrics = duplicates` now drops
  it, rather than the disk, on a host with one disk.
