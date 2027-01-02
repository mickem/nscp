# CheckDisk

CheckDisk can check various file and disk related things.

`CheckDisk` is provides two disk related checks one for checking size of drives and the other for checking status of files and folders.

<!-- @formatter:off -->
!!! warning "UNC and Network Paths"
    Please note that UNC and network paths are only available in each session meaning a user mounted share will not be visible to NSClient++ (since services run in their own session).
    But as long as NSClient++ can access the share you can still check it as you specify the UNC path.
    In other words the following will **NOT** work: `check_drivesize drive=m:` But the following will: `check_drivesize drive=\\myserver\\mydrive`
<!-- @formatter:on -->


## Enable module

To enable this module and allow using the commands you need to add `CheckDisk = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
CheckDisk = enabled
```

## Queries

A quick reference for all available queries (check commands) in the CheckDisk module.

**List of commands:**

A list of all available queries (check commands)

| Command                                                      | Description                                                                                                                                                                 |
|--------------------------------------------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| [check_disk_health](#check_disk_health)                      | Combined per-drive health check (free space + I/O metrics).                                                                                                                 |
| [check_disk_io](#check_disk_io)                              | Check disk I/O performance metrics (throughput, IOPS, queue length, busy time).                                                                                             |
| [check_disk_write](#check_disk_write) *(experimental)*       | Verify that a disk is writable by creating a test file, writing to it, reading it back and deleting it.                                                                     |
| [check_drivesize](#check_drivesize)                          | Check the size (free-space) of a drive or volume.                                                                                                                           |
| [check_files](#check_files)                                  | Check various aspects of a file and/or folder.                                                                                                                              |
| [check_fsrm_quota](#check_fsrm_quota) *(experimental)*       | Check File Server Resource Manager (FSRM) quota usage per folder: a volume can have free space while a user or department quota on it is full. Windows only.                |
| [check_largest_files](#check_largest_files) *(experimental)* | Find the largest files (or folders) beneath a folder. Reads the NTFS Master File Table on Windows when it can.                                                              |
| [check_mount](#check_mount) *(experimental)*                 | Check that a filesystem is mounted with the expected fstype and options.                                                                                                    |
| [check_shadowcopy](#check_shadowcopy) *(experimental)*       | Check VSS shadow-copy (Volume Shadow Copy) recency, count and shadow-storage usage per volume. Windows only.                                                                |
| [check_share](#check_share) *(experimental)*                 | Check Windows SMB shares: list them, or verify that specific required shares exist. Windows only.                                                                           |
| [check_single_file](#check_single_file)                      | Check various aspects of a single file (size, age, line count, version, ...). Simpler alternative to check_files when you only need to inspect one specific file.           |
| [check_smart](#check_smart) *(experimental)*                 | Check SMART health and predictive-failure attributes of physical drives (reallocated/pending sectors, uncorrectable errors, SSD wear, temperature).                         |
| [check_smb_client](#check_smb_client) *(experimental)*       | Check the SMB client side of remote shares: read/write latency, credit stalls and queued requests per share, from the SMB Client Shares performance counters. Windows only. |
| [check_storagepool](#check_storagepool) *(experimental)*     | Check Storage Spaces pool health and capacity. Windows only.                                                                                                                |
| [check_uncpath](#check_uncpath) *(experimental)*             | Check free space on a UNC path (server share), with optional alternate credentials.                                                                                         |

### check_disk_health

Combined per-drive health check (free space + I/O metrics).

`check_disk_health` is a combined per-disk health check. It reports three kinds
of row, each judged only on the data that is real for it:

* **Space rows** (`has_space = 1`) — one per mounted filesystem, with
  `size`/`free`/`used`/`free_pct`/`used_pct`/`user_free` and the I/O of the
  backing device.
* **I/O rows** (`has_space = 0`, `has_device = 0`) — devices/totals with no
  mounted filesystem (e.g. `_Total`), judged on `percent_disk_time` and queue.
* **Device rows** (`has_device = 1`) — one per physical disk (Windows only,
  from `MSFT_PhysicalDisk` / `MSFT_Disk`), judged on physical-disk health.

Space and I/O rows also carry the average I/O latency of the backing device
(`read_latency`, `write_latency`, `total_latency`, in **milliseconds** over the
collection interval), so a single check can join free space with the most
portable saturation signal: `"warn=total_latency > 20" "crit=total_latency > 50"`.
See `check_disk_io` for details on how latency is measured.

The space keywords have no value at all on a row without a filesystem behind it
(an I/O or device row). They render as `-`, every numeric comparison against
them is false, and they emit no performance data, so a graph of a device row
records nothing rather than a fabricated 0%. Test for it with
`free_pct = 'no space data'`, or keep using the `has_space = 1` guard.

Byte-valued keywords can be formatted and scaled with `format_bytes`,
`convert_bytes` and `scale`; see the same section under `check_disk_io`.

#### Device-state rows (Windows)

Device rows are best-effort: if the `MSFT_PhysicalDisk` / `MSFT_Disk` WMI classes
are unavailable (very old Windows, or a system with no Storage provider), no
device rows are produced and the check still reports space and I/O normally.

#### Default thresholds

By default the check is WARNING when a filesystem drops below 20% free, its disk
is over 80% busy, or a physical disk reports `Warning` health; and CRITICAL below
10% free, over 95% busy, or when a physical disk is `Unhealthy` or offline.

On macOS the load clause is on latency instead of busy time: WARNING when a
disk's `total_latency` is over 20 ms, CRITICAL over 50 ms. `percent_disk_time`
is the time spent on requests there, which adds up across requests served side
by side and reads 100% on a fast disk that is coping easily, so it is not
something to alert on. `show-default` prints the thresholds of the platform the
agent runs on.

**Jump to section:**

* [Sample Commands](#check_disk_health_samples)
* [Data sources and privileges](#check_disk_health_sources)
* [Command-line Arguments](#check_disk_health_options)
* [Filter keywords](#check_disk_health_filter_keys)


<a id="check_disk_health_samples"></a>
#### Sample Commands

**Default check:**

```
check_disk_health
OK: All disks are healthy.
'C: free_pct'=61%;20;10 'C: percent_disk_time'=2%;80;95 ...
```

**Physical-disk device health:**

`check_disk_health` appends one row per physical disk (from `MSFT_PhysicalDisk` /
`MSFT_Disk`), carrying device state. These rows are identified by `has_device = 1`
and by default go CRITICAL on an unhealthy or offline disk and WARNING on a disk
reporting `Warning` health.

```
check_disk_health "filter=has_device = 1" "detail-syntax=${friendly_name} [${media_type}]: ${health_status}, ${operational_status}"
OK: Samsung SSD 980 [SSD]: Healthy, OK, WDC WD40 [HDD]: Healthy, OK
```

Alerting only on SSD wear / disk failure across all physical disks:

```
check_disk_health "filter=has_device = 1" "crit=health_status != 'Healthy' or is_offline = 1"
CRITICAL: WDC WD40 [HDD]: Unhealthy, Unhealthy
```

Device-state keywords (populated on `has_device = 1` rows): `friendly_name`,
`serial`, `media_type` (HDD/SSD/SCM), `health_status`
(Healthy/Warning/Unhealthy/Unknown), `operational_status`, `is_offline`,
`is_readonly`, `disk_number`.



<a id="check_disk_health_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                                                                                       | Provides                                                                                               | Privilege        | Requires                                                                                                                               | Notes  |
|----------|--------------------------------------------------------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------------------------------------------------|------------------|----------------------------------------------------------------------------------------------------------------------------------------|--------|
| Windows  | WMI `Win32_PerfFormattedData_PerfDisk_LogicalDisk` / `Win32_PerfRawData_PerfDisk_LogicalDisk`, sampled by the CheckDisk background collector                 | I/O keywords (percent_disk_time, queue_length, latency, ...)                                           | *not determined* | Windows Management Instrumentation (`Winmgmt`) service                                                                                 | note 1 |
| Windows  | `GetLogicalDriveStrings`, `GetDriveType` and `GetDiskFreeSpaceEx`, sampled by the collector                                                                  | space keywords (size, free, used, free_pct, used_pct, user_free) for fixed, remote and RAM-disk drives | *not determined* |                                                                                                                                        | note 2 |
| Windows  | WMI `MSFT_PhysicalDisk` and `MSFT_Disk` (`root\Microsoft\Windows\Storage`), queried per check                                                                | device rows: health, media type, serial, friendly name, offline, read-only                             | *not determined* | Windows Management Instrumentation (`Winmgmt`) service<br>Storage Management WMI provider (`root\Microsoft\Windows\Storage` namespace) | note 3 |
| Linux    | `/proc/diskstats`, sampled by the CheckDisk background collector                                                                                             | I/O keywords (percent_disk_time, queue_length, latency, ...)                                           | none             |                                                                                                                                        | note 1 |
| Linux    | `/proc/mounts` + `statvfs`, sampled by the collector; backing device resolved through `/sys/class/block/<dev>/slaves`                                        | space keywords (size, free, used, free_pct, used_pct, user_free)                                       | none             |                                                                                                                                        | note 4 |
| macOS    | IOKit registry - the `Statistics` of every `IOBlockStorageDriver`, sampled by the CheckDisk background collector                                             | I/O keywords (percent_disk_time, latency, ...)                                                         | none             |                                                                                                                                        | note 5 |
| macOS    | `getfsstat` + `statfs`, sampled by the collector; backing disk resolved by walking the IOKit registry from the mounted device up to its block storage driver | space keywords (size, free, used, free_pct, used_pct, user_free)                                       | none             |                                                                                                                                        | note 6 |

1. *Without it:* Returns "Collector not started" when the module's collector is not running.
2. A drive `GetDiskFreeSpaceEx` cannot query is left out of the sample.
3. *Without it:* No device rows; space and I/O rows are still reported.
4. There are no device-state rows on Linux.
5. `queue_length` is always 0 on macOS. *Without it:* Returns "Collector not started" when the module's collector is not running.
6. There are no device-state rows on macOS.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_disk_health_options"></a>
#### Command-line Arguments

**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                            | Default Value                                                                                                                       |
|-------------------------------------------------------------------------------------------------------------------|-------------------------------------------------------------------------------------------------------------------------------------|
| <a id="check_disk_health_filter"></a>[filter](../common-options.md#filter)                                        | name != '_Total'                                                                                                                    |
| <a id="check_disk_health_warning"></a>[warning](../common-options.md#warning)                                     | (has_space = 1 and free_pct < 20) or percent_disk_time > 80 or (has_device = 1 and health_status = 'Warning')                       |
| <a id="check_disk_health_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                                                                     |
| <a id="check_disk_health_critical"></a>[critical](../common-options.md#critical)                                  | (has_space = 1 and free_pct < 10) or percent_disk_time > 95 or (has_device = 1 and (health_status = 'Unhealthy' or is_offline = 1)) |
| <a id="check_disk_health_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                                                                     |
| <a id="check_disk_health_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                                                                     |
| <a id="check_disk_health_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                                                               |
| <a id="check_disk_health_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                                                               |
| <a id="check_disk_health_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | critical                                                                                                                            |
| <a id="check_disk_health_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                                                                     |
| <a id="check_disk_health_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                                                               |
| <a id="check_disk_health_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                                                                   |
| <a id="check_disk_health_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                                                                  |
| <a id="check_disk_health_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All disks are healthy.                                                                                                   |
| <a id="check_disk_health_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      |                                                                                                                                     |
| <a id="check_disk_health_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name}: ${free_pct} free, ${percent_disk_time}% busy, q=${queue_length} iops=${iops}                                               |
| <a id="check_disk_health_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                                                                                                                             |
| <a id="check_disk_health_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                                                               |
| <a id="check_disk_health_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                                                                     |
| <a id="check_disk_health_c"></a>[c](../common-options.md#c)                                                       |                                                                                                                                     |
| <a id="check_disk_health_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                                                                     |
| <a id="check_disk_health_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                                                                  |
| <a id="check_disk_health_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                                                                     |
| <a id="check_disk_health_w"></a>[w](../common-options.md#w)                                                       |                                                                                                                                     |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_disk_health_filter_keys"></a>
#### Filter keywords

| Option              | Description                                                                                                        |
|---------------------|--------------------------------------------------------------------------------------------------------------------|
| convert_bytes()     | Convert a byte count to a specific unit and return the numeric value (1024-based). Useful in thresholds.           |
| disk_number         | Physical disk number/index (device rows)                                                                           |
| format_bytes()      | Format a number as a human-readable byte string.                                                                   |
| format_number()     | Render a number with a fixed number of decimals, using the check's decimal and thousands separators.               |
| free                | Free disk space in bytes (I/O-only rows have none)                                                                 |
| free_pct            | Percentage of free disk space (I/O-only rows have none)                                                            |
| friendly_name       | Physical disk friendly name (device rows)                                                                          |
| has_device          | 1 if the row carries physical-disk device state (a per-disk row), 0 otherwise (guard; no perfdata)                 |
| has_space           | 1 if the row has filesystem space data, 0 for I/O-only rows (e.g. _Total or a disk with no mounted filesystem)     |
| health_status       | Physical disk health: Healthy, Warning, Unhealthy or Unknown (device rows)                                         |
| iops                | Total IOPS (reads + writes)                                                                                        |
| is_offline          | 1 if the physical disk is offline (device rows)                                                                    |
| is_readonly         | 1 if the physical disk is read-only (device rows)                                                                  |
| media_type          | Physical disk media type: HDD, SSD, SCM or Unspecified (device rows)                                               |
| name                | Drive name (e.g. C:, D:, _Total)                                                                                   |
| operational_status  | Physical disk operational status, synthesised single value: Offline, OK, or the health string (device rows)        |
| percent_disk_time   | Percent of time the disk is busy                                                                                   |
| percent_idle_time   | Percent of time the disk is idle                                                                                   |
| queue_length        | Current disk queue length                                                                                          |
| read_bytes_per_sec  | Bytes read per second                                                                                              |
| read_latency        | Average read latency in milliseconds (over the collection interval)                                                |
| reads_per_sec       | Read IOPS                                                                                                          |
| scale()             | Divide a value by a divisor. Useful for arbitrary unit conversions (e.g. decimal Mbps with scale(value, 1000000)). |
| serial              | Physical disk serial number (device rows)                                                                          |
| size                | Total disk size in bytes (I/O-only rows have none)                                                                 |
| split_io_per_sec    | Split I/O operations per second                                                                                    |
| total_bytes_per_sec | Total bytes per second (read + write)                                                                              |
| total_latency       | Average latency per I/O (read + write) in milliseconds (over the collection interval)                              |
| used                | Used disk space in bytes (I/O-only rows have none)                                                                 |
| used_pct            | Percentage of used disk space (I/O-only rows have none)                                                            |
| user_free           | Free disk space available to current user in bytes (I/O-only rows have none)                                       |
| write_bytes_per_sec | Bytes written per second                                                                                           |
| write_latency       | Average write latency in milliseconds (over the collection interval)                                               |
| writes_per_sec      | Write IOPS                                                                                                         |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_disk_io

Check disk I/O performance metrics (throughput, IOPS, queue length, busy time).

`check_disk_io` reports disk I/O activity per logical disk (Windows) or per
physical block device (Linux, macOS), plus a `_Total` row aggregating all disks. The
data comes from a background collector that samples every 10 seconds (the
`collection interval` setting), so each check reads the most recent interval.

The keywords fall into three groups:

* **Load** — `reads_per_sec`, `writes_per_sec`, `iops`, `read_bytes_per_sec`,
  `write_bytes_per_sec`, `total_bytes_per_sec`, `split_io_per_sec`: how much
  work the disk is doing. These have no universally meaningful thresholds — a
  healthy datastore may sustain thousands of IOPS while a saturated one
  struggles at hundreds. Operations per second have up to three decimals on
  Linux and macOS, so a disk that does one read in ten seconds reads 0.1. On
  Windows they are whole numbers, as bytes per second are everywhere.
* **Saturation** — `percent_disk_time`, `percent_idle_time`, `queue_length`,
  and the latency keywords (`read_latency`, `write_latency`, `total_latency`,
  in milliseconds): whether the storage is keeping up.
* **Counters since boot** — `read_bytes_total`, `write_bytes_total`,
  `reads_total`, `writes_total`, and in milliseconds `read_time_total`,
  `write_time_total` and on Linux `busy_time_total`: what the rates are taken
  from, for a graph or a report of how much a disk has written.

#### Counters since boot

The counters only grow, so a threshold on one stays exceeded until the machine
is restarted. On `_Total` they are added up over the disks there are, so that
sum falls when a disk is removed.

A counter that is not known is `unknown`, and no threshold matches it:
`busy_time_total` outside Linux and on `_Total`, and all of them on Windows
when the raw performance counters cannot be read.

The Linux kernel keeps the three times as 32-bit milliseconds, so they start
over after some 49 days of accrued time. The bytes and operations do not.

Windows counts the operations in 32 bits, so there `reads_total` and
`writes_total` start over at 4294967296. The bytes and times do not.

#### Latency keywords

Average latency per I/O is the most portable saturation signal: it is
independent of the workload shape and comparable across machines. As a rule of
thumb, sustained latencies above ~20 ms suggest the storage is struggling and
above ~50 ms indicate a real problem. The values are averages over the
collection interval and read `0` when no I/O of that kind occurred (and on the
first sample after startup).

On Windows latency is computed from the raw `Avg. Disk sec/Read|Write|Transfer`
performance counters; on Linux from `/proc/diskstats` and on macOS from the
IOKit block storage driver statistics (time spent reading/writing divided by
operations completed).

One accuracy caveat: the underlying counters are 32-bit and accrue time per
*in-flight* operation, so on a disk under sustained very heavy load (high queue
depth) they can wrap more than once within a long sampling window, which
understates the reported latency. Perfmon has the same limitation and avoids it
by sampling every second — if you monitor extremely busy disks, lower the
module's `collection interval` accordingly:

```ini
[/settings/disk]
collection interval=2s
```

#### Formatting byte values

The byte-rate keywords are plain byte counts, and the filter language has no
arithmetic of its own, so three functions are available in both `detail-syntax`
and threshold expressions:

| Function                     | Description                                                                          |
|------------------------------|--------------------------------------------------------------------------------------|
| `format_bytes(value)`        | Human-readable string, auto-scaled to B/KB/MB/GB/... (1024-based).                   |
| `format_bytes(value,unit)`   | Human-readable string in a fixed unit (`B`, `K`/`KB`, `M`/`MB`, `G`/`GB`, `T`/`TB`). |
| `convert_bytes(value,unit)`  | The numeric value in that unit — use it in `warn`/`crit`.                            |
| `scale(value,divisor)`       | Plain division, for units the byte helpers do not cover (e.g. decimal Mbps).         |

```
check_disk_io "detail-syntax=%(name): %(format_bytes(total_bytes_per_sec))/s" "warn=convert_bytes(total_bytes_per_sec,'MB') > 100"
OK: C:: 20.95MB/s, D:: 1.10MB/s
```

Write the argument list without a space after the comma: the command-line
client splits an argument on whitespace, so `format_bytes(value, 'MB')` is
passed as two tokens and the option fails to parse. Over REST, and in
`nsclient.ini`, both spellings work.

#### Performance data labels

`percent_disk_time` is what this check is about, so it is graphed under the bare
drive name — `'C:'` — as it always has been. Every other keyword adds its own:
`'C:_queue_length'`, `'C:_total_latency'`, `'C:_iops'` and so on, one series per
keyword rather than several sharing the drive name. `check_disk_health` works
the same way with `free_pct` as its primary metric.

The name a keyword is graphed under does not depend on what else the query asks
for, so a graph template can rely on it. Override the pieces per keyword with
`perf-config`:

```
check_disk_io "perf-config=percent_disk_time(suffix:_busy)"
```

#### macOS

The rows are the whole disks IOKit keeps statistics for, by their BSD name
(`disk0`, `disk4`), the same set `iostat` lists. Partitions and APFS volumes have no row of their own;
`check_disk_health` shows a disk's I/O on the volumes that live on it.

macOS counts bytes, operations and the time spent on requests, but not how
long the disk had anything outstanding, so three keywords are derived
differently there:

| Keyword | On macOS |
|---------|----------|
| `avg_queue_length` | Time spent on requests over the interval: the average number in service. |
| `percent_disk_time` | That same share as a percentage, capped at 100. Requests served side by side add up, so a fast disk under parallel load reads busier than Linux would report it. |
| `queue_length` | Always 0: there is no count of requests outstanding at the moment of the sample. |

`split_io_per_sec` is 0, as on Linux. Latency and the byte and operation
rates mean what they mean elsewhere.

Because `percent_disk_time` reads 100% on a fast disk that is serving many
requests at once and coping easily, it is a figure to graph on macOS, not one
to alert on. The default thresholds are therefore on latency there:
`warning=total_latency > 20` and `critical=total_latency > 50` (milliseconds),
where the other platforms default to `percent_disk_time > 80` and `> 95`.
`-w` and `-c` still bound `percent_disk_time`, as everywhere.

A rate needs two samples at least half a second apart. Until the collector
has them - the first interval after the agent starts - every disk reads idle.

**Jump to section:**

* [Sample Commands](#check_disk_io_samples)
* [Data sources and privileges](#check_disk_io_sources)
* [Command-line Arguments](#check_disk_io_options)
* [Filter keywords](#check_disk_io_filter_keys)


<a id="check_disk_io_samples"></a>
#### Sample Commands

**Alerting on average I/O latency:**

Average latency per I/O is the most portable "is the storage keeping up?"
signal: thresholds of ~20 ms (warning) and ~50 ms (critical) are meaningful
regardless of workload or hardware. Values are in milliseconds.

```
check_disk_io "warn=total_latency > 20" "crit=total_latency > 50"
OK: C:: 11% busy, read=21967407B/s write=17167107B/s q=0, HarddiskVolume4: 0% busy, read=0B/s write=0B/s q=0, ...
'C:_total_latency'=0.172447ms;20;50 'HarddiskVolume4_total_latency'=0ms;20;50 ...
```

**Separate read/write latency for a single disk:**

```
check_disk_io "filter=name = 'C:'" "warn=read_latency > 20 or write_latency > 20" "crit=read_latency > 50 or write_latency > 50" "detail-syntax=${name}: r=${read_latency}ms w=${write_latency}ms"
OK: C:: r=4.08798ms w=1.47571ms
'C:_read_latency'=4.08798ms;20;50 'C:_write_latency'=1.47571ms;20;50
```

Latency is averaged over the collector's sampling interval (10 seconds by
default) and reads `0` when no I/O of that kind occurred during the interval —
including the very first interval after startup.

**What a disk has read and written since boot:**

```
check_disk_io "filter=name = 'vda'" "warn=none" "crit=none" "detail-syntax=${name}: read %(format_bytes(read_bytes_total)) in ${reads_total} operations, written %(format_bytes(write_bytes_total)) in ${writes_total}"
OK: vda: read 2.568GB in 143147 operations, written 11.248GB in 46240
```

**Alerting on a busy disk (default thresholds):**

The default check goes WARNING above 80% disk time and CRITICAL above 95%:

```
check_disk_io
OK: All disk I/O seems ok.
'C:'=2%;80;95 'HarddiskVolume4'=0%;80;95 ...
```



<a id="check_disk_io_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                                                                                        | Provides                                                                                                                         | Privilege        | Requires                                               | Notes  |
|----------|---------------------------------------------------------------------------------------------------------------------------------------------------------------|----------------------------------------------------------------------------------------------------------------------------------|------------------|--------------------------------------------------------|--------|
| Windows  | WMI `Win32_PerfFormattedData_PerfDisk_LogicalDisk` and `Win32_PerfRawData_PerfDisk_LogicalDisk` (`root\CIMV2`), sampled by the CheckDisk background collector | per logical disk throughput, IOPS, queue length, busy/idle time, split I/O, latency, bytes, operations and time spent since boot | *not determined* | Windows Management Instrumentation (`Winmgmt`) service | note 1 |
| Linux    | `/proc/diskstats`, sampled by the CheckDisk background collector                                                                                              | per block device throughput, IOPS, queue length, busy time, latency, bytes, operations and time spent since boot                 | none             |                                                        | note 1 |
| macOS    | IOKit registry - the `Statistics` of every `IOBlockStorageDriver`, sampled by the CheckDisk background collector                                              | per whole disk throughput, IOPS, latency, average queue length, busy share, bytes, operations and time spent since boot          | none             |                                                        | note 2 |

1. *Without it:* Returns "Collector not started" when the module's collector is not running.
2. The same counters `iostat` reads. There is no instantaneous queue length; `percent_disk_time` is the time spent on requests as a share of the interval. *Without it:* Returns "Collector not started" when the module's collector is not running.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_disk_io_options"></a>
#### Command-line Arguments

        
        
| Option                | Default Value | Description                                                                                                     |
|-----------------------|---------------|-----------------------------------------------------------------------------------------------------------------|
| [w](#check_disk_io_w) | 80            | Short form of warning: -w N is the same as warning="percent_disk_time > N" and replaces the default warning.    |
| [c](#check_disk_io_c) | 95            | Short form of critical: -c N is the same as critical="percent_disk_time > N" and replaces the default critical. |



<h5 id="check_disk_io_w">w:</h5>

Short form of warning: -w N is the same as warning="percent_disk_time > N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `80`

<h5 id="check_disk_io_c">c:</h5>

Short form of critical: -c N is the same as critical="percent_disk_time > N" and replaces the default critical.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `95`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                        | Default Value                                                                                                        |
|---------------------------------------------------------------------------------------------------------------|----------------------------------------------------------------------------------------------------------------------|
| <a id="check_disk_io_filter"></a>[filter](../common-options.md#filter)                                        | name != '_Total'                                                                                                     |
| <a id="check_disk_io_warning"></a>[warning](../common-options.md#warning)                                     | percent_disk_time > 80                                                                                               |
| <a id="check_disk_io_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                                                      |
| <a id="check_disk_io_critical"></a>[critical](../common-options.md#critical)                                  | percent_disk_time > 95                                                                                               |
| <a id="check_disk_io_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                                                      |
| <a id="check_disk_io_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                                                      |
| <a id="check_disk_io_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                                                |
| <a id="check_disk_io_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                                                |
| <a id="check_disk_io_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | critical                                                                                                             |
| <a id="check_disk_io_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                                                      |
| <a id="check_disk_io_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                                                |
| <a id="check_disk_io_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                                                    |
| <a id="check_disk_io_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                                                   |
| <a id="check_disk_io_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All disk I/O seems ok.                                                                                    |
| <a id="check_disk_io_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      |                                                                                                                      |
| <a id="check_disk_io_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name}: ${percent_disk_time}% busy, read=${read_bytes_per_sec}B/s write=${write_bytes_per_sec}B/s q=${queue_length} |
| <a id="check_disk_io_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                                                                                                              |
| <a id="check_disk_io_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                                                |
| <a id="check_disk_io_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                                                      |
| <a id="check_disk_io_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                                                      |
| <a id="check_disk_io_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                                                   |
| <a id="check_disk_io_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                                                      |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_disk_io_filter_keys"></a>
#### Filter keywords

| Option              | Description                                                                                                        |
|---------------------|--------------------------------------------------------------------------------------------------------------------|
| busy_time_total     | Milliseconds the disk had anything outstanding since boot (Linux; unknown elsewhere and on _Total)                 |
| convert_bytes()     | Convert a byte count to a specific unit and return the numeric value (1024-based). Useful in thresholds.           |
| format_bytes()      | Format a number as a human-readable byte string.                                                                   |
| format_number()     | Render a number with a fixed number of decimals, using the check's decimal and thousands separators.               |
| iops                | Total IOPS (reads + writes)                                                                                        |
| name                | Logical disk name (e.g. C:, D:, _Total)                                                                            |
| percent_disk_time   | Percent of time the disk is busy                                                                                   |
| percent_idle_time   | Percent of time the disk is idle                                                                                   |
| queue_length        | Current disk queue length                                                                                          |
| read_bytes_per_sec  | Bytes read per second                                                                                              |
| read_bytes_total    | Bytes read since boot                                                                                              |
| read_latency        | Average read latency in milliseconds (over the collection interval)                                                |
| read_time_total     | Milliseconds spent on reads since boot, added up over reads served side by side                                    |
| reads_per_sec       | Read IOPS                                                                                                          |
| reads_total         | Read operations since boot                                                                                         |
| scale()             | Divide a value by a divisor. Useful for arbitrary unit conversions (e.g. decimal Mbps with scale(value, 1000000)). |
| split_io_per_sec    | Split I/O operations per second                                                                                    |
| total_bytes_per_sec | Total bytes per second (read + write)                                                                              |
| total_latency       | Average latency per I/O (read + write) in milliseconds (over the collection interval)                              |
| write_bytes_per_sec | Bytes written per second                                                                                           |
| write_bytes_total   | Bytes written since boot                                                                                           |
| write_latency       | Average write latency in milliseconds (over the collection interval)                                               |
| write_time_total    | Milliseconds spent on writes since boot, added up over writes served side by side                                  |
| writes_per_sec      | Write IOPS                                                                                                         |
| writes_total        | Write operations since boot                                                                                        |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_disk_write

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Verify that a disk is writable by creating a test file, writing to it, reading it back and deleting it.

#### About `check_disk_write`

`check_disk_write` verifies that a disk (or folder, network share, mount point,
…) is actually writable by performing a full write round-trip: it creates a
test file at the given path, writes a recognizable data pattern to it, flushes
the data through the OS cache to the device (`fsync` on Unix, `_commit` on
Windows), reads the file back and verifies the content, and finally deletes the
file again. Any failure along the way — permission denied, read-only or full
filesystem, data that does not read back as written, a file that cannot be
deleted — is **CRITICAL** out of the box. It works the same on Windows and
Unix.

Behaviour at a glance:

* `file=<path>` (alias `path=`) is the test file to create. Point it at a file
  name on the disk you want to verify (e.g. `D:\temp\probe.dat` or
  `/mnt/backup/probe.dat`). The file is deleted again after the test.
* The check **refuses to touch a file that already exists** — a leftover or
  unrelated file at the target path is reported as CRITICAL instead of being
  overwritten and deleted.
* `size=<bytes>` is how much data to write, either in plain bytes or with a
  byte unit (`512`, `64k`, `1M`). The default is `1k` and the maximum is `1M`
  — the check is a quick probe, not a benchmark. Write more than the default
  when you also want the timing keywords to say something meaningful about
  disk performance.

Default thresholds: **critical** `has_issues = 1` (no default warning). Add
time thresholds (e.g. `warning=total_time > 1000`) to also alert on a disk that
is still writable but slow; keywords used in thresholds are emitted as
performance data.

**Jump to section:**

* [Sample Commands](#check_disk_write_samples)
* [Data sources and privileges](#check_disk_write_sources)
* [Command-line Arguments](#check_disk_write_options)
* [Filter keywords](#check_disk_write_filter_keys)


<a id="check_disk_write_samples"></a>
#### Sample Commands

**Verify that a disk is writable (write, read back and delete a 1k test file):**

```
check_disk_write file=/tmp/nscp-write-test.dat
OK: /tmp/nscp-write-test.dat: wrote and read back 1024 bytes in 4ms
```

On Windows use a path on the drive you want to test:

```
check_disk_write file=D:\temp\nscp-write-test.dat
OK: D:\temp\nscp-write-test.dat: wrote and read back 1024 bytes in 4ms
```

**Write more data (up to the 1M maximum) and alert when the round-trip gets slow:**

```
check_disk_write file=/tmp/nscp-write-test.dat size=1M "warning=total_time > 1000" "critical=total_time > 5000"
OK: /tmp/nscp-write-test.dat: wrote and read back 1048576 bytes in 8ms|'/tmp/nscp-write-test.dat total_time'=8ms;1000;5000
```

**A target that cannot be written to is CRITICAL:**

```
check_disk_write file=/root/nscp-write-test.dat
CRITICAL: /root/nscp-write-test.dat: failed to create file: Permission denied
```

```
check_disk_write file=/no/such/dir/nscp-write-test.dat
CRITICAL: /no/such/dir/nscp-write-test.dat: failed to create file: No such file or directory
```

**The check never touches a file it did not create itself:**

```
check_disk_write file=/tmp/nscp-existing.dat
CRITICAL: /tmp/nscp-existing.dat: file already exists (refusing to overwrite it)
```

**Check via NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_disk_write --argument "file=/data/nscp-write-test.dat" --argument "size=1M"
OK: /data/nscp-write-test.dat: wrote and read back 1048576 bytes in 9ms
```



<a id="check_disk_write_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                                            | Provides                                         | Privilege   | Notes  |
|----------|-------------------------------------------------------------------------------------------------------------------|--------------------------------------------------|-------------|--------|
| Windows  | Test file at `file=`: exclusive create (`_sopen_s` with `_O_EXCL`), write, flush and `_commit`, read back, delete | write_time, total_time, size, issues, has_issues | conditional | note 1 |
| Linux    | Test file at `file=`: exclusive create (`fopen` mode `wbx`), write, `fflush` + `fsync`, read back, `remove`       | write_time, total_time, size, issues, has_issues | conditional | note 2 |
| macOS    | Test file at `file=`: exclusive create (`fopen` mode `wbx`), write, `fflush` + `fsync`, read back, `remove`       | write_time, total_time, size, issues, has_issues | conditional | note 2 |

1. Needs create, write and delete permission in the target folder for the agent's account. Paths are also held against `file access` in `[/settings/disk]`. *Without it:* The failing step is recorded in `issues` (e.g. "failed to create file: ..."), which is CRITICAL by default.
2. Needs create, write and delete permission in the target directory for the agent's account. Paths are also held against `file access` in `[/settings/disk]`. *Without it:* The failing step is recorded in `issues` (e.g. "failed to create file: ..."), which is CRITICAL by default.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_disk_write_options"></a>
#### Command-line Arguments

<a id="check_disk_write_file"></a>
<a id="check_disk_write_path"></a>

        
        
        
        
        
| Option                         | Default Value | Description                                                                                                                                                         |
|--------------------------------|---------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| file                           |               | The test file to create (must not already exist; it is deleted after the test).                                                                                     |
| path                           |               | Alias for file.                                                                                                                                                     |
| [size](#check_disk_write_size) | 1k            | The amount of data to write, in bytes or with a byte unit (e.g. 512, 4k, 1M). Maximum is 1M.                                                                        |
| [w](#check_disk_write_w)       |               | Short form of warning: -w N is the same as warning="total_time > N*1000" and replaces the default warning.                                                          |
| [c](#check_disk_write_c)       |               | Short form of critical: -c N is the same as critical="total_time > N*1000 or has_issues = 1": the default critical with its bound moved, the other conditions stay. |



<h5 id="check_disk_write_size">size:</h5>

The amount of data to write, in bytes or with a byte unit (e.g. 512, 4k, 1M). Maximum is 1M.

*Default Value:* `1k`

<h5 id="check_disk_write_w">w:</h5>

Short form of warning: -w N is the same as warning="total_time > N*1000" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).


<h5 id="check_disk_write_c">c:</h5>

Short form of critical: -c N is the same as critical="total_time > N*1000 or has_issues = 1": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).



**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                           | Default Value           |
|------------------------------------------------------------------------------------------------------------------|-------------------------|
| <a id="check_disk_write_filter"></a>[filter](../common-options.md#filter)                                        |                         |
| <a id="check_disk_write_warning"></a>[warning](../common-options.md#warning)                                     |                         |
| <a id="check_disk_write_warn"></a>[warn](../common-options.md#warn)                                              |                         |
| <a id="check_disk_write_critical"></a>[critical](../common-options.md#critical)                                  | has_issues = 1          |
| <a id="check_disk_write_crit"></a>[crit](../common-options.md#crit)                                              |                         |
| <a id="check_disk_write_ok"></a>[ok](../common-options.md#ok)                                                    |                         |
| <a id="check_disk_write_debug"></a>[debug](../common-options.md#debug)                                           | false                   |
| <a id="check_disk_write_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                   |
| <a id="check_disk_write_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                 |
| <a id="check_disk_write_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                         |
| <a id="check_disk_write_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                   |
| <a id="check_disk_write_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                       |
| <a id="check_disk_write_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}      |
| <a id="check_disk_write_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(list)      |
| <a id="check_disk_write_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No write test performed |
| <a id="check_disk_write_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | %(path): %(message)     |
| <a id="check_disk_write_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | %(path)                 |
| <a id="check_disk_write_show-query"></a>[show-query](../common-options.md#show-query)                            | false                   |
| <a id="check_disk_write_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                         |
| <a id="check_disk_write_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                         |
| <a id="check_disk_write_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                      |
| <a id="check_disk_write_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                         |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_disk_write_filter_keys"></a>
#### Filter keywords

| Option     | Description                                                                            |
|------------|----------------------------------------------------------------------------------------|
| has_issues | 1 when the write test failed, else 0                                                   |
| issues     | Human-readable description of any problems found (empty when the write test succeeded) |
| message    | Human readable outcome of the write test                                               |
| path       | Path of the test file                                                                  |
| read_time  | Time spent reading back and verifying the file (ms)                                    |
| size       | Number of bytes written to (and read back from) the test file                          |
| total_time | Total time for the create/write/read/delete cycle (ms)                                 |
| write_time | Time spent creating, writing and flushing the file to disk (ms)                        |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_drivesize

Check the size (free-space) of a drive or volume.

#### Optional mounts (`ignore-missing`)

By default a drive named with `drive=` that does not exist fails the whole
check:

```
check_drivesize drive=/data
Drive /data was not found
```

That is right when the mount is supposed to be there, and wrong when it is not
— a removable volume, a filesystem mounted only on some hosts of a group, a
share that is attached on demand. `ignore-missing=true` drops such drives
instead:

```
check_drivesize drive=/data ignore-missing=true
OK: No drives found
```

Drives that *do* exist are still checked normally, so mixing the two in one
call works and the missing one simply contributes nothing:

```
check_drivesize drive=/ drive=/data ignore-missing=true "warn=used > 90%" "crit=used > 95%"
OK All 1 drive(s) are ok|'/ used'=43.555GB;906.169;956.511;0;1006.854 '/ used %'=4%;90;95;0;100
```

**`ignore-missing=true` implies `empty-state=ok`.** Without that, a check whose
drives are *all* missing would report UNKNOWN — trading a false CRITICAL for a
false UNKNOWN, which still pages someone. Only the default is changed, so
asking for something else explicitly still wins:

```
check_drivesize drive=/data ignore-missing=true empty-state=warning
WARNING: No drives found
```

**On Windows, `require=` is unaffected.** Listing a drive there is an explicit
assertion that it is present, so it stays CRITICAL when absent even under
`ignore-missing` — which is the whole point of listing it. Use `drive=` +
`ignore-missing` for optional volumes and `require=` for mandatory ones; they
compose in one call.

The same option exists on [`check_files`](#check_files) (for scan paths) and
[`check_single_file`](#check_single_file) (for the file itself).

#### Time until full (`full_in`, `rate`)

Percent thresholds answer "how full is the disk", but a capacity alert is
really asking "how long until it *is* full" — a 4 TB volume at 91% may have
months left while a 10 GB volume at 70% has hours. The trend keywords
(`full_in`, `rate`, `trend_span`, `trend_samples`) answer that question
directly. Thresholds on `full_in` take duration literals:

```
check_drivesize "warn=full_in < 5d" "crit=full_in < 12h"
```

The estimate is an ordinary least-squares regression of used bytes over the
`trend-window` (default 24h), fed by the CheckDisk background collector which
keeps one sample per `trend interval` (default 5m) for `trend retention`
(default 7d) per drive — the same approach as Prometheus `predict_linear` and
Zabbix `timeleft`. History survives agent restarts (persisted hourly and on
shutdown at 30-minute granularity), and a filesystem resize discards the
now-meaningless history for that drive.

**Window choice is the sawtooth knob.** Over a window spanning several
cleanup cycles (log rotation etc.) the regression measures the *net* growth,
which is what capacity planning wants; a short window inside one cycle
reports the burst rate, which is what "something is filling the disk right
now" wants. Both are legitimate; pick per check:

```
check_drivesize "crit=full_in < 2h" trend-window=30m   # burst detector
check_drivesize "warn=full_in < 5d" trend-window=24h   # capacity planning
```

**`never` vs `unknown`.** `full_in`/`rate` are optional numbers: while the
drive is shrinking, flat, or has no usable history yet (fewer than 3 samples
or less than 3x the sampling interval of span — 15 minutes at the default
cadence), they simply have no value. A missing value satisfies *no* numeric
threshold (`full_in < 12h` is false on a shrinking disk, in both directions),
renders as `never` (`full_in`) / `unknown` (`rate`), and emits no perfdata.
`full_in = 'never'` matches exactly when there is no projection; use
`trend_span`/`trend_samples` to tell "no data yet" apart from "not growing",
e.g. `warn=trend_span < 1h`.

With `total=true` the total row reports the **minimum** `full_in` across the
matched drives (the soonest-full disk is the one that matters) and the sum of
their rates.

The collector can be tuned or disabled under `/settings/disk`:
`trend interval`, `trend retention`, and `trend` in the `disable` list
(disabling `disk_free` disables trends too, since they ride on the same
fetch). Without a collector the keywords stay at their no-value forms.

#### A sudden jump (`used_change_1h`, `used_change_24h`)

`full_in` and `rate` describe a trend; a runaway log, a dump or a backup
written to the wrong volume is a step, and the regression smooths it over.
`used_change_1h` and `used_change_24h` are the step itself: how many bytes of
used space the drive gained over the last hour and the last day, negative when
space was freed. Thresholds take size units:

```
check_drivesize "warn=used_change_1h > 2G" "crit=used_change_1h > 10G"
```

Both come from a second, small history the collector keeps per drive, in
memory only: one sample a minute for the last hour and one an hour for the
last day, spaced on a monotonic clock. A value is the latest sample's used
bytes minus those of the newest sample at least the window old — two real
readings, nothing interpolated — so the hour covers 60 to 70 minutes and the
day 24 to 26 hours. They describe the drive as of the collector's last sample
(10 seconds old at the default `collection interval`), not the instant the
check runs.

**Until a full window of history exists the value is `unknown`.** That is an
hour (a day) after the agent started, or after the drive appeared or changed
size. A settings reload keeps the history; a restart starts it over, since
nothing is persisted. While it is `unknown` the
keyword fires no threshold in either direction and emits no perfdata, exactly
like `rate`; `filter=used_change_1h = 'unknown'` selects the drives that have
no value yet. A gap in the collector's sampling longer than the slack (10
minutes for the hour, 2 hours for the day) makes the value `unknown` again
rather than stretch it over a longer period than its name says. Without the
collector — a one-shot `nscp client` query, or `disable = disk_free` — both
are always `unknown`.

With `total=true` the total row adds up the changes of the drives that have
one. The same values are published as the `disk.free.<drive>.used_change_1h`
and `used_change_24h` metrics, which are absent (rather than 0) for as long as
the keywords are `unknown`.

#### macOS

The drives come from `getfsstat(2)` and their sizes from `statfs`. Volumes of
one APFS container share its space, so each reports the container's size and
free space; the ones macOS itself hides (`nobrowse`: the Data, Preboot, VM and
Update volumes beside the system volume) are left out when all drives are
listed, and `/` stands for the container. Name one with `drive=` to check it
anyway. `/` is the sealed system volume and is always read-only (`writable`
is 0). Space macOS could reclaim on demand (purgeable: local snapshots,
caches) is not counted as free, so `free` can be lower than the figure Finder
shows.

**Jump to section:**

* [Sample Commands](#check_drivesize_samples)
* [Data sources and privileges](#check_drivesize_sources)
* [Command-line Arguments](#check_drivesize_options)
* [Filter keywords](#check_drivesize_filter_keys)


<a id="check_drivesize_samples"></a>
#### Sample Commands

To check the size of **the C:\ drive** and **make sure it has at least 10% free** space:

```
check_drivesize "crit=free<10%" drive=c:
L     client CRITICAL: c:: 205GB/223GB used
L     client  Performance data: 'c: free'=18GB;0;22;0;223 'c: free %'=8%;0;9;0;100
```

To check the size of **all the drives** and make sure it has at least 10% free space:

```
check_drivesize "crit=free<10%" drive=*
L     client OK: All drives ok
L     client  Performance data: 'C:\ free'=18GB;0;2;0;223 'C:\ free %'=8%;0;0;0;100 'D:\ free'=18GB;0;4;0;465 'D:\ free %'=3%;0;0;0;100 'M:\ free'=83GB;0;27;0;2746 'M:\ free %'=3%;0;0;0;100
```

To scan **all drives** but **require that specific drives are present** — going
CRITICAL if a mandatory drive is missing:

```
    check_drivesize drive=* require=D: require=E: "crit=free<10%"
CRITICAL: Required drive(s) not found: E: | OK: All drives ok
```

`require` (alias `mandatory-drives`) can be repeated and matches by drive letter
(with or without the trailing colon), volume label, or volume id. It is the one
`UsedPartitionSpace` feature gap that wildcard scanning alone could not cover:
`drive=*` silently reports OK when an expected disk has vanished, whereas
`require=` makes that a hard CRITICAL.

To check the size of all the drives and **display all values, not just problems**:

```
check_drivesize drive=* --show-all
L     client CRITICAL: c:: 205GB/223GB used
L     client  Performance data: 'c: free'=18GB;0;22;0;223 'c: free %'=8%;0;9;0;100
```

To check the size of all the drives and **return the value in gigabytes**. 
By default, units on performance data will be scaled to "something appropriate":

```
check_drivesize "perf-config=*(unit:g)"
L        cli CRITICAL: CRITICAL C:\\: 208.147GB/223.471GB used, D:\\: 399.607GB/465.759GB used
L        cli  Performance data: 'C:\ used'=0.00019g;0.00017;0.00019;0;0.00021 'C:\ used %'=93%;79;89;0;100 'D:\ used'=0.00038g;0.00035;0.00039;0;0.00044 'D:\ used %'=85%;79;89;0;100 'E:\ used'=0g;0;0;0;0 '\\?\Volume{d458535f-27c7-11e4-be66-806e6f6e6963}\ used'=0g;0;0;0;0 '\\?\Volume{d458535f-27c7-11e4-be66-806e6f6e6963}\ used %'=33%;79;89;0;100
```

To check the size of **a mounted volume** (c:\volume_test) and **make sure it has 1M free** space **warn if free space is less than 10M**:

```
   check_drivesize "crit=free<1M" "warn=free<10M" drive=c:\\volume_test
   C:: Total: 74.5G - Used: 71.2G (95%) - Free: 3.28G (5%) < critical,C:;5%;10;5;
```

To check the size of **all volumes** and **make sure they have 1M space free**:

```
check_drivesize "crit=free<1M" drive=all-volumes
L     client OK: All drives ok
L     client  Performance data: 'C:\ free'=18GB;0;2;0;223 'C:\ free %'=8%;0;0;0;100 'D:\ free'=18GB;0;4;0;465 'D:\ free %'=3%;0;0;0;100 'E:\ free'=0B;0;0;0;0 'F:\ free'=0B;0;0;0;0
```

To check the size of **all fixed and network drives** and make sure they have at least 1gig free space:

```
check_drivesize "crit=free<1g" drive=* "filter=type in ('fixed', 'remote')"
L     client OK: All drives ok
L     client  Performance data: 'C:\ free'=18GB;0;2;0;223 'C:\ free %'=8%;0;0;0;100 'D:\ free'=18GB;0;4;0;465 'D:\ free %'=3%;0;0;0;100 'M:\ free'=83GB;0;27;0;2746 'M:\ free %'=3%;0;0;0;100
```


To check **all fixed and network drives but ignore C and F**:

```
check_drivesize "crit=free<1g" drive=* "filter=type in ('fixed', 'remote')" exclude=C:\\ exclude=D:\\
L     client OK: All drives ok
L     client  Performance data: 'M:\ free'=83GB;0;27;0;2746 'M:\ free %'=3%;0;0;0;100
```

To **restrict by filesystem type** — for example, only NTFS volumes — use the
`filesystem` keyword (alias `fs`). The value compared against is whatever the
OS reports via `GetVolumeInformation`, typically uppercase: `NTFS`, `FAT32`,
`exFAT`, `ReFS`, `CDFS`, `UDF`. Empty string is reported for unmounted or
unreadable volumes.

```
check_drivesize drive=* "filter=fs = 'NTFS'"
L     client OK: All drives ok
L     client  Performance data: 'C:\ used'=205GB;...
```

Combine with `type` to scope further — for example, only **fixed** disks that
are **NTFS or ReFS**:

```
check_drivesize drive=* "filter=type = 'fixed' and fs in ('NTFS', 'ReFS')"
```

Use `like` for **case-insensitive** matching, since the OS reports uppercase
but a recipe written as `'ntfs'` should still work:

```
check_drivesize drive=* "filter=filesystem like 'ntfs'"
```

Drop volumes whose filesystem could not be read (e.g. an empty CD/DVD drive):

```
check_drivesize drive=* "filter=fs != ''"
```

Default via NRPE:

```
check_nrpe --host 192.168.56.103 --command check_drivesize
C:\: 205GB/223GB used, D:\: 448GB/466GB used, M:\: 2.6TB/2.68TB used|'C:\ used'=204GB;44;22;0;223 'C:\ used %'=91%;19;9;0;100 'D:\ used'=447GB;93;46;0;465...
```

**Check inode exhaustion (Linux) — a filesystem can be "not full" on bytes yet out of inodes:**

```
check_drivesize drive=/ "warn=inodes_used_pct > 85" "crit=inodes_used_pct > 95" "detail-syntax=${drive} inodes ${inodes_used}/${inodes_total} (${inodes_used_pct}%)"
OK: / inodes 350474/67108864 (1%)
```

The inode keywords are `inodes_total`, `inodes_free`, `inodes_used`,
`inodes_free_pct` and `inodes_used_pct`.

**Treat a drive that is not mounted as OK rather than an error (`ignore-missing`):**

```
check_drivesize drive=/data ignore-missing=true
OK: No drives found
```

**Optional and mandatory drives in one call — the real one is still checked:**

```
check_drivesize drive=/ drive=/data ignore-missing=true "warn=used > 90%" "crit=used > 95%"
OK All 1 drive(s) are ok|'/ used'=43.555GB;906.169;956.511;0;1006.854 '/ used %'=4%;90;95;0;100
```

**Alert on time-until-full instead of a percentage (`full_in`, `rate`):**

```
check_drivesize "warn=full_in < 5d" "crit=full_in < 12h"
OK All 1 drive(s) are ok
```

The projection comes from the background collector's used-space history, so a
freshly started agent reports `never`/`unknown` until a trend exists (at least
3 samples spanning 3x the sampling interval — 15 minutes at the default
5-minute cadence). A missing value fires no threshold and emits no perfdata.

Show the growth rate and projection per drive:

```
check_drivesize drive=/ show-all "warn=used > 99%" "detail-syntax=%(drive): %(used)/%(size) used, %(rate) (full in %(full_in), span %(trend_span)s)"
OK: /: 43.716GB/0.983TB used, 9.67MB/day (full in 14570w 5d 08:49, span 31s)
```

Before any history exists the same check renders the no-data forms:

```
check_drivesize drive=/ "detail-syntax=${drive}: ${used}/${size} used, ${rate} (full in ${full_in})" "top-syntax=${status}: ${list}"
OK: /: 43.715GB/0.983TB used, unknown (full in never)
```

Pick the window per purpose — long for capacity planning (net growth across
log rotations), short to catch a runaway writer right now:

```
check_drivesize "warn=full_in < 5d" trend-window=24h    # capacity planning
check_drivesize "crit=full_in < 2h" trend-window=30m    # burst detector
```

Assert data sufficiency separately from the projection, and match drives with
no projection at all:

```
check_drivesize "warn=trend_span < 1h" "crit=full_in < 12h"
check_drivesize "filter=full_in = 'never'"
```
**Alert on a sudden jump in used space (`used_change_1h`, `used_change_24h`):**

```
check_drivesize "warn=used_change_1h > 2G" "crit=used_change_1h > 10G"
OK All 3 drive(s) are ok
```

An agent that has not been running for an hour yet has no value, renders
`unknown` and fires no threshold:

```
check_drivesize drive=c: "detail-syntax=${drive} ${used}/${size} used, last hour ${used_change_1h}, last day ${used_change_24h}" "top-syntax=${status}: ${list}" "warning=used_change_1h > 1G" "critical=used_change_1h > 5G"
OK: c: 1.171TB/1.818TB used, last hour unknown, last day unknown
```

An hour after the agent started, the same check on a drive that gained just
over a gigabyte in that hour (the day is still `unknown`):

```
check_drivesize drive=c: "detail-syntax=${drive} ${used}/${size} used, last hour ${used_change_1h}, last day ${used_change_24h}" "top-syntax=${status}: ${list}" "warning=used_change_1h > 1G" "critical=used_change_1h > 5G"
WARNING: c: 1.173TB/1.818TB used, last hour +1.048GB, last day unknown|'c: used_change_1h'=1124917248B;1073741824;5368709120
```

Perfdata is in bytes, and only for the drives that have a value:

```
check_drivesize "warn=used_change_1h > 2G" "crit=used_change_1h > 10G"
OK All 3 drive(s) are ok|'C:\ used_change_1h'=1124917248B;2147483648;10737418240 'D:\ used_change_1h'=0B;2147483648;10737418240
```

List the drives that have no hour of history yet:

```
check_drivesize drive=c: "filter=used_change_1h = 'unknown'" "top-syntax=${count} drive(s) without an hour of history: ${list}" "detail-syntax=${drive}"
1 drive(s) without an hour of history: c:|'c: used'=1.17094TB;1.45469;1.63653;0;1.81837 'c: used %'=64%;80;90;0;100
```



<a id="check_drivesize_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                                                                      | Provides                                                                    | Privilege        | Notes  |
|----------|---------------------------------------------------------------------------------------------------------------------------------------------|-----------------------------------------------------------------------------|------------------|--------|
| Windows  | Volume enumeration: `GetLogicalDriveStrings`, `FindFirstVolume`/`FindNextVolume`, `GetVolumePathNamesForVolumeName`, `GetVolumeInformation` | drive list, letter, id, name, file system, `GetDriveType` type              | *not determined* |        |
| Windows  | `DeviceIoControl` (`IOCTL_STORAGE_GET_HOTPLUG_INFO`, `IOCTL_STORAGE_GET_MEDIA_TYPES_EX`) on the volume                                      | media type, removable, hotplug, mounted, readable, writable, erasable flags | *not determined* | note 1 |
| Windows  | `GetDiskFreeSpaceEx`                                                                                                                        | size, free, used, user_free and their percentages                           | conditional      | note 2 |
| Windows  | CheckDisk background collector (used-space history)                                                                                         | full_in, rate, trend_span, trend_samples, used_change_1h, used_change_24h   | *not determined* | note 3 |
| Linux    | `/proc/mounts` (fallback `/etc/mtab`) via `getmntent_r`                                                                                     | drive list, device, mount point, file system, type                          | none             | note 4 |
| Linux    | `statvfs`                                                                                                                                   | size, free, used, user_free, inode counts, writable                         | none             | note 5 |
| Linux    | CheckDisk background collector (used-space history)                                                                                         | full_in, rate, trend_span, trend_samples, used_change_1h, used_change_24h   | *not determined* | note 3 |
| macOS    | `getfsstat` (`MNT_NOWAIT`)                                                                                                                  | drive list, device, mount point, file system, type                          | none             | note 6 |
| macOS    | `statfs`                                                                                                                                    | size, free, used, user_free, inode counts, writable                         | none             | note 7 |
| macOS    | CheckDisk background collector (used-space history)                                                                                         | full_in, rate, trend_span, trend_samples, used_change_1h, used_change_24h   | *not determined* | note 3 |

1. The volume is opened with no access rights requested (device query only).
2. Needs read access to the volume root; `ERROR_ACCESS_DENIED` is handled as its own case. *Without it:* A volume that answers access denied is marked not readable/writable and drops out of the default filter; the other drives are still checked.
3. *Without it:* The keywords have no value (`never`/`unknown`) when the collector is not running or `disk_free`/`trend` is in its `disable` list.
4. Pseudo and image filesystems (proc, sysfs, tmpfs, overlay, squashfs, ...) are skipped when enumerating all drives.
5. *Without it:* A mount `statvfs` cannot reach reports zero sizes and is marked not readable/writable; a `drive=` path that fails `statvfs` is reported as not found.
6. Kernel filesystems (devfs, autofs) and the volumes the system hides (`nobrowse` - the Data, Preboot, VM and Update volumes beside the system volume) are skipped when enumerating all drives; `/` stands for the APFS container they share. Local or remote is the mount's `local` flag.
7. Every volume of an APFS container reports the container's size and free space. Purgeable space is not counted as free, so the figure can be lower than the one Finder shows. `/` is the sealed system volume and reads writable = 0. *Without it:* A mount `statfs` cannot reach reports zero sizes and is marked not readable/writable; a `drive=` path that fails `statfs` is reported as not found.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_drivesize_options"></a>
#### Command-line Arguments

=== "Windows"

    <a id="check_drivesize_magic"></a>
    <a id="check_drivesize_exclude"></a>
    <a id="check_drivesize_require"></a>
    <a id="check_drivesize_mandatory-drives"></a>













    | Option                                                  | Default Value | Description                                                                                                                                                                                                                                                                                                                                                                                   |
    |---------------------------------------------------------|---------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | [drive](#check_drivesize_drive)                         |               | The drives to check.                                                                                                                                                                                                                                                                                                                                                                          |
    | [ignore-unreadable](#check_drivesize_ignore-unreadable) | false         | DEPRECATED (manually set filter instead) Ignore drives which are not reachable by the current user.                                                                                                                                                                                                                                                                                           |
    | [mounted](#check_drivesize_mounted)                     | false         | DEPRECATED (this is now default) Show only mounted rives i.e. drives which have a mount point.                                                                                                                                                                                                                                                                                                |
    | magic                                                   |               | Magic number for use with scaling drive sizes.                                                                                                                                                                                                                                                                                                                                                |
    | exclude                                                 |               | A list of drives not to check                                                                                                                                                                                                                                                                                                                                                                 |
    | require                                                 |               | Drives that MUST be present: the check goes CRITICAL if any listed drive is not found, even when scanning wildcards. Alias: mandatory-drives.                                                                                                                                                                                                                                                 |
    | mandatory-drives                                        |               | Alias for require.                                                                                                                                                                                                                                                                                                                                                                            |
    | [total](#check_drivesize_total)                         | false         | Include the total of all matching drives                                                                                                                                                                                                                                                                                                                                                      |
    | [ignore-missing](#check_drivesize_ignore-missing)       | false         | Silently skip drives named with drive= that do not exist, instead of failing the whole check. Intended for optional mounts. Implies empty-state=ok, so a check whose drives are all missing reports OK rather than UNKNOWN (pass empty-state= to choose a different one). Drives listed in require= are unaffected: those are still CRITICAL when absent, which is the point of listing them. |
    | [trend-window](#check_drivesize_trend-window)           | 24h           | Lookback window for the full_in/rate trend keywords (e.g. 2h, 24h, 7d). A long window measures the net growth across cleanup cycles; a short one catches something filling the disk right now. Bounded by the collector's trend retention (default 7d).                                                                                                                                       |
    | [w](#check_drivesize_w)                                 | 20            | Short form of warning: -w N is the same as warning="free < N%" and replaces the default warning.                                                                                                                                                                                                                                                                                              |
    | [c](#check_drivesize_c)                                 | 10            | Short form of critical: -c N is the same as critical="free < N%" and replaces the default critical.                                                                                                                                                                                                                                                                                           |



    <h5 id="check_drivesize_drive">drive:</h5>

    The drives to check.
    Multiple options can be used to check more then one drive or wildcards can be used to indicate multiple drives to check. Examples: drive=c, drive=d:, drive=*, drive=all-volumes, drive=all-drives


    <h5 id="check_drivesize_ignore-unreadable">ignore-unreadable:</h5>

    DEPRECATED (manually set filter instead) Ignore drives which are not reachable by the current user.
    For instance Microsoft Office creates a drive which cannot be read by normal users.

    *Default Value:* `false`

    <h5 id="check_drivesize_mounted">mounted:</h5>

    DEPRECATED (this is now default) Show only mounted rives i.e. drives which have a mount point.

    *Default Value:* `false`

    <h5 id="check_drivesize_total">total:</h5>

    Include the total of all matching drives

    *Default Value:* `false`

    <h5 id="check_drivesize_ignore-missing">ignore-missing:</h5>

    Silently skip drives named with drive= that do not exist, instead of failing the whole check. Intended for optional mounts. Implies empty-state=ok, so a check whose drives are all missing reports OK rather than UNKNOWN (pass empty-state= to choose a different one). Drives listed in require= are unaffected: those are still CRITICAL when absent, which is the point of listing them.

    *Default Value:* `false`

    <h5 id="check_drivesize_trend-window">trend-window:</h5>

    Lookback window for the full_in/rate trend keywords (e.g. 2h, 24h, 7d). A long window measures the net growth across cleanup cycles; a short one catches something filling the disk right now. Bounded by the collector's trend retention (default 7d).

    *Default Value:* `24h`

    <h5 id="check_drivesize_w">w:</h5>

    Short form of warning: -w N is the same as warning="free < N%" and replaces the default warning.
    Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
    A number without a unit is a percentage; a size (10G) is used as written.

    *Default Value:* `20`

    <h5 id="check_drivesize_c">c:</h5>

    Short form of critical: -c N is the same as critical="free < N%" and replaces the default critical.
    Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
    A number without a unit is a percentage; a size (10G) is used as written.

    *Default Value:* `10`


    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                          | Default Value                          |
    |-----------------------------------------------------------------------------------------------------------------|----------------------------------------|
    | <a id="check_drivesize_filter"></a>[filter](../common-options.md#filter)                                        | mounted = 1                            |
    | <a id="check_drivesize_warning"></a>[warning](../common-options.md#warning)                                     | used > 80%                             |
    | <a id="check_drivesize_warn"></a>[warn](../common-options.md#warn)                                              |                                        |
    | <a id="check_drivesize_critical"></a>[critical](../common-options.md#critical)                                  | used > 90%                             |
    | <a id="check_drivesize_crit"></a>[crit](../common-options.md#crit)                                              |                                        |
    | <a id="check_drivesize_ok"></a>[ok](../common-options.md#ok)                                                    |                                        |
    | <a id="check_drivesize_debug"></a>[debug](../common-options.md#debug)                                           | false                                  |
    | <a id="check_drivesize_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                  |
    | <a id="check_drivesize_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                |
    | <a id="check_drivesize_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                        |
    | <a id="check_drivesize_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                  |
    | <a id="check_drivesize_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                      |
    | <a id="check_drivesize_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status} ${problem_list}              |
    | <a id="check_drivesize_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status) All %(count) drive(s) are ok |
    | <a id="check_drivesize_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No drives found             |
    | <a id="check_drivesize_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${drive_or_name}: ${used}/${size} used |
    | <a id="check_drivesize_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${drive_or_id}                         |
    | <a id="check_drivesize_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                  |
    | <a id="check_drivesize_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                        |
    | <a id="check_drivesize_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                        |
    | <a id="check_drivesize_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                     |
    | <a id="check_drivesize_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                        |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux / macOS"

    <a id="check_drivesize_exclude"></a>
    <a id="check_drivesize_exclude-type"></a>









    | Option                                            | Default Value | Description                                                                                                                                                                                                                                                               |
    |---------------------------------------------------|---------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | [drive](#check_drivesize_drive)                   |               | The drives to check.                                                                                                                                                                                                                                                      |
    | exclude                                           |               | A list of drives (mount points) not to check                                                                                                                                                                                                                              |
    | exclude-type                                      |               | Filesystem types drive=* and drive=all-mounts leave out, by name or by the part before the first dot (fuse covers fuse.sshfs). Such a mount is never looked into, so an automounter's (autofs) is not triggered.                                                          |
    | [total](#check_drivesize_total)                   | false         | Include the total of all matching drives                                                                                                                                                                                                                                  |
    | [ignore-missing](#check_drivesize_ignore-missing) | false         | Silently skip drives named with drive= that do not exist, instead of failing the whole check. Intended for optional mounts. Implies empty-state=ok, so a check whose drives are all missing reports OK rather than UNKNOWN (pass empty-state= to choose a different one). |
    | [trend-window](#check_drivesize_trend-window)     | 24h           | Lookback window for the full_in/rate trend keywords (e.g. 2h, 24h, 7d). A long window measures the net growth across cleanup cycles; a short one catches something filling the disk right now. Bounded by the collector's trend retention (default 7d).                   |
    | [w](#check_drivesize_w)                           | 20            | Short form of warning: -w N is the same as warning="free < N%" and replaces the default warning.                                                                                                                                                                          |
    | [c](#check_drivesize_c)                           | 10            | Short form of critical: -c N is the same as critical="free < N%" and replaces the default critical.                                                                                                                                                                       |



    <h5 id="check_drivesize_drive">drive:</h5>

    The drives to check.
    Multiple options can be used to check more than one mount or wildcards can be used to indicate multiple drives to check. Examples: drive=/, drive=/home, drive=*, drive=all-drives. drive=* leaves out pseudo filesystems (proc, tmpfs, the volumes macOS hides, ...); drive=all-mounts lists every mount whose mount point is a directory, those included.


    <h5 id="check_drivesize_total">total:</h5>

    Include the total of all matching drives

    *Default Value:* `false`

    <h5 id="check_drivesize_ignore-missing">ignore-missing:</h5>

    Silently skip drives named with drive= that do not exist, instead of failing the whole check. Intended for optional mounts. Implies empty-state=ok, so a check whose drives are all missing reports OK rather than UNKNOWN (pass empty-state= to choose a different one).

    *Default Value:* `false`

    <h5 id="check_drivesize_trend-window">trend-window:</h5>

    Lookback window for the full_in/rate trend keywords (e.g. 2h, 24h, 7d). A long window measures the net growth across cleanup cycles; a short one catches something filling the disk right now. Bounded by the collector's trend retention (default 7d).

    *Default Value:* `24h`

    <h5 id="check_drivesize_w">w:</h5>

    Short form of warning: -w N is the same as warning="free < N%" and replaces the default warning.
    Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
    A number without a unit is a percentage; a size (10G) is used as written.

    *Default Value:* `20`

    <h5 id="check_drivesize_c">c:</h5>

    Short form of critical: -c N is the same as critical="free < N%" and replaces the default critical.
    Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
    A number without a unit is a percentage; a size (10G) is used as written.

    *Default Value:* `10`


    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                          | Default Value                          |
    |-----------------------------------------------------------------------------------------------------------------|----------------------------------------|
    | <a id="check_drivesize_filter"></a>[filter](../common-options.md#filter)                                        | mounted = 1                            |
    | <a id="check_drivesize_warning"></a>[warning](../common-options.md#warning)                                     | used > 80%                             |
    | <a id="check_drivesize_warn"></a>[warn](../common-options.md#warn)                                              |                                        |
    | <a id="check_drivesize_critical"></a>[critical](../common-options.md#critical)                                  | used > 90%                             |
    | <a id="check_drivesize_crit"></a>[crit](../common-options.md#crit)                                              |                                        |
    | <a id="check_drivesize_ok"></a>[ok](../common-options.md#ok)                                                    |                                        |
    | <a id="check_drivesize_debug"></a>[debug](../common-options.md#debug)                                           | false                                  |
    | <a id="check_drivesize_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                  |
    | <a id="check_drivesize_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                |
    | <a id="check_drivesize_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                        |
    | <a id="check_drivesize_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                  |
    | <a id="check_drivesize_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                      |
    | <a id="check_drivesize_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status} ${problem_list}              |
    | <a id="check_drivesize_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status) All %(count) drive(s) are ok |
    | <a id="check_drivesize_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No drives found             |
    | <a id="check_drivesize_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${drive_or_name}: ${used}/${size} used |
    | <a id="check_drivesize_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${drive_or_id}                         |
    | <a id="check_drivesize_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                  |
    | <a id="check_drivesize_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                        |
    | <a id="check_drivesize_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                        |
    | <a id="check_drivesize_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                     |
    | <a id="check_drivesize_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                        |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_drivesize_filter_keys"></a>
#### Filter keywords

=== "Windows"

    | Option          | Description                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
    |-----------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | convert_bytes() | Convert a byte count to a specific unit and return the numeric value (1024-based). Useful in thresholds.                                                                                                                                                                                                                                                                                                                                                                                                        |
    | drive           | Technical name of drive                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
    | drive_or_id     | Drive letter if present if not use id                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
    | drive_or_name   | Drive letter if present if not use name                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
    | erasable        | 1 (true) if drive is erasable                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
    | filesystem      | Filesystem name as reported by the OS (e.g. NTFS, FAT32, exFAT, ReFS)                                                                                                                                                                                                                                                                                                                                                                                                                                           |
    | flags           | String representation of flags                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
    | format_bytes()  | Format a number as a human-readable byte string.                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
    | format_number() | Render a number with a fixed number of decimals, using the check's decimal and thousands separators.                                                                                                                                                                                                                                                                                                                                                                                                            |
    | free            | Shorthand for total_free (Number of free bytes)                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
    | free_pct        | Shorthand for total_free_pct (% free space)                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
    | fs              | Shorthand alias for filesystem                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
    | full_in         | Estimated seconds until the drive is full at the current growth rate, projected from the current free space. Thresholds take durations (full_in < 12h, full_in < 5d); renders as a duration ('3d 04:00'), or 'never' (and no threshold fires) while the drive is shrinking or no trend exists yet. Window set by trend-window (default 24h)                                                                                                                                                                     |
    | hotplug         | 1 (true) if drive is hotplugable                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
    | id              | Drive or id of drive                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
    | letter          | Letter the drive is mountedd on                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
    | media_type      | Get the media type                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
    | mounted         | Check if a drive is mounted                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
    | name            | Descriptive name of drive                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
    | rate            | Growth of used space in bytes/day over the trend window, signed (negative = emptying); renders auto-scaled ('12.3MB/day'), or 'unknown' until enough history exists                                                                                                                                                                                                                                                                                                                                             |
    | readable        | 1 (true) if drive is readable                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
    | removable       | 1 (true) if drive is removable                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
    | scale()         | Divide a value by a divisor. Useful for arbitrary unit conversions (e.g. decimal Mbps with scale(value, 1000000)).                                                                                                                                                                                                                                                                                                                                                                                              |
    | size            | Total size of drive                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
    | total_free      | Number of free bytes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
    | total_free_pct  | % free space                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    |
    | total_used      | Number of used bytes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
    | total_used_pct  | % used space                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    |
    | trend_samples   | Number of samples behind the trend estimate                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
    | trend_span      | Seconds of history behind the trend estimate (0 = no data); use e.g. warn=trend_span < 1h to assert data sufficiency                                                                                                                                                                                                                                                                                                                                                                                            |
    | type            | Type of drive                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
    | used            | Number of used bytes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
    | used_change_1h  | Change in used bytes over the last hour, signed (negative = space was freed), as of the collector's last sample: the latest reading minus the newest one at least an hour old (so it covers 60 to 70 minutes). Renders auto-scaled with a sign ('+1.5GB'), or 'unknown' - and no threshold fires - until the collector has a sample an hour old (an hour after the agent started, or the drive appeared or changed size); always unknown without the collector. Thresholds take size units: used_change_1h > 1G |
    | used_change_24h | Change in used bytes over the last 24 hours, signed (negative = space was freed): the latest reading minus the newest one at least a day old (so it covers 24 to 26 hours). 'unknown' - and no threshold fires - until the collector has a sample a day old. Thresholds take size units: used_change_24h > 10G                                                                                                                                                                                                  |
    | used_pct        | Shorthand for total_used_pct (% used space)                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
    | user_free       | Free space available to user (which runs NSClient++)                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
    | user_free_pct   | % free space available to user                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
    | user_used       | Number of used bytes (related to user)                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
    | user_used_pct   | % used space available to user                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
    | writable        | 1 (true) if drive is writable                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

=== "Linux / macOS"

    | Option          | Description                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
    |-----------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | convert_bytes() | Convert a byte count to a specific unit and return the numeric value (1024-based). Useful in thresholds.                                                                                                                                                                                                                                                                                                                                                                                                        |
    | drive           | Technical name of drive (mount point)                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
    | drive_or_id     | Mount point if present if not use device                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
    | drive_or_name   | Mount point if present if not use device                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
    | erasable        | 1 (true) if drive is erasable                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
    | filesystem      | Filesystem type as reported by the OS (e.g. ext4, xfs, btrfs, nfs)                                                                                                                                                                                                                                                                                                                                                                                                                                              |
    | flags           | String representation of flags                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
    | format_bytes()  | Format a number as a human-readable byte string.                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
    | format_number() | Render a number with a fixed number of decimals, using the check's decimal and thousands separators.                                                                                                                                                                                                                                                                                                                                                                                                            |
    | free            | Shorthand for total_free (Number of free bytes)                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
    | free_pct        | Shorthand for total_free_pct (% free space)                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
    | fs              | Shorthand alias for filesystem                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
    | full_in         | Estimated seconds until the drive is full at the current growth rate, projected from the current free space. Thresholds take durations (full_in < 12h, full_in < 5d); renders as a duration ('3d 04:00'), or 'never' (and no threshold fires) while the drive is shrinking or no trend exists yet. Window set by trend-window (default 24h)                                                                                                                                                                     |
    | hotplug         | 1 (true) if drive is hotplugable                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
    | id              | Drive or id of drive (device)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
    | inodes_free     | Number of free inodes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
    | inodes_free_pct | % free inodes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
    | inodes_total    | Total number of inodes on the filesystem                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
    | inodes_used     | Number of used inodes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
    | inodes_used_pct | % used inodes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
    | letter          | Letter the drive is mounted on (always empty on Unix)                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
    | media_type      | Get the media type                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
    | mounted         | Check if a drive is mounted                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
    | name            | Descriptive name of drive (device)                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
    | rate            | Growth of used space in bytes/day over the trend window, signed (negative = emptying); renders auto-scaled ('12.3MB/day'), or 'unknown' until enough history exists                                                                                                                                                                                                                                                                                                                                             |
    | readable        | 1 (true) if drive is readable                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
    | removable       | 1 (true) if drive is removable                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
    | scale()         | Divide a value by a divisor. Useful for arbitrary unit conversions (e.g. decimal Mbps with scale(value, 1000000)).                                                                                                                                                                                                                                                                                                                                                                                              |
    | size            | Total size of drive                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
    | total_free      | Number of free bytes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
    | total_free_pct  | % free space                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    |
    | total_used      | Number of used bytes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
    | total_used_pct  | % used space                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    |
    | trend_samples   | Number of samples behind the trend estimate                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
    | trend_span      | Seconds of history behind the trend estimate (0 = no data); use e.g. warn=trend_span < 1h to assert data sufficiency                                                                                                                                                                                                                                                                                                                                                                                            |
    | type            | Type of drive                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
    | used            | Number of used bytes                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
    | used_change_1h  | Change in used bytes over the last hour, signed (negative = space was freed), as of the collector's last sample: the latest reading minus the newest one at least an hour old (so it covers 60 to 70 minutes). Renders auto-scaled with a sign ('+1.5GB'), or 'unknown' - and no threshold fires - until the collector has a sample an hour old (an hour after the agent started, or the drive appeared or changed size); always unknown without the collector. Thresholds take size units: used_change_1h > 1G |
    | used_change_24h | Change in used bytes over the last 24 hours, signed (negative = space was freed): the latest reading minus the newest one at least a day old (so it covers 24 to 26 hours). 'unknown' - and no threshold fires - until the collector has a sample a day old. Thresholds take size units: used_change_24h > 10G                                                                                                                                                                                                  |
    | used_pct        | Shorthand for total_used_pct (% used space)                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
    | user_free       | Free space available to user (which runs NSClient++)                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
    | user_free_pct   | % free space available to user                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
    | user_used       | Number of used bytes (related to user)                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
    | user_used_pct   | % used space available to user                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
    | writable        | 1 (true) if drive is writable                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_files

Check various aspects of a file and/or folder.

#### Optional directories (`ignore-missing`)

A top-level `path=` that does not exist fails the check by default, so a
mistyped or unmounted directory is reported rather than silently scanning
nothing:

```
check_files path=/var/spool/exports
Path was not found: /var/spool/exports
```

When a directory is legitimately absent some of the time, `ignore-missing=true`
skips it instead:

```
check_files path=/var/spool/exports ignore-missing=true
No files found
```

Paths that do exist are still scanned, so the missing one simply contributes no
files rather than wiping out the result:

```
check_files path=/var/log path=/var/spool/exports ignore-missing=true pattern=*.log
OK: All 2 files are ok
```

Two details:

* **It implies `empty-state=ok`**, so a scan whose paths are all missing reports
  OK rather than UNKNOWN — otherwise the false CRITICAL is merely traded for a
  false UNKNOWN. Only the default changes; an explicit `empty-state=` wins.
* **The skipped path is not logged as an error.** Without the option a missing
  path writes an `Invalid file specified` error to the log; with it the path is
  expected, so it is logged at debug instead.

The same option exists on [`check_single_file`](#check_single_file) (for the
file itself) and [`check_drivesize`](#check_drivesize) (for optional mounts).

**Jump to section:**

* [Sample Commands](#check_files_samples)
* [Data sources and privileges](#check_files_sources)
* [Command-line Arguments](#check_files_options)
* [Filter keywords](#check_files_filter_keys)


<a id="check_files_samples"></a>
#### Sample Commands

**Performance**

Order is somewhat important but mainly in the fact that some operations are more costly than others.
For instance line_count requires us to read and count the lines in each file so choosing between the following:
Fast version: `filter=creation < -2d and line_count > 100`

Slow version: `filter=line_count > 100 and creation < -2d`

The first one will be significantly faster if you have a thousand old files and 3 new ones.

On the other hand in this example `filter=creation < -2d and size > 100k` swapping them would not be noticeable.

**Checking versions of .exe files**

```
check_files path=c:/foo/ pattern=*.exe "filter=version != '1.0'" "detail-syntax=%(filename): %(version)" "warn=count > 1" show-all
L        cli WARNING: WARNING: 0/11 files (check_nrpe.exe: , nscp.exe: 0.5.0.16, reporter.exe: 0.5.0.16)
L        cli  Performance data: 'count'=11;1;0
```

**Using the line count with limited recursion:**

```
check_files path=c:/windows pattern=*.txt max-depth=1 "filter=line_count gt 100" "detail-syntax=%(filename): %(line_count)" "warn=count>0" show-all
L        cli WARNING: WARNING: 0/1 files (AsChkDev.txt: 328)
L        cli  Performance data: 'count'=1;0;0
```

**Check file sizes**

```
check_files path=c:/windows pattern=*.txt "detail-syntax=%(filename): %(size)" "warn=size>20k" max-depth=1
L        cli WARNING: WARNING: 1/6 files (AsChkDev.txt: 29738)
L        cli  Performance data: 'AsChkDev.txt size'=29.04101KB;20;0 'AsDCDVer.txt size'=0.02246KB;20;0 'AsHDIVer.txt size'=0.02734KB;20;0 'AsPEToolVer.txt size'=0.08789KB;20;0 'AsToolCDVer.txt size'=0.05273KB;20;0 'csup.txt size'=0.00976KB;20;0
```

**Report a file's checksum (keywords: `md5_checksum`, `sha1_checksum`, `sha256_checksum`, `sha384_checksum`, `sha512_checksum`):**

```
check_files path=/etc pattern=hostname "top-syntax=${list}" "detail-syntax=${filename}=${sha256_checksum}"
hostname=ec4e309d512b118e0ec6451c724b6dd9eaed955a9f1cb68b7d939765ac47af4d
```

**Alert if a file's checksum drifts from a known-good value (integrity monitoring):**

```
check_files path=/etc pattern=hostname "crit=md5_checksum != '63150f223f8488b21c374ae8ad13fb9c'"
OK: All 1 files are ok
```

Checksums are computed lazily — they are only calculated when a
`*_checksum` keyword is used in the filter or syntax.

**Folder aggregates on the `total` object (largest/average/smallest file, folder count):**

With `total`, an extra summary row aggregates the matched items. Beyond the
summed `size`, it now also exposes `smallest_size`, `largest_size`,
`average_size` and `folder_count`, so thresholds on the  largest or average 
file are expressible:

```
check_files path=c:/logs pattern=*.log total "filter=total = 0" "crit=total = 1 and largest_size > 100m" "detail-syntax=largest=${largest_size} avg=${average_size} folders=${folder_count}"
CRITICAL: largest=250M avg=12M folders=3
'total largest'=262144000B 'total average'=12582912B 'total folders'=3
```

These four keywords are meaningful on the `total` object (they aggregate across
everything `add`-ed into it); on an individual file row they read as 0.

**Skip a scan path that does not exist (`ignore-missing`):**

```
check_files path=/var/spool/exports ignore-missing=true
No files found
```



<a id="check_files_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                     | Provides                                                             | Privilege        | Requires                                                                  | Notes  |
|----------|--------------------------------------------------------------------------------------------|----------------------------------------------------------------------|------------------|---------------------------------------------------------------------------|--------|
| Windows  | Directory walk with `FindFirstFile`/`FindNextFile` (`GetFileAttributes` on the start path) | file list, name, path, size, creation/access/write times, attributes | conditional      |                                                                           | note 1 |
| Windows  | File contents (`fopen`)                                                                    | line_count, md5/sha1/sha256/sha384/sha512 checksums                  | conditional      | OpenSSL in the build for the checksum keywords (they are empty otherwise) | note 2 |
| Windows  | `GetFileVersionInfo`                                                                       | version                                                              | *not determined* |                                                                           |        |
| Linux    | Directory walk with `boost::filesystem::directory_iterator` plus `stat`/`lstat`            | file list, name, path, size, times, type                             | conditional      |                                                                           | note 3 |
| Linux    | File contents (`fopen`)                                                                    | line_count, md5/sha1/sha256/sha384/sha512 checksums                  | conditional      | OpenSSL in the build for the checksum keywords (they are empty otherwise) | note 4 |
| macOS    | Directory walk with `boost::filesystem::directory_iterator` plus `stat`/`lstat`            | file list, name, path, size, times, type                             | conditional      |                                                                           | note 5 |
| macOS    | File contents (`fopen`)                                                                    | line_count, md5/sha1/sha256/sha384/sha512 checksums                  | conditional      | OpenSSL in the build for the checksum keywords (they are empty otherwise) | note 6 |

1. The agent's account must be able to list each scanned folder. Paths are also held against `file access` in `[/settings/disk]`. *Without it:* A start path that does not exist or cannot be read is reported as missing (UNKNOWN unless `ignore-missing=true`).
2. Needs read access to each matched file; only read when one of these keywords is used.
3. The agent's account must be able to search and list each scanned folder; symbolic links are skipped. Paths are also held against `file access` in `[/settings/disk]`. *Without it:* A start path that does not exist or cannot be read is reported as missing (UNKNOWN unless `ignore-missing=true`); a subfolder that cannot be opened is logged and skipped.
4. Needs read access to each matched file; only read when one of these keywords is used. `version` is always empty on Linux.
5. The agent's account must be able to search and list each scanned folder; symbolic links are skipped. macOS also keeps some folders (Mail, Desktop, Documents, removable and network volumes) from a process without Full Disk Access, root included. Paths are also held against `file access` in `[/settings/disk]`. *Without it:* A start path that does not exist or cannot be read is reported as missing (UNKNOWN unless `ignore-missing=true`); a subfolder that cannot be opened is logged and skipped.
6. Needs read access to each matched file; only read when one of these keywords is used. `version` is always empty on macOS.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_files_options"></a>
#### Command-line Arguments

<a id="check_files_file"></a>
<a id="check_files_paths"></a>
<a id="check_files_max-depth"></a>

        
        
        
        
        
        
        
| Option                                        | Default Value | Description                                                                                                                                                                                                                                                                                              |
|-----------------------------------------------|---------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| [path](#check_files_path)                     |               | The path to search for files under.                                                                                                                                                                                                                                                                      |
| file                                          |               | Alias for path.                                                                                                                                                                                                                                                                                          |
| paths                                         |               | A comma separated list of paths to scan                                                                                                                                                                                                                                                                  |
| [pattern](#check_files_pattern)               | *.*           | The pattern of files to search for (works like a filter but is faster and can be combined with a filter).                                                                                                                                                                                                |
| max-depth                                     |               | Maximum depth to recurse                                                                                                                                                                                                                                                                                 |
| [total](#check_files_total)                   | filter        | Include the total of either (filter) all files matching the filter or (all) all files regardless of the filter                                                                                                                                                                                           |
| [ignore-missing](#check_files_ignore-missing) | false         | Silently skip top-level paths that do not exist, instead of failing the whole check. Intended for directories that are legitimately absent some of the time. Implies empty-state=ok, so a scan whose paths are all missing reports OK rather than UNKNOWN (pass empty-state= to choose a different one). |



<h5 id="check_files_path">path:</h5>

The path to search for files under.
Notice that specifying multiple path will create an aggregate set you will not check each path individually.In other words if one path contains an error the entire check will result in error.


<h5 id="check_files_pattern">pattern:</h5>

The pattern of files to search for (works like a filter but is faster and can be combined with a filter).
This is a file mask, not a path: while 'file access' in [/settings/disk] is restricted it may not contain a path separator or '..', since the scan root is what was held against the allow list.

*Default Value:* `*.*`

<h5 id="check_files_total">total:</h5>

Include the total of either (filter) all files matching the filter or (all) all files regardless of the filter

*Default Value:* `filter`

<h5 id="check_files_ignore-missing">ignore-missing:</h5>

Silently skip top-level paths that do not exist, instead of failing the whole check. Intended for directories that are legitimately absent some of the time. Implies empty-state=ok, so a scan whose paths are all missing reports OK rather than UNKNOWN (pass empty-state= to choose a different one).

*Default Value:* `false`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                      | Default Value                                                |
|-------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------|
| <a id="check_files_filter"></a>[filter](../common-options.md#filter)                                        |                                                              |
| <a id="check_files_warning"></a>[warning](../common-options.md#warning)                                     |                                                              |
| <a id="check_files_warn"></a>[warn](../common-options.md#warn)                                              |                                                              |
| <a id="check_files_critical"></a>[critical](../common-options.md#critical)                                  |                                                              |
| <a id="check_files_crit"></a>[crit](../common-options.md#crit)                                              |                                                              |
| <a id="check_files_ok"></a>[ok](../common-options.md#ok)                                                    |                                                              |
| <a id="check_files_debug"></a>[debug](../common-options.md#debug)                                           | false                                                        |
| <a id="check_files_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                        |
| <a id="check_files_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                      |
| <a id="check_files_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                              |
| <a id="check_files_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                        |
| <a id="check_files_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                            |
| <a id="check_files_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_count}/${count} files (${problem_list}) |
| <a id="check_files_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) files are ok                         |
| <a id="check_files_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No files found                                               |
| <a id="check_files_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name}                                                      |
| <a id="check_files_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                                                      |
| <a id="check_files_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                        |
| <a id="check_files_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                              |
| <a id="check_files_c"></a>[c](../common-options.md#c)                                                       |                                                              |
| <a id="check_files_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                              |
| <a id="check_files_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                           |
| <a id="check_files_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                              |
| <a id="check_files_w"></a>[w](../common-options.md#w)                                                       |                                                              |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_files_filter_keys"></a>
#### Filter keywords

| Option          | Description                                                         |
|-----------------|---------------------------------------------------------------------|
| access          | Last access time                                                    |
| access_l        | Last access time (local time)                                       |
| access_u        | Last access time (UTC)                                              |
| age             | Seconds since file was last written; takes durations, e.g. age > 7d |
| average_size    | Average matched file size (aggregate; use on the total object)      |
| creation        | When file was created                                               |
| creation_l      | When file was created (local time)                                  |
| creation_u      | When file was created (UTC)                                         |
| extension       | The filename extension                                              |
| file            | The name of the file                                                |
| filename        | The name of the file                                                |
| folder_count    | Number of matched folders (aggregate; use on the total object)      |
| largest_size    | Largest matched file size (aggregate; use on the total object)      |
| line_count      | Number of lines in the file (text files)                            |
| md5_checksum    | MD5 checksum of the file content (hex)                              |
| name            | The name of the file                                                |
| path            | Path of file                                                        |
| sha1_checksum   | SHA-1 checksum of the file content (hex)                            |
| sha256_checksum | SHA-256 checksum of the file content (hex)                          |
| sha384_checksum | SHA-384 checksum of the file content (hex)                          |
| sha512_checksum | SHA-512 checksum of the file content (hex)                          |
| size            | File size                                                           |
| smallest_size   | Smallest matched file size (aggregate; use on the total object)     |
| type            | Type of item (file or dir)                                          |
| version         | Windows exe/dll file version (empty on Unix)                        |
| write           | Alias for written                                                   |
| written         | When file was last written to                                       |
| written_l       | When file was last written  to (local time)                         |
| written_u       | When file was last written  to (UTC)                                |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_fsrm_quota

*Available on Windows only.*

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check File Server Resource Manager (FSRM) quota usage per folder: a volume can have free space while a user or department quota on it is full. Windows only.

#### About `check_fsrm_quota`

`check_fsrm_quota` reports the quotas of **File Server Resource Manager**
(FSRM), one row per quota, read from `MSFT_FSRMQuota` in the
`root\Microsoft\Windows\FSRM` WMI namespace. On a quota-managed file server
the volume can be 60% free while a user's or a department's quota on it is
full - writes fail for that user, and no volume-level check
(`check_drivesize`, `check_uncpath`) notices.

`size` is the quota limit, `used` what is charged to it, and `used_pct` the
share of the limit in use. A **soft** quota (`soft_limit = 1`) only monitors
and does not block writes, so its `used` can pass the limit: `used_pct` then
goes above 100 and `free` stays at 0.

`thresholds` lists the notification thresholds configured on the quota, and
`threshold_reached` is the highest of them the usage has reached (compared
exactly, not through the rounded `used_pct`). `quota_state` sums this up:
`exceeded` when usage has reached the limit, `threshold` when a configured
threshold is reached, otherwise `ok`. Thresholding on `quota_state` lets the
per-quota settings in FSRM decide when to alert instead of one percentage for
every quota.

Defaults: **WARNING** when `used_pct > 85`, **CRITICAL** when `used_pct > 95`,
and the filter `disabled = 0` leaves out disabled quotas. The empty state is
**OK**: a server without the FSRM role service, or without quotas, is not a
problem in itself - pass `empty-state=critical` where quotas are expected.
Any other WMI failure (access denied, the FSRM service not answering) is
reported as UNKNOWN rather than as "no quotas".

Only quotas are covered: file screens and storage reports are not.

**Jump to section:**

* [Sample Commands](#check_fsrm_quota_samples)
* [Data sources and privileges](#check_fsrm_quota_sources)
* [Command-line Arguments](#check_fsrm_quota_options)
* [Filter keywords](#check_fsrm_quota_filter_keys)


<a id="check_fsrm_quota_samples"></a>
#### Sample Commands

The output below is illustrative: it was rendered by the check from synthetic
quota rows, not captured from a live file server.

**Default check:**

One department share is over 85% of its quota; the volume it lives on has
plenty of free space, so `check_drivesize` stays OK. Only the quotas with a
problem are listed. Disabled quotas are left out by the default filter.

```
check_fsrm_quota
WARNING: D:\Shares\Finance: 8.8GB/10GB used (88%)|'D:\Shares\Finance_used_pct'=88%;85;95 'D:\Shares\HR_used_pct'=41%;85;95
```

When every quota is below the thresholds:

```
check_fsrm_quota
OK: All 2 quota(s) are ok.|'D:\Shares\Finance_used_pct'=62%;85;95 'D:\Shares\HR_used_pct'=41%;85;95
```

**Short thresholds:**

`-w` and `-c` bound `used_pct`.

```
check_fsrm_quota -w 90 -c 98
OK: All 2 quota(s) are ok.|'D:\Shares\Finance_used_pct'=88%;90;98 'D:\Shares\HR_used_pct'=41%;90;98
```

**Alert on the thresholds configured in FSRM rather than one percentage:**

Each FSRM quota carries its own notification thresholds (85%, 95%, ...).
`quota_state` is `threshold` once usage reaches any of them and `exceeded`
once usage has reached the limit, so the quota administrator's settings drive
the alert.

```
check_fsrm_quota "warning=quota_state = 'threshold'" "critical=quota_state = 'exceeded'" "detail-syntax=${path}: ${used_pct}% (threshold ${threshold_reached}% of ${thresholds})"
CRITICAL: D:\Shares\Finance: 88% (threshold 85% of 85, 95), D:\Users\jdoe: 100% (threshold 95% of 85, 95)
```

**Only the hard quotas under one folder, with free space in GB:**

```
check_fsrm_quota "filter=disabled = 0 and soft_limit = 0 and path like 'D:\Users\'" "warning=free < 1G" "critical=free < 200M" "detail-syntax=${path}: %(format_bytes(free, 'GB', 1)) GB free"
WARNING: D:\Users\jdoe: 0.6 GB free|'D:\Users\jdoe_free'=644245094B;1073741824;209715200
```

**A file server that must enforce quotas:**

A server without the FSRM role, or without any quota, is OK by default. Turn
that into an alert where quotas are expected:

```
check_fsrm_quota empty-state=critical
CRITICAL: No FSRM quotas found
```



<a id="check_fsrm_quota_sources"></a>
#### Data sources and privileges

| Platform | Source                                               | Provides                                                                                                                                  | Privilege        | Requires                                                                                                                                                                                                                                   | Notes  |
|----------|------------------------------------------------------|-------------------------------------------------------------------------------------------------------------------------------------------|------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------|
| Windows  | WMI `MSFT_FSRMQuota` (`root\Microsoft\Windows\FSRM`) | path, size, used, peak usage, soft limit, disabled, template, description and the configured notification threshold percentages per quota | *not determined* | Windows Management Instrumentation (`Winmgmt`) service<br>File Server Resource Manager role service (`FS-Resource-Manager`), which provides the `root\Microsoft\Windows\FSRM` namespace<br>File Server Resource Manager service (`SrmSvc`) | note 1 |

1. *Without it:* Without the FSRM role service the namespace or class is missing: no quotas, so the check returns its empty state (OK by default). Any other WMI error is reported as UNKNOWN.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_fsrm_quota_options"></a>
#### Command-line Arguments

        
        
| Option                   | Default Value | Description                                                                                            |
|--------------------------|---------------|--------------------------------------------------------------------------------------------------------|
| [w](#check_fsrm_quota_w) | 85            | Short form of warning: -w N is the same as warning="used_pct > N" and replaces the default warning.    |
| [c](#check_fsrm_quota_c) | 95            | Short form of critical: -c N is the same as critical="used_pct > N" and replaces the default critical. |



<h5 id="check_fsrm_quota_w">w:</h5>

Short form of warning: -w N is the same as warning="used_pct > N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `85`

<h5 id="check_fsrm_quota_c">c:</h5>

Short form of critical: -c N is the same as critical="used_pct > N" and replaces the default critical.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `95`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                           | Default Value                                |
|------------------------------------------------------------------------------------------------------------------|----------------------------------------------|
| <a id="check_fsrm_quota_filter"></a>[filter](../common-options.md#filter)                                        | disabled = 0                                 |
| <a id="check_fsrm_quota_warning"></a>[warning](../common-options.md#warning)                                     | used_pct > 85                                |
| <a id="check_fsrm_quota_warn"></a>[warn](../common-options.md#warn)                                              |                                              |
| <a id="check_fsrm_quota_critical"></a>[critical](../common-options.md#critical)                                  | used_pct > 95                                |
| <a id="check_fsrm_quota_crit"></a>[crit](../common-options.md#crit)                                              |                                              |
| <a id="check_fsrm_quota_ok"></a>[ok](../common-options.md#ok)                                                    |                                              |
| <a id="check_fsrm_quota_debug"></a>[debug](../common-options.md#debug)                                           | false                                        |
| <a id="check_fsrm_quota_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                        |
| <a id="check_fsrm_quota_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                           |
| <a id="check_fsrm_quota_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                              |
| <a id="check_fsrm_quota_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                        |
| <a id="check_fsrm_quota_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                            |
| <a id="check_fsrm_quota_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                   |
| <a id="check_fsrm_quota_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) quota(s) are ok.     |
| <a id="check_fsrm_quota_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No FSRM quotas found              |
| <a id="check_fsrm_quota_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${path}: ${used}/${size} used (${used_pct}%) |
| <a id="check_fsrm_quota_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${path}                                      |
| <a id="check_fsrm_quota_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                        |
| <a id="check_fsrm_quota_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                              |
| <a id="check_fsrm_quota_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                              |
| <a id="check_fsrm_quota_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                           |
| <a id="check_fsrm_quota_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                              |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_fsrm_quota_filter_keys"></a>
#### Filter keywords

| Option            | Description                                                                                                            |
|-------------------|------------------------------------------------------------------------------------------------------------------------|
| convert_bytes()   | Convert a byte count to a specific unit and return the numeric value (1024-based). Useful in thresholds.               |
| description       | Quota description                                                                                                      |
| disabled          | 1 if the quota is disabled                                                                                             |
| format_bytes()    | Format a number as a human-readable byte string.                                                                       |
| format_number()   | Render a number with a fixed number of decimals, using the check's decimal and thousands separators.                   |
| free              | Bytes left before the limit, 0 when over it (takes units, e.g. free < 1G)                                              |
| free_pct          | Percentage of the quota limit still free                                                                               |
| matches_template  | 1 if the quota still matches the template it was created from                                                          |
| path              | Folder the quota applies to                                                                                            |
| peak_used         | Highest usage recorded for the quota in bytes                                                                          |
| quota_state       | exceeded when usage has reached the limit, threshold when a configured notification threshold is reached, otherwise ok |
| scale()           | Divide a value by a divisor. Useful for arbitrary unit conversions (e.g. decimal Mbps with scale(value, 1000000)).     |
| size              | Quota limit in bytes (takes units, e.g. size < 10G)                                                                    |
| soft_limit        | 1 for a soft quota (monitoring only: writes past the limit are not blocked)                                            |
| template          | Name of the quota template the quota was created from (empty if none)                                                  |
| threshold_reached | Highest configured notification threshold (percent) the usage has reached, 0 if none                                   |
| thresholds        | Notification thresholds configured on the quota, ascending percentages (e.g. 85, 95)                                   |
| used              | Bytes charged to the quota (takes units, e.g. used > 9G)                                                               |
| used_pct          | Percentage of the quota limit in use (above 100 for a soft quota over its limit)                                       |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_largest_files

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Find the largest files (or folders) beneath a folder. Reads the NTFS Master File Table on Windows when it can.

#### About `check_largest_files`

`check_largest_files` answers "what is eating this disk?". Point it at a folder
with `path=` and it returns the `top` largest files beneath it, largest first.
With `type=folders` it ranks folders instead, each by the recursive total of
everything beneath it.

* `top` (default 10) is how many entries come back.
* `min-size` (for instance `100M`) leaves out anything smaller. In folder mode
  it applies to the folder totals.
* `pattern` (for instance `*.log`) only counts files whose name matches. In
  folder mode it decides which files count towards the totals.
* `folder-depth` (folder mode, default 1) decides which folders are ranked:
  `1` ranks the direct children of `path`, `N` ranks every folder down to N
  levels below it, and `-1` ranks every folder at any depth. Totals are always
  recursive, so with `-1` a parent always outranks its own children.
* `timeout` (default 30 seconds, `0` for no limit) bounds the whole check. A
  scan that runs out of time is aborted and returns `timeout-state` (default
  UNKNOWN), whatever the thresholds say about the part it saw: a scan that did
  not finish cannot say which entries are the largest. The message still lists
  the best of what it saw, followed by
  `(scan timed out after Ns; the result is partial)`. When `method=auto` tried
  the Master File Table first and had to walk instead, the walk only gets what
  is left of the time, and the message says why the table could not be used.

With no thresholds the check is OK and simply lists what it found. Thresholds
apply to each ranked entry, so `warning=size > 10G` warns as soon as any of the
`top` entries is larger than 10 GB. A size threshold also produces perfdata, one
value per entry and named after its path. Sizes are logical file sizes, as a
directory listing shows them. Alternate data streams are not counted.

#### How it scans (`method`)

| `method` | What it does |
|----------|--------------|
| `auto` (default) | Reads the NTFS Master File Table when it can, and walks the folder tree otherwise. |
| `mft` | Reads the Master File Table, and fails (UNKNOWN, with the reason) when it cannot. |
| `walk` | Always walks the folder tree. |

Reading the **Master File Table** (Windows only) means one sequential read of
every file record on the volume, rather than a directory listing per folder. On
a large volume that is the difference between seconds and many minutes. It
needs a local NTFS volume and administrator rights to open the volume for raw
reads. The service account has those rights; an interactive `nscp test` that
is not elevated does not, and `auto` then walks instead. ReFS, FAT and exFAT
volumes and network shares are always walked. The legacy Windows XP build
leaves the Master File Table reader out: it always walks, and `method=mft`
returns UNKNOWN there.

Some things to know about the MFT scan:

* It reads the **whole volume's** table, however small the folder you asked
  about. That takes seconds, and memory while the scan runs: about 20 bytes
  per file on the volume (about 35 with `type=folders`), so a few hundred MB
  for a volume of ten million files. For a small folder, `method=walk` is
  faster.
* It sees the table **as written to disk**. NTFS writes changes to the table
  lazily, so a file created or grown in the last few seconds may not show up
  yet.
* A **hard-linked** file is counted once, under whichever of its links lies
  inside `path` (and matches `pattern`, when one is given). A walk counts it once per link. That is why a walk of
  `C:\Windows` puts `WinSxS` and `System32` well above their real disk usage:
  most of `System32` is hard links into `WinSxS`.

On **Linux** there is no filesystem-independent equivalent of the Master File
Table to read, so the check always walks, using `fts(3)`. `method=mft` returns
UNKNOWN there.

#### Links, junctions and mount points

Neither method follows a link. On Windows every reparse point that stands in
for another path is skipped: symbolic links, junctions, volume mount points and
WSL links. Deduplicated and cloud-backed files are reparse points too, but they
are real files and are counted. On Linux symbolic links are skipped, and so are
other filesystems mounted beneath `path`, unless you set
`same-filesystem=false`.

Folders the agent cannot open are skipped, and their contents are left out of
the totals.

#### Access control

`path` is held against `file access` in `[/settings/disk]`, the same gate as
`check_files` (see [Restricting what a check may read](../../concepts/check-access.md)).
Only the root is checked. Since neither scan follows a link, everything reported
lies beneath a root that passed.

**Jump to section:**

* [Sample Commands](#check_largest_files_samples)
* [Data sources and privileges](#check_largest_files_sources)
* [Command-line Arguments](#check_largest_files_options)
* [Filter keywords](#check_largest_files_filter_keys)


<a id="check_largest_files_samples"></a>
#### Sample Commands

**The five largest files under a folder**

```
check_largest_files path=C:\Windows top=5
OK: C:\Windows\Installer\638c1ee.msi (639.852MB), C:\Windows\Installer\5f92.msi (376.047MB), C:\Windows\System32\Microsoft-Edge-WebView\msedge.dll (327.746MB), C:\Windows\WinSxS\amd64_microsoft-edge-webview_31bf3856ad364e35_10.0.26100.9711_none_2e9083253adbaceb\msedge.dll (327.746MB), C:\Windows\WinSxS\amd64_microsoft-edge-webview_31bf3856ad364e35_10.0.26100.9444_none_2eb3af6f3ac0f200\msedge.dll (325.891MB)
```

**The largest folders directly under a folder**

```
check_largest_files path=C:\Windows type=folders top=5
OK: C:\Windows\WinSxS (17.753GB), C:\Windows\System32 (10.008GB), C:\Windows\Installer (5.893GB), C:\Windows\assembly (3.502GB), C:\Windows\SystemApps (1.36GB)
```

This was a walk, which counts a hard-linked file once per link (see
*How it scans* above).

**Alert on large log files**

```
check_largest_files path=C:\Windows top=3 pattern=*.log "warning=size > 10M" "critical=size > 100M"
CRITICAL: C:\Windows\Logs\CBS\CbsPersist_20261020173512.log (320.883MB), C:\Windows\Logs\CBS\CbsPersist_20261025144928.log (16.392MB), C:\Windows\debug\WIA\wiatrace.bak.log (16MB)|'C:\Windows\Logs\CBS\CbsPersist_20261020173512.log'=320.88317MB;10;100 'C:\Windows\Logs\CBS\CbsPersist_20261025144928.log'=16.39163MB;10;100 'C:\Windows\debug\WIA\wiatrace.bak.log'=16.00015MB;10;100
```

**Warn when a folder grows (Linux)**

```
check_largest_files path=/usr type=folders top=3 "warning=size > 1G" "critical=size > 5G"
WARNING: /usr/lib (1.258GB), /usr/share (403.404MB), /usr/bin (222.715MB)|'/usr/lib'=1.25844GB;1;5 '/usr/share'=0.39394GB;1;5 '/usr/bin'=0.21749GB;1;5
```

**Rank folders at every depth, with their file counts**

```
check_largest_files path=C:\Windows\System32 type=folders folder-depth=-1 top=3 "detail-syntax=${path}: ${size} in ${file_count} files"
OK: C:\Windows\System32\DriverStore: 4.945GB in 10816 files, C:\Windows\System32\DriverStore\FileRepository: 4.942GB in 9856 files, C:\Windows\System32\DriverStore\FileRepository\nv_dispig.inf_amd64_cc526ccc3287f5cd: 2.675GB in 360 files
```

**A compact, ranked list**

```
check_largest_files path=C:\Windows top=3 "detail-syntax=${rank}. ${name} ${size}"
OK: 1. 638c1ee.msi 639.852MB, 2. 5f92.msi 376.047MB, 3. msedge.dll 327.746MB
```

**Nothing above the minimum size**

```
check_largest_files path=/var/log top=3 pattern=*.log min-size=1M
OK: No files found
```

**Insisting on the Master File Table without the rights to read it**

```
check_largest_files path=C:\Windows method=mft
Unable to read the MFT for C:\Windows: unable to open the volume for reading (this needs administrator rights): 5: Access is denied.
```



<a id="check_largest_files_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                                          | Provides                                                                                   | Privilege   | Notes  |
|----------|-----------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------------------------------------|-------------|--------|
| Windows  | NTFS Master File Table: raw volume handle (`CreateFileW` on `\\?\Volume{...}`) and `FSCTL_GET_NTFS_VOLUME_DATA` | file and folder sizes with `method=auto` (default) or `method=mft`                         | elevated    | note 1 |
| Windows  | Directory walk with `FindFirstFileEx`                                                                           | file and folder sizes on ReFS/FAT/exFAT, network shares, unelevated runs, or `method=walk` | conditional | note 2 |
| Linux    | Directory walk with `fts(3)` (`FTS_PHYSICAL`, `FTS_XDEV`)                                                       | file and folder sizes                                                                      | conditional | note 3 |
| macOS    | Directory walk with `fts(3)` (`FTS_PHYSICAL`, `FTS_XDEV`)                                                       | file and folder sizes                                                                      | conditional | note 4 |

1. Only for a folder on a local NTFS volume; the legacy XP build has no MFT reader. *Without it:* `auto` falls back to the directory walk; `method=mft` fails with "Unable to read the MFT for &lt;path&gt;: ..." (opening the volume "needs administrator rights").
2. Needs list access to the folders walked. Name-surrogate reparse points (links, junctions) are not followed. Paths are also held against `file access` in `[/settings/disk]`. *Without it:* "Unable to read folder &lt;path&gt;: &lt;error&gt;" when the root cannot be opened.
3. Needs search and list access to the folders walked; stays on the root's filesystem and does not follow symbolic links. Paths are also held against `file access` in `[/settings/disk]`. *Without it:* "Unable to read folder &lt;path&gt;: &lt;error&gt;" when the root cannot be read.
4. Needs search and list access to the folders walked; stays on the root's filesystem and does not follow symbolic links. macOS also keeps some folders (Mail, Desktop, Documents, removable and network volumes) from a process without Full Disk Access, root included. Paths are also held against `file access` in `[/settings/disk]`. *Without it:* "Unable to read folder &lt;path&gt;: &lt;error&gt;" when the root cannot be read.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_largest_files_options"></a>
#### Command-line Arguments

<a id="check_largest_files_path"></a>
<a id="check_largest_files_min-size"></a>
<a id="check_largest_files_pattern"></a>

        
        
        
        
        
        
        
        
        
        
        
        
| Option                                                  | Default Value | Description                                                                                                                                                                                                                                        |
|---------------------------------------------------------|---------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| path                                                    |               | The folder to scan, for instance C:\ or /var.                                                                                                                                                                                                      |
| [type](#check_largest_files_type)                       | files         | What to rank: files (the largest files anywhere beneath path) or folders (the folders beneath path with the largest recursive total).                                                                                                              |
| [top](#check_largest_files_top)                         | 10            | How many files (or folders) to return, largest first.                                                                                                                                                                                              |
| min-size                                                |               | Ignore anything smaller than this, for instance 100M or 1G (K, M, G and T are powers of 1024). In folder mode it applies to the folder totals.                                                                                                     |
| pattern                                                 |               | Only count files whose name matches this mask, for instance *.log (* and ? are wildcards; case insensitive on Windows). In folder mode it selects the files that count towards the totals.                                                         |
| [folder-depth](#check_largest_files_folder-depth)       | 1             | Folder mode: which folders are ranked. 1 ranks the direct children of path, N ranks every folder down to N levels below it and -1 every folder at any depth. Totals are always recursive.                                                          |
| [timeout](#check_largest_files_timeout)                 | 30            | Abort the scan after this many seconds and return timeout-state (UNKNOWN by default), with what was found so far in the message. 0 means no limit.                                                                                                 |
| [timeout-state](#check_largest_files_timeout-state)     | unknown       | The status to return when the scan timed out: ok, warning, critical or unknown. It replaces whatever the partial result would have been, since a scan that did not finish cannot say what the largest entries are.                                 |
| [method](#check_largest_files_method)                   | auto          | How to scan. auto reads the NTFS Master File Table when it can (Windows, a local NTFS volume and administrator rights) and walks the folder tree otherwise; mft insists on the Master File Table and fails without it; walk always walks the tree. |
| [same-filesystem](#check_largest_files_same-filesystem) | true          | Do not descend into other filesystems mounted beneath path (Linux). On Windows a mounted volume is a reparse point and is never entered.                                                                                                           |
| [w](#check_largest_files_w)                             |               | Short form of warning: -w N is the same as warning="size > N" and replaces the default warning.                                                                                                                                                    |
| [c](#check_largest_files_c)                             |               | Short form of critical: -c N is the same as critical="size > N" and replaces the default critical.                                                                                                                                                 |



<h5 id="check_largest_files_type">type:</h5>

What to rank: files (the largest files anywhere beneath path) or folders (the folders beneath path with the largest recursive total).

*Default Value:* `files`

<h5 id="check_largest_files_top">top:</h5>

How many files (or folders) to return, largest first.

*Default Value:* `10`

<h5 id="check_largest_files_folder-depth">folder-depth:</h5>

Folder mode: which folders are ranked. 1 ranks the direct children of path, N ranks every folder down to N levels below it and -1 every folder at any depth. Totals are always recursive.

*Default Value:* `1`

<h5 id="check_largest_files_timeout">timeout:</h5>

Abort the scan after this many seconds and return timeout-state (UNKNOWN by default), with what was found so far in the message. 0 means no limit.

*Default Value:* `30`

<h5 id="check_largest_files_timeout-state">timeout-state:</h5>

The status to return when the scan timed out: ok, warning, critical or unknown. It replaces whatever the partial result would have been, since a scan that did not finish cannot say what the largest entries are.

*Default Value:* `unknown`

<h5 id="check_largest_files_method">method:</h5>

How to scan. auto reads the NTFS Master File Table when it can (Windows, a local NTFS volume and administrator rights) and walks the folder tree otherwise; mft insists on the Master File Table and fails without it; walk always walks the tree.

*Default Value:* `auto`

<h5 id="check_largest_files_same-filesystem">same-filesystem:</h5>

Do not descend into other filesystems mounted beneath path (Linux). On Windows a mounted volume is a reparse point and is never entered.

*Default Value:* `true`

<h5 id="check_largest_files_w">w:</h5>

Short form of warning: -w N is the same as warning="size > N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.


<h5 id="check_largest_files_c">c:</h5>

Short form of critical: -c N is the same as critical="size > N" and replaces the default critical.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.



**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                              | Default Value             |
|---------------------------------------------------------------------------------------------------------------------|---------------------------|
| <a id="check_largest_files_filter"></a>[filter](../common-options.md#filter)                                        |                           |
| <a id="check_largest_files_warning"></a>[warning](../common-options.md#warning)                                     |                           |
| <a id="check_largest_files_warn"></a>[warn](../common-options.md#warn)                                              |                           |
| <a id="check_largest_files_critical"></a>[critical](../common-options.md#critical)                                  |                           |
| <a id="check_largest_files_crit"></a>[crit](../common-options.md#crit)                                              |                           |
| <a id="check_largest_files_ok"></a>[ok](../common-options.md#ok)                                                    |                           |
| <a id="check_largest_files_debug"></a>[debug](../common-options.md#debug)                                           | false                     |
| <a id="check_largest_files_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                     |
| <a id="check_largest_files_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                        |
| <a id="check_largest_files_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                           |
| <a id="check_largest_files_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                     |
| <a id="check_largest_files_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                         |
| <a id="check_largest_files_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}        |
| <a id="check_largest_files_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                           |
| <a id="check_largest_files_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No files found |
| <a id="check_largest_files_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${path} (${size})         |
| <a id="check_largest_files_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${path}                   |
| <a id="check_largest_files_show-query"></a>[show-query](../common-options.md#show-query)                            | false                     |
| <a id="check_largest_files_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                           |
| <a id="check_largest_files_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                           |
| <a id="check_largest_files_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                        |
| <a id="check_largest_files_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                           |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_largest_files_filter_keys"></a>
#### Filter keywords

| Option     | Description                                                   |
|------------|---------------------------------------------------------------|
| file_count | Number of files counted in a folder's total (1 for a file)    |
| name       | Name of the file or folder (the last path element)            |
| path       | Full path of the file or folder                               |
| rank       | Position in the list, 1 being the largest                     |
| size       | Size in bytes: the file's size, or a folder's recursive total |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_mount

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check that a filesystem is mounted with the expected fstype and options.

#### About `check_mount`

`check_mount` verifies that filesystems are mounted, and optionally that they
are mounted with the expected filesystem type and options. It reads the live
mount table (`/proc/self/mounts` via `getmntent`) so it reflects the actual
running state, not `/etc/fstab`. It is implemented on **Unix only**; on Windows
it reports that it is not supported.

Behaviour at a glance:

* With no `mount=` it inspects every *real* mount (pseudo-filesystems such as
  `proc`, `sysfs`, `cgroup`, `tmpfs` overlays … are skipped).
* With `mount=<path>` it inspects only that mount point, and reports
  **CRITICAL** `not mounted` when nothing is mounted there.
* `fstype=<type>` requires the mount to use that filesystem type; a mismatch is
  flagged as an `expected fstype differs` issue.
* `options=<a,b,c>` requires each listed mount option to be present; any missing
  option is flagged as a `missing options` issue.

Default thresholds: **warning** `has_issues = 1`, **critical**
`issues like 'not mounted'`. So a missing filesystem is CRITICAL while a
fstype/options mismatch is WARNING out of the box; override `warning=` /
`critical=` to change that.

**Jump to section:**

* [Sample Commands](#check_mount_samples)
* [Data sources and privileges](#check_mount_sources)
* [Command-line Arguments](#check_mount_options)
* [Filter keywords](#check_mount_filter_keys)


<a id="check_mount_samples"></a>
#### Sample Commands

**Check that every real filesystem is mounted as expected:**

```
check_mount
OK: mounts are as expected
```

**Check a single mount point:**

```
check_mount mount=/
OK: mounts are as expected
```

**Require a specific filesystem type (warns when it differs):**

```
check_mount mount=/ fstype=zfs
WARNING: mount / expected fstype differs: zfs != ext4
```

**Require specific mount options (e.g. that `/` is mounted read-write with `noatime`):**

```
check_mount mount=/ options=rw,noatime
WARNING: mount / missing options: noatime
```

**A mount point that is not mounted is CRITICAL:**

```
check_mount mount=/does/not/exist
CRITICAL: mount /does/not/exist not mounted
```

**Check via NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_mount --argument "mount=/data" --argument "fstype=ext4"
OK: mounts are as expected
```



<a id="check_mount_sources"></a>
#### Data sources and privileges

| Platform | Source                                                | Provides                             | Privilege | Notes  |
|----------|-------------------------------------------------------|--------------------------------------|-----------|--------|
| Linux    | `/proc/mounts` (fallback `/etc/mtab`) via `getmntent` | mount point, device, fstype, options | none      |        |
| macOS    | `getfsstat` (`MNT_NOWAIT`)                            | mount point, device, fstype, options | none      | note 1 |

1. There is no option string on macOS; `options` is rendered from the mount flags - `rw` or `ro` first, then `sync`, `noexec`, `nosuid`, `nodev`, `union`, `async`, `quarantine`, `local`, `quota`, `nobrowse`, `noowners`, `automounted`, `journaled`, `nouserxattr`, `noatime` for each flag that is set.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_mount_options"></a>
#### Command-line Arguments

<a id="check_mount_mount"></a>
<a id="check_mount_options"></a>
<a id="check_mount_fstype"></a>

        
        
        
| Option  | Default Value | Description                                              |
|---------|---------------|----------------------------------------------------------|
| mount   |               | The mount point to check (omit to check all real mounts) |
| options |               | The mount options to expect (comma separated)            |
| fstype  |               | The filesystem type to expect                            |




**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                      | Default Value                                  |
|-------------------------------------------------------------------------------------------------------------|------------------------------------------------|
| <a id="check_mount_filter"></a>[filter](../common-options.md#filter)                                        |                                                |
| <a id="check_mount_warning"></a>[warning](../common-options.md#warning)                                     | has_issues = 1                                 |
| <a id="check_mount_warn"></a>[warn](../common-options.md#warn)                                              |                                                |
| <a id="check_mount_critical"></a>[critical](../common-options.md#critical)                                  | issues like 'not mounted'                      |
| <a id="check_mount_crit"></a>[crit](../common-options.md#crit)                                              |                                                |
| <a id="check_mount_ok"></a>[ok](../common-options.md#ok)                                                    |                                                |
| <a id="check_mount_debug"></a>[debug](../common-options.md#debug)                                           | false                                          |
| <a id="check_mount_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                          |
| <a id="check_mount_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                        |
| <a id="check_mount_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                |
| <a id="check_mount_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                          |
| <a id="check_mount_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                              |
| <a id="check_mount_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                     |
| <a id="check_mount_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): mounts are as expected              |
| <a id="check_mount_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | check_mount found nothing matching this filter |
| <a id="check_mount_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | mount ${mount} ${issues}                       |
| <a id="check_mount_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${mount}                                       |
| <a id="check_mount_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                          |
| <a id="check_mount_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                |
| <a id="check_mount_c"></a>[c](../common-options.md#c)                                                       |                                                |
| <a id="check_mount_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                |
| <a id="check_mount_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                             |
| <a id="check_mount_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                |
| <a id="check_mount_w"></a>[w](../common-options.md#w)                                                       |                                                |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_mount_filter_keys"></a>
#### Filter keywords

| Option     | Description                                        |
|------------|----------------------------------------------------|
| device     | Device backing this mount                          |
| fstype     | Filesystem type of this mount                      |
| has_issues | 1 when any issue was found, else 0                 |
| issues     | Issues found (empty when the mount is as expected) |
| mount      | Path of the mounted folder                         |
| options    | Mount options                                      |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_shadowcopy

*Available on Windows only.*

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check VSS shadow-copy (Volume Shadow Copy) recency, count and shadow-storage usage per volume. Windows only.

#### About `check_shadowcopy`

`check_shadowcopy` verifies **Volume Shadow Copy Service (VSS)** snapshots — the
data behind "Previous Versions", scheduled restore points and many backup
products. It answers "does each volume still have a *recent* shadow copy, and is
shadow storage healthy?", which is often the first sign that a backup / snapshot
job has silently stopped running.

It reads `Win32_ShadowCopy` (one row per snapshot) and groups it by volume, then
joins per-volume usage from `Win32_ShadowStorage`. One row is produced per volume
that has at least one shadow copy.

`newest` is seconds, so threshold it with durations: `newest > 26h`, `newest > 2d`.

Defaults: **WARNING** when `newest > 26h`, **CRITICAL** when `newest > 50h` — i.e.
tuned for roughly **daily** snapshots; loosen them (`newest > 8d`) for weekly
schedules. The empty state is **OK**: a volume with no shadow copies is common
and not inherently a problem. If snapshots are *required*, pass
`empty-state=critical` so their absence is alerted.

**Caveats:** shadow copies are transient (VSS deletes the oldest when storage
fills), so a shrinking `copies` or rising `used_pct` is an early warning that
older restore points are being aged out. `max_size` is 0 when shadow storage is
configured as "unbounded", which makes `used_pct` inert by design.

**Jump to section:**

* [Sample Commands](#check_shadowcopy_samples)
* [Data sources and privileges](#check_shadowcopy_sources)
* [Command-line Arguments](#check_shadowcopy_options)
* [Filter keywords](#check_shadowcopy_filter_keys)


<a id="check_shadowcopy_samples"></a>
#### Sample Commands

**Default check on a volume with recent snapshots:**

```
check_shadowcopy
OK: \\?\Volume{4c2b...}\: 12 copies, newest 2026-07-11 07:00:03 UTC
```

**Default check on a host with no shadow copies (empty state is OK):**

```
check_shadowcopy
OK: No shadow copies found
```

**Require snapshots to exist — alert when there are none:**

```
check_shadowcopy empty-state=critical
CRITICAL: No shadow copies found
```

**Alert when the newest snapshot is stale (weekly schedule):**

```
check_shadowcopy "warning=newest > 8d" "critical=newest > 15d"
OK: \\?\Volume{4c2b...}\: 4 copies, newest 2026-07-09 02:00:01 UTC
```

**Alert when shadow storage is nearly full (oldest restore points about to age out):**

```
check_shadowcopy "warning=used_pct > 80" "critical=used_pct > 95"
WARNING: \\?\Volume{4c2b...}\: 20 copies, newest 2026-07-11 07:00:03 UTC
```

**Require at least a minimum number of restore points per volume:**

```
check_shadowcopy "critical=copies < 3"
OK: \\?\Volume{4c2b...}\: 12 copies, newest 2026-07-11 07:00:03 UTC
```

**Custom output with counts and storage usage:**

```
check_shadowcopy "top-syntax=%(status): %(list)" "detail-syntax=%(volume): %(copies) copies, %(used) of %(max_size) used (%(used_pct)%)"
OK: \\?\Volume{4c2b...}\: 12 copies, 1610612736 of 10737418240 used (15%)
```

**Over NRPE against a remote host:**

```
check_nscp_client --host 192.168.56.103 --command check_shadowcopy --argument "warning=newest > 26h"
OK: \\?\Volume{4c2b...}\: 12 copies, newest 2026-07-11 07:00:03 UTC
```



<a id="check_shadowcopy_sources"></a>
#### Data sources and privileges

| Platform | Source                                   | Provides                                       | Privilege        | Requires                                               | Notes  |
|----------|------------------------------------------|------------------------------------------------|------------------|--------------------------------------------------------|--------|
| Windows  | WMI `Win32_ShadowCopy` (`root\CIMV2`)    | copies, newest, newest_date per volume         | *not determined* | Windows Management Instrumentation (`Winmgmt`) service | note 1 |
| Windows  | WMI `Win32_ShadowStorage` (`root\CIMV2`) | used, allocated, max_size, used_pct per volume | *not determined* | Windows Management Instrumentation (`Winmgmt`) service | note 2 |

1. *Without it:* WMI errors are swallowed: no rows, so the check returns its empty state (OK by default).
2. *Without it:* Shadow-storage keywords stay empty for the volume.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_shadowcopy_options"></a>
#### Command-line Arguments

        
        
| Option                   | Default Value | Description                                                                                          |
|--------------------------|---------------|------------------------------------------------------------------------------------------------------|
| [w](#check_shadowcopy_w) | 26h           | Short form of warning: -w N is the same as warning="newest > N" and replaces the default warning.    |
| [c](#check_shadowcopy_c) | 50h           | Short form of critical: -c N is the same as critical="newest > N" and replaces the default critical. |



<h5 id="check_shadowcopy_w">w:</h5>

Short form of warning: -w N is the same as warning="newest > N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).

*Default Value:* `26h`

<h5 id="check_shadowcopy_c">c:</h5>

Short form of critical: -c N is the same as critical="newest > N" and replaces the default critical.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).

*Default Value:* `50h`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                           | Default Value                                                |
|------------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------|
| <a id="check_shadowcopy_filter"></a>[filter](../common-options.md#filter)                                        |                                                              |
| <a id="check_shadowcopy_warning"></a>[warning](../common-options.md#warning)                                     | newest > 26h                                                 |
| <a id="check_shadowcopy_warn"></a>[warn](../common-options.md#warn)                                              |                                                              |
| <a id="check_shadowcopy_critical"></a>[critical](../common-options.md#critical)                                  | newest > 50h                                                 |
| <a id="check_shadowcopy_crit"></a>[crit](../common-options.md#crit)                                              |                                                              |
| <a id="check_shadowcopy_ok"></a>[ok](../common-options.md#ok)                                                    |                                                              |
| <a id="check_shadowcopy_debug"></a>[debug](../common-options.md#debug)                                           | false                                                        |
| <a id="check_shadowcopy_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                        |
| <a id="check_shadowcopy_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                                           |
| <a id="check_shadowcopy_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                              |
| <a id="check_shadowcopy_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                        |
| <a id="check_shadowcopy_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                            |
| <a id="check_shadowcopy_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                           |
| <a id="check_shadowcopy_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) volume(s) have recent shadow copies. |
| <a id="check_shadowcopy_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No shadow copies found                            |
| <a id="check_shadowcopy_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${volume}: ${copies} copies, newest ${newest_date}           |
| <a id="check_shadowcopy_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${volume}                                                    |
| <a id="check_shadowcopy_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                        |
| <a id="check_shadowcopy_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                              |
| <a id="check_shadowcopy_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                              |
| <a id="check_shadowcopy_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                           |
| <a id="check_shadowcopy_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                              |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_shadowcopy_filter_keys"></a>
#### Filter keywords

| Option          | Description                                                                                                        |
|-----------------|--------------------------------------------------------------------------------------------------------------------|
| allocated       | Shadow storage currently allocated in bytes                                                                        |
| convert_bytes() | Convert a byte count to a specific unit and return the numeric value (1024-based). Useful in thresholds.           |
| copies          | Number of shadow copies on this volume                                                                             |
| format_bytes()  | Format a number as a human-readable byte string.                                                                   |
| format_number() | Render a number with a fixed number of decimals, using the check's decimal and thousands separators.               |
| max_size        | Shadow storage maximum in bytes (0 if unbounded/unresolved)                                                        |
| newest          | Seconds since the newest shadow copy (-1 if unknown); threshold with durations, e.g. newest > 26h                  |
| newest_date     | Timestamp of the newest shadow copy on this volume (UTC)                                                           |
| scale()         | Divide a value by a divisor. Useful for arbitrary unit conversions (e.g. decimal Mbps with scale(value, 1000000)). |
| used            | Shadow storage used on this volume in bytes (takes units, e.g. used > 10G)                                         |
| used_pct        | Percentage of the shadow-storage maximum in use (0 when max_size is unbounded)                                     |
| volume          | Volume the shadow copies belong to (VolumeName device path)                                                        |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_share

*Available on Windows only.*

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check Windows SMB shares: list them, or verify that specific required shares exist. Windows only.

#### About `check_share`

`check_share` inspects the host's **SMB shares** (Windows `Win32_Share`). It has
two modes:

- **List mode** (no `share=`): enumerate every share on the host — useful for
  inventory or `show-all` output.
- **Required mode** (one or more `share=<name>`): verify that specific shares
  exist. Each requested share becomes a row with an `exists` flag, and the check
  is **CRITICAL** when a required share is missing (default `crit=not exists`).

This complements `check_uncpath`, which checks a *remote* share's free space, 
with the server-side "are my shares published?" view.

Each share (or requested share name) becomes one row in the filter.

Defaults: `crit=not exists` (inert in list mode, since every listed share
exists), empty-state **OK** (a host with no shares is not inherently a problem).
Windows share names are case-insensitive, so `share=public` matches a `Public`
share.

**Jump to section:**

* [Sample Commands](#check_share_samples)
* [Data sources and privileges](#check_share_sources)
* [Command-line Arguments](#check_share_options)
* [Filter keywords](#check_share_filter_keys)


<a id="check_share_samples"></a>
#### Sample Commands

**List all shares on the host:**

```
check_share
OK: All 3 share(s) ok.|'count'=3
```

**Verify a required share exists (present → OK):**

```
check_share share=C$
OK: C$ (type=disk, path=C:\, exists=1)|'count'=1
```

**Verify a required share exists (missing → CRITICAL):**

```
check_share share=Public
CRITICAL: Public (type=disk, path=, exists=0)|'count'=1
```

**Require several shares at once:**

```
check_share share=Public share=Profiles share=Software
OK: All 3 share(s) ok.|'count'=3
```

**Alert if any non-administrative share is unexpectedly published:**

```
check_share "crit=is_admin = 0" "top-syntax=%(status): %(problem_list)" "detail-syntax=%(name) -> %(path)"
OK: All 5 share(s) ok.
```

**List only non-admin (user-created) shares with their paths:**

```
check_share "filter=is_admin = 0" "top-syntax=%(status): %(list)" "detail-syntax=%(name) (%(type)) -> %(path)"
OK: Public (disk) -> C:\Shared, Profiles (disk) -> D:\Profiles
```

**Over NRPE against a file server:**

```
check_nscp_client --host 192.168.56.103 --command check_share --argument "share=Public" --argument "share=Profiles"
OK: All 2 share(s) ok.
```



<a id="check_share_sources"></a>
#### Data sources and privileges

| Platform | Source                           | Provides                              | Privilege        | Requires                                               | Notes  |
|----------|----------------------------------|---------------------------------------|------------------|--------------------------------------------------------|--------|
| Windows  | WMI `Win32_Share` (`root\CIMV2`) | name, path, description, type, exists | *not determined* | Windows Management Instrumentation (`Winmgmt`) service | note 1 |

1. *Without it:* WMI errors are swallowed: no shares are listed, so every `share=` is reported missing.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_share_options"></a>
#### Command-line Arguments

<a id="check_share_share"></a>

        
| Option | Default Value | Description                                                                                                                                           |
|--------|---------------|-------------------------------------------------------------------------------------------------------------------------------------------------------|
| share  |               | Require a specific share to exist (repeatable). The check is CRITICAL when a requested share is missing. When omitted, all shares are listed instead. |




**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                      | Default Value                                          |
|-------------------------------------------------------------------------------------------------------------|--------------------------------------------------------|
| <a id="check_share_filter"></a>[filter](../common-options.md#filter)                                        |                                                        |
| <a id="check_share_warning"></a>[warning](../common-options.md#warning)                                     |                                                        |
| <a id="check_share_warn"></a>[warn](../common-options.md#warn)                                              |                                                        |
| <a id="check_share_critical"></a>[critical](../common-options.md#critical)                                  | not exists                                             |
| <a id="check_share_crit"></a>[crit](../common-options.md#crit)                                              |                                                        |
| <a id="check_share_ok"></a>[ok](../common-options.md#ok)                                                    |                                                        |
| <a id="check_share_debug"></a>[debug](../common-options.md#debug)                                           | false                                                  |
| <a id="check_share_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                  |
| <a id="check_share_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                                     |
| <a id="check_share_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                        |
| <a id="check_share_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                  |
| <a id="check_share_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                      |
| <a id="check_share_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                     |
| <a id="check_share_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) share(s) ok.                   |
| <a id="check_share_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No shares found                             |
| <a id="check_share_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name} (type=${type}, path=${path}, exists=${exists}) |
| <a id="check_share_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                                                |
| <a id="check_share_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                  |
| <a id="check_share_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                        |
| <a id="check_share_c"></a>[c](../common-options.md#c)                                                       |                                                        |
| <a id="check_share_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                        |
| <a id="check_share_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                     |
| <a id="check_share_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                        |
| <a id="check_share_w"></a>[w](../common-options.md#w)                                                       |                                                        |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_share_filter_keys"></a>
#### Filter keywords

| Option      | Description                                                 |
|-------------|-------------------------------------------------------------|
| description | Share description / comment                                 |
| exists      | 1 if the share exists (0 for a requested-but-missing share) |
| is_admin    | 1 for an administrative share (C$, ADMIN$, IPC$)            |
| name        | Share name (e.g. C$, Public)                                |
| path        | Local path the share maps to (empty for IPC$)               |
| type        | Share kind: disk, printer, device, ipc or unknown           |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_single_file

Check various aspects of a single file (size, age, line count, version, ...). Simpler alternative to check_files when you only need to inspect one specific file.

#### About `check_single_file`

`check_single_file` is a focused variant of [`check_files`](#check_files)
for inspecting a single, known path. There is no `path` + `pattern` scan and
no recursion — you point it at one file and apply a filter / threshold to its
attributes (`size`, `age`, `version`, `line_count`, …).

Behaviour at a glance:

* If `file=` (or its alias `path=`) is missing → **UNKNOWN** with
  `No file specified (use file=<path>)`.
* If the file does not exist (or the path points at a directory) →
  **UNKNOWN** with `File not found: <path>`.
* Otherwise the single file is fed to the filter and `warn` / `crit`
  decide the status. With no thresholds the result is **OK** confirming
  the file exists.


#### Files that are legitimately absent (`ignore-missing`)

By default a missing file fails the check, which is what you want when the file
is supposed to be there:

```
check_single_file file=/var/reports/nightly.csv
File not found: /var/reports/nightly.csv
```

Some files are only there some of the time — a lock file, a report written
after a run, a spool entry. `ignore-missing=true` returns OK instead, naming
the path so the result cannot be mistaken for "the file was inspected and was
fine":

```
check_single_file file=/var/reports/nightly.csv ignore-missing=true
File not found (ignored): /var/reports/nightly.csv
```

A file that *is* present is checked exactly as before; the option only affects
the missing case.

The same option exists on [`check_files`](#check_files) (for scan paths) and
[`check_drivesize`](#check_drivesize) (for optional mounts).

**Jump to section:**

* [Sample Commands](#check_single_file_samples)
* [Data sources and privileges](#check_single_file_sources)
* [Command-line Arguments](#check_single_file_options)
* [Filter keywords](#check_single_file_filter_keys)


<a id="check_single_file_samples"></a>
#### Sample Commands

**Confirm a file exists (no thresholds)**

```
check_single_file file=C:/Windows/System32/notepad.exe
L        cli OK: notepad.exe (size=201728, age=12345)
```

**Warn when a log file grows too large**

```
check_single_file file=C:/logs/app.log "warn=size > 10M" "crit=size > 100M"
L        cli OK: app.log (size=524288, age=42)
```

**Warn when a file becomes stale (age in seconds)**

```
check_single_file file=C:/windows/WindowsUpdate.log "warn=age > 5m" "crit=age > 1h"
L        cli CRITICAL: WindowsUpdate.log (size=276, age=917)
```

**Check a specific binary's version**

```
check_single_file file="C:/Windows/System32/notepad.exe" "crit=version != '1.2.3.4'" "detail-syntax=%(filename): %(version)"
L        cli CRITICAL: notepad.exe: 6.2.26100.8115
```

**Custom output formatting**

The same `top-syntax` / `detail-syntax` / `ok-syntax` keys as `check_files`
are accepted. Because there is exactly one item, `%(list)` in the top
template expands to the detail line for that single file:

```
check_single_file file=C:/windows/WindowsUpdate.log "warn=size > 1M" "top-syntax=%(status) %(list)" "detail-syntax=%(filename) is %(size) bytes, last written %(written)"
L        cli OK: OK WindowsUpdate.log is 276 bytes, last written 2026-04-30 11:42:36
```

**`path=` works as an alias for `file=`**

This makes it easy to migrate command lines from `check_files`:

```
check_single_file path=C:/Windows/win.ini
L        cli OK: win.ini (size=92, age=873123)
```


**Treat a file that is not there yet as OK (`ignore-missing`):**

```
check_single_file file=/tmp/no-such-report.csv ignore-missing=true
File not found (ignored): /tmp/no-such-report.csv
```



<a id="check_single_file_sources"></a>
#### Data sources and privileges

| Platform | Source                                             | Provides                                            | Privilege        | Requires                                                                  | Notes  |
|----------|----------------------------------------------------|-----------------------------------------------------|------------------|---------------------------------------------------------------------------|--------|
| Windows  | `FindFirstFile` on the named file                  | name, path, size, times, attributes                 | conditional      |                                                                           | note 1 |
| Windows  | File contents (`fopen`)                            | line_count, md5/sha1/sha256/sha384/sha512 checksums | conditional      | OpenSSL in the build for the checksum keywords (they are empty otherwise) | note 2 |
| Windows  | `GetFileVersionInfo`                               | version                                             | *not determined* |                                                                           |        |
| Linux    | `stat` on the named file (follows a symbolic link) | name, path, size, times                             | conditional      |                                                                           | note 3 |
| Linux    | File contents (`fopen`)                            | line_count, md5/sha1/sha256/sha384/sha512 checksums | conditional      | OpenSSL in the build for the checksum keywords (they are empty otherwise) | note 4 |
| macOS    | `stat` on the named file (follows a symbolic link) | name, path, size, times                             | conditional      |                                                                           | note 5 |
| macOS    | File contents (`fopen`)                            | line_count, md5/sha1/sha256/sha384/sha512 checksums | conditional      | OpenSSL in the build for the checksum keywords (they are empty otherwise) | note 6 |

1. Needs access to the file's folder for the agent's account. Paths are also held against `file access` in `[/settings/disk]`. *Without it:* "File not found: &lt;path&gt;" (or OK with `ignore-missing=true`).
2. Needs read access to the file; only read when one of these keywords is used.
3. Needs search access to the file's folders for the agent's account. Paths are also held against `file access` in `[/settings/disk]`. *Without it:* "File not found: &lt;path&gt;" (or OK with `ignore-missing=true`).
4. Needs read access to the file; only read when one of these keywords is used. `version` is always empty on Linux.
5. Needs search access to the file's folders for the agent's account. macOS also keeps some folders (Mail, Desktop, Documents, removable and network volumes) from a process without Full Disk Access, root included. Paths are also held against `file access` in `[/settings/disk]`. *Without it:* "File not found: &lt;path&gt;" (or OK with `ignore-missing=true`).
6. Needs read access to the file; only read when one of these keywords is used. `version` is always empty on macOS.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_single_file_options"></a>
#### Command-line Arguments

<a id="check_single_file_file"></a>
<a id="check_single_file_path"></a>

        
        
        
        
        
| Option                                              | Default Value | Description                                                                                                                                                                                    |
|-----------------------------------------------------|---------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| file                                                |               | The file to check.                                                                                                                                                                             |
| path                                                |               | Alias for file.                                                                                                                                                                                |
| [ignore-missing](#check_single_file_ignore-missing) | false         | Return OK instead of failing when the file does not exist. Intended for files that are legitimately absent some of the time, such as a lock file or a report that is only written after a run. |
| [w](#check_single_file_w)                           |               | Short form of warning: -w N is the same as warning="age > N" and replaces the default warning.                                                                                                 |
| [c](#check_single_file_c)                           |               | Short form of critical: -c N is the same as critical="age > N" and replaces the default critical.                                                                                              |



<h5 id="check_single_file_ignore-missing">ignore-missing:</h5>

Return OK instead of failing when the file does not exist. Intended for files that are legitimately absent some of the time, such as a lock file or a report that is only written after a run.

*Default Value:* `false`

<h5 id="check_single_file_w">w:</h5>

Short form of warning: -w N is the same as warning="age > N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).


<h5 id="check_single_file_c">c:</h5>

Short form of critical: -c N is the same as critical="age > N" and replaces the default critical.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).



**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                            | Default Value                          |
|-------------------------------------------------------------------------------------------------------------------|----------------------------------------|
| <a id="check_single_file_filter"></a>[filter](../common-options.md#filter)                                        |                                        |
| <a id="check_single_file_warning"></a>[warning](../common-options.md#warning)                                     |                                        |
| <a id="check_single_file_warn"></a>[warn](../common-options.md#warn)                                              |                                        |
| <a id="check_single_file_critical"></a>[critical](../common-options.md#critical)                                  |                                        |
| <a id="check_single_file_crit"></a>[crit](../common-options.md#crit)                                              |                                        |
| <a id="check_single_file_ok"></a>[ok](../common-options.md#ok)                                                    |                                        |
| <a id="check_single_file_debug"></a>[debug](../common-options.md#debug)                                           | false                                  |
| <a id="check_single_file_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                  |
| <a id="check_single_file_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                     |
| <a id="check_single_file_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                        |
| <a id="check_single_file_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                  |
| <a id="check_single_file_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                      |
| <a id="check_single_file_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | %(status): %(list)                     |
| <a id="check_single_file_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(filename) is ok           |
| <a id="check_single_file_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No file inspected                      |
| <a id="check_single_file_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | %(filename) (size=%(size), age=%(age)) |
| <a id="check_single_file_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | %(filename)                            |
| <a id="check_single_file_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                  |
| <a id="check_single_file_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                        |
| <a id="check_single_file_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                        |
| <a id="check_single_file_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                     |
| <a id="check_single_file_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                        |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_single_file_filter_keys"></a>
#### Filter keywords

| Option          | Description                                                         |
|-----------------|---------------------------------------------------------------------|
| access          | Last access time                                                    |
| access_l        | Last access time (local time)                                       |
| access_u        | Last access time (UTC)                                              |
| age             | Seconds since file was last written; takes durations, e.g. age > 7d |
| average_size    | Average matched file size (aggregate; use on the total object)      |
| creation        | When file was created                                               |
| creation_l      | When file was created (local time)                                  |
| creation_u      | When file was created (UTC)                                         |
| extension       | The filename extension                                              |
| file            | The name of the file                                                |
| filename        | The name of the file                                                |
| folder_count    | Number of matched folders (aggregate; use on the total object)      |
| largest_size    | Largest matched file size (aggregate; use on the total object)      |
| line_count      | Number of lines in the file (text files)                            |
| md5_checksum    | MD5 checksum of the file content (hex)                              |
| name            | The name of the file                                                |
| path            | Path of file                                                        |
| sha1_checksum   | SHA-1 checksum of the file content (hex)                            |
| sha256_checksum | SHA-256 checksum of the file content (hex)                          |
| sha384_checksum | SHA-384 checksum of the file content (hex)                          |
| sha512_checksum | SHA-512 checksum of the file content (hex)                          |
| size            | File size                                                           |
| smallest_size   | Smallest matched file size (aggregate; use on the total object)     |
| type            | Type of item (file or dir)                                          |
| version         | Windows exe/dll file version (empty on Unix)                        |
| write           | Alias for written                                                   |
| written         | When file was last written to                                       |
| written_l       | When file was last written  to (local time)                         |
| written_u       | When file was last written  to (UTC)                                |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_smart

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check SMART health and predictive-failure attributes of physical drives (reallocated/pending sectors, uncorrectable errors, SSD wear, temperature).

Checks the SMART health of every physical drive: the drive's own pass/fail
verdict plus the attributes that give early warning of disk loss — reallocated,
pending and uncorrectable sectors, NVMe media errors and spare capacity, SSD
wear and temperature. One row is reported per drive.

The data is read natively, with no `smartctl` or vendor tool installed:

| Platform | Drive type | How it is read |
|----------|------------|----------------|
| Windows  | SATA/ATA   | `SMART_RCV_DRIVE_DATA` / `SMART_SEND_DRIVE_COMMAND` on `\\.\PhysicalDriveN` (`source=ioctl`) |
| Windows  | NVMe       | `IOCTL_STORAGE_QUERY_PROPERTY` for the SMART / Health Information log page (Windows 10 / Server 2016 and later) |
| Windows  | Anything the IOCTLs cannot reach | `MSStorageDriver_FailurePredictStatus` / `...Data` / `...Thresholds` in `root\WMI` (`source=wmi`) |
| Linux    | SATA/ATA on a libata port | `SG_IO` with an ATA PASS-THROUGH(16) command (`source=sg_io`) |
| Linux    | NVMe       | `NVME_IOCTL_ADMIN_CMD`, Get Log Page 02h (`source=nvme_ioctl`) |
| macOS    | NVMe       | The SMART / Health Information log page, through the IOKit plug-in of a driver that publishes `NVMe SMART Capable` (`source=iokit`) |
| macOS    | SATA/ATA   | IDENTIFY and the SMART commands, through the IOKit plug-in of a driver that publishes `SMART Capable` (`source=iokit`) |

A
Mac's drives are its whole disks (`/dev/disk0`); a mounted disk image is
one of them, with `smart_state=unsupported`.

#### Privileges

Reading SMART needs an elevated agent: the Windows service (LocalSystem) has
that by default. On Linux the ATA path needs `CAP_SYS_RAWIO` and the NVMe path
`CAP_SYS_ADMIN`, which in practice means running the agent as root.
On macOS the agent asks the drive's own driver, which decides who may. An
NVMe drive needs no privilege: the service account (`_nsclient`) can read it.
For a SATA drive that has not been established. If a read is refused, the
drive is `denied` and the check `UNKNOWN`, as described next.

#### Drives that cannot be read

A drive the filter keeps but whose SMART could not be read - `smart_state=denied`
(the agent is not elevated) or `error` (the read failed) - has not been checked,
so the check gives no verdict on it: the whole result is **UNKNOWN**, naming each
such drive and why, and carries **no performance data** (its counters would only
be placeholders). This holds next to drives that were read, too: the unread one
may be the failing one. A `filter` that excludes the drive takes it out of the
result like any other.

#### Drives without SMART

Virtual disks (virtio, Hyper-V, Storage Spaces), hardware RAID volumes and SAS
disks have no ATA or NVMe SMART to read; they get `smart_state=unsupported`. A
hypervisor's emulated disk is recognised by its model (`Msft Virtual Disk`,
`Virtual HD`, `VMware`, `QEMU`, `VBOX`, Xen, virtio) as well as by its bus, since
a Hyper-V Gen1 or VMware disk sits on an emulated ATA or SCSI bus. On Windows a
disk on any bus other than ATA/SATA or NVMe (USB, SD, SAS, iSCSI, RAID) is still
asked, since some drivers pass SMART through, but a failure there - including
failing to open the disk - is `unsupported` rather than `error` or `denied`;
only an ATA/SATA or NVMe drive that cannot be opened or read makes the check
UNKNOWN. The
default filter (`smart_state != 'unsupported'`) drops them, so a virtual machine
lands in the empty state — `UNKNOWN: No drives with SMART data found`. Add
`empty-state=ok` when the check is deployed to physical and virtual hosts alike.
SAS/SCSI log pages are not read. On macOS a disk is `unsupported` when its
driver does not offer SMART, which includes most USB enclosures, and nothing is
sent to it.

#### Values that are not reported

A drive only reports the attributes its vendor implements. Error counters it does
not keep (an NVMe drive has no "reallocated sectors") read `0`; measurements it
does not report (`temperature`, `wear`, `power_on_hours`, `power_cycles`,
`available_spare`, `data_written`, `data_read`) read `-1`. So `temperature > 55`
never fires on a drive without a temperature sensor.

`wear` is the share of the rated write endurance used, and may pass 100 on a
drive that has outlived its rating: the NVMe *percentage used*, or for an ATA SSD
the *Percentage Used Endurance Indicator* from the standard Device Statistics
log (log 04h, Solid State page 07h, read with SMART READ LOG). It is not taken
from the vendor "life remaining" attributes (177, 231, 233, 202, 169): those
mean different things per vendor and model - 233 is NAND gigabytes written on
some WD/SanDisk SSDs - and only a per-model database can tell them apart. So an
ATA SSD without the Device Statistics log, a drive that does not report itself
as solid-state (`media` is `ssd`, from the rotation rate in its IDENTIFY data),
and a drive read through the Windows WMI fallback report no wear (`-1`).

On Linux, ATA commands are only sent to disks on a libata port (a sysfs vendor
of `ATA`). USB sticks, card readers, USB-to-SATA bridges and SAS disks are
`unsupported` without being opened: some USB bridges hang or reset on an ATA
PASS-THROUGH. ATA counters are taken from the low 32 bits of the raw
value, which is where every vendor keeps the count.

#### Thresholds

| Option     | Default |
|------------|---------|
| `filter`   | `smart_state != 'unsupported'` |
| `warning`  | `failing_attributes > 0 or reallocated_sectors > 0 or pending_sectors > 0 or uncorrectable > 0 or reported_uncorrectable > 0 or media_errors > 0 or wear > 80` |
| `critical` | `predict_failure = 1` |

`predict_failure` is the drive's own verdict: an ATA *SMART RETURN STATUS* that
reports a threshold exceeded (or, when the status cannot be read, a pre-failure
attribute at or below its threshold), any NVMe critical warning bit, or WMI's
`PredictFailure`. `failing_attributes` counts every attribute at or below its
vendor threshold, including old-age ones (such as a too-hot airflow
temperature) that do not by themselves fail the drive.

One family is excepted. The SSDs Apple fitted to its Intel Macs (model `APPLE
SSD ...`) publish a threshold of 100 on attributes they do not flag, with a
value at or under it, so a healthy one would count several failing attributes
and not the same ones twice. Those attributes are listed with the threshold
the drive gave and are not counted; the two the drive does flag are. On these
drives attributes 174 and 175 are megabytes read and written, and are named
so.

`-w` and `-c` bound the temperature, the one value here with no vendor
threshold behind it: `check_smart -w 50 -c 60` warns above 50°C and goes
critical above 60°C, on top of the default conditions. Interface CRC errors
(`crc_errors`) are not in the defaults: they almost always point at a cable or
backplane and the counter never resets, so add them explicitly if wanted.

The `serial` keyword is available for templates and filters but is not part of
the default output.

**Jump to section:**

* [Sample Commands](#check_smart_samples)
* [Data sources and privileges](#check_smart_sources)
* [Command-line Arguments](#check_smart_options)
* [Filter keywords](#check_smart_filter_keys)


<a id="check_smart_samples"></a>
#### Sample Commands

The outputs for physical drives below were produced by the check over recorded
ATA attribute tables and an NVMe health log; the virtual-machine outputs are from
a live Linux VM.

**Default check:**

With the default thresholds the check is OK and lists each drive's verdict,
temperature and (for SSDs) wear:

```
check_smart
OK: /dev/sda (WDC WD40EFRX-68N32N0): PASSED, 31C, /dev/nvme0 (Samsung SSD 980 1TB): PASSED, 41C, 3% worn
```

A drive with remapped sectors warns, and a drive that predicts its own failure
is critical:

```
check_smart
WARNING: /dev/sda (WDC WD40EFRX-68N32N0): PASSED: 8 reallocated, 31C
```

```
check_smart
CRITICAL: /dev/sdb (ST4000DM004-2CV104): FAILED: Reallocated_Sector_Ct failing, 1800 reallocated, 8 pending, 38C
```

**Temperature bounds with `-w` / `-c`:**

`-w` and `-c` bound the temperature in °C and keep the rest of the default
conditions:

```
check_smart -w 50 -c 60 show-query
"filter=smart_state != 'unsupported'" "warning=temperature > 50 or failing_attributes > 0 or reallocated_sectors > 0 or pending_sectors > 0 or uncorrectable > 0 or reported_uncorrectable > 0 or media_errors > 0 or wear > 80" "critical=temperature > 60 or predict_failure = 1" ...
```

**Virtual machines:**

Virtual disks have no SMART and are filtered out by default, so a VM lands in
the empty state (`UNKNOWN`). Use `empty-state=ok` when the same check runs on
physical and virtual hosts, or `filter=none` to see every device:

```
check_smart
No drives with SMART data found

check_smart filter=none
OK: /dev/vda: SMART not supported (virtual disk), /dev/vdb: SMART not supported (virtual disk)
```

**An agent without the privileges to read SMART:**

The agent must run elevated (root on Linux, the LocalSystem service on Windows).
Otherwise it has checked nothing, so the result is UNKNOWN, names the drives and
why, and carries no performance data. A drive whose read fails reports the same
way:

```
check_smart
UNKNOWN: SMART data could not be read: /dev/sda (WDC WD40EFRX-68N32N0): permission denied on /dev/sda (run the agent as root or grant it CAP_SYS_RAWIO)
```

**NVMe endurance and spare capacity:**

```
check_smart "filter=protocol = 'nvme'" "warning=wear > 70 or available_spare < 20" "critical=predict_failure = 1 or available_spare <= available_spare_threshold" "detail-syntax=${name}: ${wear}% used, ${available_spare}% spare, ${data_written} written"
OK: /dev/nvme0 (Samsung SSD 980 1TB): 3% used, 100% spare, 2.521TB written
```

**Inspect the raw ATA attributes:**

```
check_smart "filter=protocol = 'ata'" "top-syntax=${list}" "detail-syntax=${drive}: ${attributes}"
/dev/sda: Raw_Read_Error_Rate=0, Reallocated_Sector_Ct=0, Power_On_Hours=28123, Power_Cycle_Count=321, Temperature_Celsius=193274839071, Current_Pending_Sector=0, Offline_Uncorrectable=0, UDMA_CRC_Error_Count=0
```

The raw value is the full 48-bit field; vendors pack other data into its upper
bytes. `Temperature_Celsius` above is `0x002D0014001F`: 31°C now, with the
minimum (20) and maximum (45) seen above it — smartctl shows it as
`31 (Min/Max 20/45)`. The derived keywords (`temperature`, `power_on_hours`,
...) read only the part that holds the value.



<a id="check_smart_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                                                                                                                                                                                               | Provides                                                                                                                                                                                                              | Privilege        | Requires                                                                                                                              | Notes   |
|----------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|------------------|---------------------------------------------------------------------------------------------------------------------------------------|---------|
| Windows  | `\\.\PhysicalDrive0` to `\\.\PhysicalDrive127` opened with no access rights, then `IOCTL_STORAGE_QUERY_PROPERTY` (`StorageDeviceProperty`)                                                                                                                           | the drive list, drive, model, serial, firmware, protocol (bus type)                                                                                                                                                   | none             |                                                                                                                                       | note 1  |
| Windows  | `SMART_RCV_DRIVE_DATA` (IDENTIFY, READ ATTRIBUTES, READ THRESHOLDS, and for an SSD SMART READ LOG of the Device Statistics log 04h) and `SMART_SEND_DRIVE_COMMAND` (RETURN STATUS) on a read/write handle to `\\.\PhysicalDriveN`                                    | SMART attributes, health, predict_failure, media and wear (SSD, from the Device Statistics log) of ATA/SATA drives (`source=ioctl`); also tried on USB, SAS, iSCSI and RAID buses, as some drivers pass SMART through | elevated         | a storage driver that passes SMART commands through (the inbox ATA/AHCI miniports do; many RAID and vendor drivers do not)            | note 2  |
| Windows  | `IOCTL_STORAGE_QUERY_PROPERTY` with an NVMe protocol-specific query (`StorageDeviceProtocolSpecificProperty`, then `StorageAdapterProtocolSpecificProperty`) for the SMART / Health Information log page, on a read/write handle to `\\.\PhysicalDriveN`             | health, predict_failure, critical_warning, temperature, wear, available_spare, media_errors and the other NVMe counters (`source=ioctl`)                                                                              | elevated         | Windows 10 / Windows Server 2016 or later (the inbox `stornvme.sys` answers the query)                                                | note 3  |
| Windows  | WMI `root\WMI` `MSStorageDriver_FailurePredictStatus`, `MSStorageDriver_FailurePredictData` and `MSStorageDriver_FailurePredictThresholds`, matched to drives through `root\cimv2` `Win32_DiskDrive` (`Index`, `PNPDeviceID`)                                        | health and predict_failure (`PredictFailure`) and the ATA attributes, for a non-NVMe drive the IOCTLs could not read (`source=wmi`); no wear, as there is no IDENTIFY data                                            | elevated         | Windows Management Instrumentation (`Winmgmt`) service<br>a storage driver that publishes the FailurePredict classes                  | note 4  |
| Linux    | `/sys/block/<dev>` (`device/vendor`, `device/model`, `device/rev`) and `/sys/class/nvme/<controller>` (`model`, `serial`, `firmware_rev`)                                                                                                                            | the drive list, drive, model, firmware, NVMe serial, protocol                                                                                                                                                         | none             |                                                                                                                                       | note 5  |
| Linux    | `SG_IO` with an ATA PASS-THROUGH(16) CDB (IDENTIFY DEVICE, SMART READ DATA, READ THRESHOLDS, RETURN STATUS, and for an SSD SMART READ LOG of the Device Statistics log 04h) on `/dev/sdX` and `/dev/hdX` whose sysfs vendor is `ATA`, opened `O_RDONLY | O_NONBLOCK` | SMART attributes, serial, model, firmware, media, wear (SSD), health and predict_failure of ATA/SATA drives (`source=sg_io`)                                                                                          | elevated         | a SATA/ATA drive on a libata port (USB, SAS and other SCSI devices are not probed)<br>the Device Statistics log, for `wear` on an SSD | note 6  |
| Linux    | `NVME_IOCTL_ADMIN_CMD`, Get Log Page 02h (SMART / Health Information), on `/dev/nvmeN` (or the namespace device `/dev/nvmeNnM` when the controller node is missing)                                                                                                  | health, predict_failure, critical_warning, temperature, wear, available_spare, media_errors and the other NVMe counters (`source=nvme_ioctl`)                                                                         | elevated         | a build with `<linux/nvme_ioctl.h>`                                                                                                   | note 7  |
| macOS    | IOKit registry: every `IOBlockStorageDriver` with a whole disk on it (`IOMedia`, `BSD Name`), and the `Device Characteristics` and `Protocol Characteristics` of its device                                                                                          | the drive list, drive, model, serial, firmware, protocol                                                                                                                                                              | none             |                                                                                                                                       | note 8  |
| macOS    | IOKit plug-in `IONVMeSMARTInterface` (`SMARTReadData`) of the driver that publishes `NVMe SMART Capable`                                                                                                                                                             | health, predict_failure, critical_warning, temperature, wear, available_spare, media_errors and the other NVMe counters (`source=iokit`)                                                                              | none             |                                                                                                                                       | note 9  |
| macOS    | IOKit plug-in `IOATASMARTInterface` (`GetATAIdentifyData`, `SMARTReadData`, `SMARTReadDataThresholds`, `SMARTReturnStatus`, and for an SSD `SMARTReadLogAtAddress` of the Device Statistics log 04h) of the driver that publishes `SMART Capable`                    | SMART attributes, serial, model, firmware, media, wear (SSD), health and predict_failure of ATA/SATA drives (`source=iokit`)                                                                                          | *not determined* | a SATA/ATA drive whose driver offers SMART (most USB enclosures do not)<br>the Device Statistics log, for `wear` on an SSD            | note 10 |

1. Read for every drive, so an unelevated agent still lists the drives it cannot read SMART from. Virtual, file-backed and Storage Spaces disks, and disks whose model names a hypervisor's emulated disk (`Msft Virtual Disk`, `Virtual HD`, `VMware`, `QEMU`, `VBOX`, Xen, virtio) whatever bus they sit on, stop here as `smart_state=unsupported` and are dropped by the default filter.
2. Opening the read/write handle needs an elevated agent; the service runs as LocalSystem. *Without it:* On an ATA/SATA or NVMe bus, access denied gives `smart_state=denied` "access denied opening \\.\PhysicalDriveN (the agent must run elevated)"; the check is then UNKNOWN without performance data. On any other bus a failed open is `unsupported`. A driver that refuses the command gives `unsupported` (or `error` on an ATA/SATA bus); the WMI fallback below is then tried.
3. The same read/write handle as the ATA path. NVMe drives get no WMI fallback. *Without it:* `smart_state=denied` (access denied) or `error` "NVMe health log query failed: &lt;error&gt;"; either makes the check UNKNOWN without performance data.
4. The fallback, queried once per check and only when some non-NVMe drive could not be read through the IOCTLs. The code treats `root\WMI` as answering only an elevated caller and skips any query that fails. *Without it:* The drive keeps the state the IOCTL path gave it (`denied`, `unsupported` or `error`), also when WMI has an instance for it but neither a status nor an attribute that decodes.
5. Loop, RAM, device-mapper, md, optical, MMC and other pseudo devices, and devices without a `device` link, are skipped. `vd*` / `xvd*` disks, and `sd*` / `hd*` disks whose vendor and model name a hypervisor's emulated disk (`QEMU HARDDISK`, `VMware`, `Msft Virtual Disk`, `VBOX`, ...), are reported as `smart_state=unsupported` ("virtual disk") and dropped by the default filter. An NVMe namespace is mapped to its controller through its `device` link, which under native multipath leads to `nvme-subsysN` and its controllers.
6. Needs `CAP_SYS_RAWIO` for the ATA pass-through and read access to the device node, which in practice means running the agent as root. *Without it:* `smart_state=denied` "permission denied on /dev/sdX (run the agent as root or grant it CAP_SYS_RAWIO)", which makes the check UNKNOWN without performance data. A disk whose vendor is not `ATA` is `unsupported` ("not an ATA disk") without being opened. An SSD without the Device Statistics log reports `wear` -1.
7. Needs `CAP_SYS_ADMIN` for the NVMe admin command, which in practice means running the agent as root. *Without it:* `smart_state=denied` "permission denied on /dev/nvmeN (run the agent as root or grant it CAP_SYS_ADMIN)", which makes the check UNKNOWN without performance data. A build without the header reports every NVMe drive as `unsupported` ("built without NVMe ioctl support").
8. A drive has SMART when its driver, or an entry above it, publishes `NVMe SMART Capable` or `SMART Capable`. A disk attached by a `Virtual Interface` (a mounted disk image) or on a virtio device (a virtual Mac) is `smart_state=unsupported` ("virtual disk"), and so is any disk whose driver publishes neither property; nothing is sent to those, and the default filter drops them.
9. *Without it:* An open or a read the system refuses gives `smart_state=denied`, any other failure (or a page of zeros) `error`; either makes the check UNKNOWN without performance data.
10. *Without it:* As for NVMe. An SSD without the Device Statistics log reports `wear` -1.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_smart_options"></a>
#### Command-line Arguments

        
        
| Option              | Default Value | Description                                                                                                                                                                                                                                                                                                |
|---------------------|---------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| [w](#check_smart_w) |               | Short form of warning: -w N is the same as warning="temperature > N or failing_attributes > 0 or reallocated_sectors > 0 or pending_sectors > 0 or uncorrectable > 0 or reported_uncorrectable > 0 or media_errors > 0 or wear > 80": the default warning with its bound moved, the other conditions stay. |
| [c](#check_smart_c) |               | Short form of critical: -c N is the same as critical="temperature > N or predict_failure = 1": the default critical with its bound moved, the other conditions stay.                                                                                                                                       |



<h5 id="check_smart_w">w:</h5>

Short form of warning: -w N is the same as warning="temperature > N or failing_attributes > 0 or reallocated_sectors > 0 or pending_sectors > 0 or uncorrectable > 0 or reported_uncorrectable > 0 or media_errors > 0 or wear > 80": the default warning with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.


<h5 id="check_smart_c">c:</h5>

Short form of critical: -c N is the same as critical="temperature > N or predict_failure = 1": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.



**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                      | Default Value                                                                                                                                                |
|-------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------|
| <a id="check_smart_filter"></a>[filter](../common-options.md#filter)                                        | smart_state != 'unsupported'                                                                                                                                 |
| <a id="check_smart_warning"></a>[warning](../common-options.md#warning)                                     | failing_attributes > 0 or reallocated_sectors > 0 or pending_sectors > 0 or uncorrectable > 0 or reported_uncorrectable > 0 or media_errors > 0 or wear > 80 |
| <a id="check_smart_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                                                                                              |
| <a id="check_smart_critical"></a>[critical](../common-options.md#critical)                                  | predict_failure = 1                                                                                                                                          |
| <a id="check_smart_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                                                                                              |
| <a id="check_smart_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                                                                                              |
| <a id="check_smart_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                                                                                        |
| <a id="check_smart_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                                                                                        |
| <a id="check_smart_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                                                                                                      |
| <a id="check_smart_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                                                                                              |
| <a id="check_smart_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                                                                                        |
| <a id="check_smart_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                                                                                            |
| <a id="check_smart_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                                                                                                                                   |
| <a id="check_smart_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(list)                                                                                                                                           |
| <a id="check_smart_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No drives with SMART data found                                                                                                                              |
| <a id="check_smart_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name}: ${summary}                                                                                                                                          |
| <a id="check_smart_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${drive}                                                                                                                                                     |
| <a id="check_smart_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                                                                                        |
| <a id="check_smart_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                                                                                              |
| <a id="check_smart_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                                                                                              |
| <a id="check_smart_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                                                                                           |
| <a id="check_smart_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                                                                                              |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_smart_filter_keys"></a>
#### Filter keywords

=== "Windows / Linux"

    | Option                    | Description                                                                                                                                                                                                                       |
    |---------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | attributes                | Every ATA attribute the drive reports, as name=raw pairs                                                                                                                                                                          |
    | available_spare           | NVMe available spare capacity in percent; -1 when not reported                                                                                                                                                                    |
    | available_spare_threshold | NVMe available spare threshold in percent, below which the drive raises a critical warning; -1 when not reported                                                                                                                  |
    | crc_errors                | Interface CRC errors (ATA 199) - usually a cable or backplane, not the drive; 0 when not kept                                                                                                                                     |
    | critical_warning          | NVMe critical warning bit field (0 = none): 1 spare, 2 temperature, 4 reliability, 8 read-only, 16 backup, 32 PMR                                                                                                                 |
    | critical_warning_text     | The NVMe critical warning bits spelled out (available spare below threshold, temperature out of range, ...)                                                                                                                       |
    | data_read                 | Bytes read by the host over the drive's life (NVMe); -1 when not reported                                                                                                                                                         |
    | data_written              | Bytes written by the host over the drive's life (NVMe); -1 when not reported                                                                                                                                                      |
    | drive                     | Device the drive was read through (\\.\PhysicalDrive0, /dev/sda, /dev/nvme0, /dev/disk0)                                                                                                                                          |
    | error_log_entries         | NVMe error information log entries over the drive's life; 0 when not kept                                                                                                                                                         |
    | failing_attributes        | Number of ATA attributes at or below their vendor threshold                                                                                                                                                                       |
    | failing_list              | Names of the ATA attributes whose normalised value is at or below the vendor threshold (smartctl's FAILING_NOW)                                                                                                                   |
    | firmware                  | Drive firmware revision                                                                                                                                                                                                           |
    | health                    | The drive's own verdict: PASSED, FAILED or UNKNOWN (ATA SMART RETURN STATUS, any NVMe critical warning, or WMI PredictFailure)                                                                                                    |
    | media                     | ssd, hdd or unknown: the drive's reported rotation rate (ATA IDENTIFY word 217); every NVMe drive is ssd                                                                                                                          |
    | media_errors              | NVMe unrecovered data integrity errors; 0 when not kept                                                                                                                                                                           |
    | model                     | Drive model as the drive reports it                                                                                                                                                                                               |
    | name                      | The device followed by the model in parentheses, or the device alone when the model is unknown                                                                                                                                    |
    | pending_sectors           | Unstable sectors waiting to be remapped (ATA 197); 0 when not kept                                                                                                                                                                |
    | power_cycles              | Power cycle count (ATA 12, NVMe); -1 when not reported                                                                                                                                                                            |
    | power_on_hours            | Power-on hours (ATA 9, NVMe); -1 when not reported                                                                                                                                                                                |
    | predict_failure           | True when the drive predicts its own failure (health is FAILED)                                                                                                                                                                   |
    | protocol                  | How the drive is attached: ata (ATA/SATA), nvme, scsi (SAS and other SCSI disks), virtual or unknown                                                                                                                              |
    | reallocated_sectors       | Sectors remapped to spare area after a failure (ATA 5); 0 when not kept                                                                                                                                                           |
    | reallocation_events       | Remap operations performed (ATA 196); 0 when not kept                                                                                                                                                                             |
    | reported_uncorrectable    | Errors that could not be recovered with ECC (ATA 187); 0 when not kept                                                                                                                                                            |
    | serial                    | Drive serial number                                                                                                                                                                                                               |
    | smart_error               | Why SMART data could not be read; empty when smart_state is available                                                                                                                                                             |
    | smart_state               | Whether SMART data could be read: available, unsupported (the device has no SMART, e.g. a virtual or RAID volume), denied (insufficient privileges) or error                                                                      |
    | source                    | Where the SMART data was read from: ioctl or wmi on Windows, sg_io or nvme_ioctl on Linux, iokit on macOS; empty when nothing was read                                                                                            |
    | summary                   | One-line description: the verdict, any problems, temperature and wear ("PASSED, 34C, 3% worn")                                                                                                                                    |
    | temperature               | Drive temperature in degrees Celsius (ATA 194/190, NVMe composite); -1 when not reported                                                                                                                                          |
    | uncorrectable             | Sectors the offline scan could not read (ATA 198); 0 when not kept                                                                                                                                                                |
    | unsafe_shutdowns          | NVMe unsafe shutdowns (power lost before the drive was told); 0 when not kept                                                                                                                                                     |
    | wear                      | Percent of the rated write endurance used (may exceed 100): NVMe percentage used, or for an ATA SSD the Percentage Used Endurance Indicator of its Device Statistics log; -1 when not reported, and always -1 unless media is ssd |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

=== "macOS"

    | Option                    | Description                                                                                                                                                                                                                       |
    |---------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | attributes                | Every ATA attribute the drive reports, as name=raw pairs                                                                                                                                                                          |
    | available_spare           | NVMe available spare capacity in percent; -1 when not reported                                                                                                                                                                    |
    | available_spare_threshold | NVMe available spare threshold in percent, below which the drive raises a critical warning; -1 when not reported                                                                                                                  |
    | crc_errors                | Interface CRC errors (ATA 199) - usually a cable or backplane, not the drive; 0 when not kept                                                                                                                                     |
    | critical_warning          | NVMe critical warning bit field (0 = none): 1 spare, 2 temperature, 4 reliability, 8 read-only, 16 backup, 32 PMR                                                                                                                 |
    | critical_warning_text     | The NVMe critical warning bits spelled out (available spare below threshold, temperature out of range, ...)                                                                                                                       |
    | data_read                 | Bytes read by the host over the drive's life (NVMe); -1 when not reported                                                                                                                                                         |
    | data_written              | Bytes written by the host over the drive's life (NVMe); -1 when not reported                                                                                                                                                      |
    | drive                     | Device the drive was read through (\\.\PhysicalDrive0, /dev/sda, /dev/nvme0)                                                                                                                                                      |
    | error_log_entries         | NVMe error information log entries over the drive's life; 0 when not kept                                                                                                                                                         |
    | failing_attributes        | Number of ATA attributes at or below their vendor threshold                                                                                                                                                                       |
    | failing_list              | Names of the ATA attributes whose normalised value is at or below the vendor threshold (smartctl's FAILING_NOW)                                                                                                                   |
    | firmware                  | Drive firmware revision                                                                                                                                                                                                           |
    | health                    | The drive's own verdict: PASSED, FAILED or UNKNOWN (ATA SMART RETURN STATUS, any NVMe critical warning, or WMI PredictFailure)                                                                                                    |
    | media                     | ssd, hdd or unknown: the drive's reported rotation rate (ATA IDENTIFY word 217); every NVMe drive is ssd                                                                                                                          |
    | media_errors              | NVMe unrecovered data integrity errors; 0 when not kept                                                                                                                                                                           |
    | model                     | Drive model as the drive reports it                                                                                                                                                                                               |
    | name                      | The device followed by the model in parentheses, or the device alone when the model is unknown                                                                                                                                    |
    | pending_sectors           | Unstable sectors waiting to be remapped (ATA 197); 0 when not kept                                                                                                                                                                |
    | power_cycles              | Power cycle count (ATA 12, NVMe); -1 when not reported                                                                                                                                                                            |
    | power_on_hours            | Power-on hours (ATA 9, NVMe); -1 when not reported                                                                                                                                                                                |
    | predict_failure           | True when the drive predicts its own failure (health is FAILED)                                                                                                                                                                   |
    | protocol                  | How the drive is attached: ata (ATA/SATA), nvme, scsi (SAS and other SCSI disks), virtual or unknown                                                                                                                              |
    | reallocated_sectors       | Sectors remapped to spare area after a failure (ATA 5); 0 when not kept                                                                                                                                                           |
    | reallocation_events       | Remap operations performed (ATA 196); 0 when not kept                                                                                                                                                                             |
    | reported_uncorrectable    | Errors that could not be recovered with ECC (ATA 187); 0 when not kept                                                                                                                                                            |
    | serial                    | Drive serial number                                                                                                                                                                                                               |
    | smart_error               | Why SMART data could not be read; empty when smart_state is available                                                                                                                                                             |
    | smart_state               | Whether SMART data could be read: available, unsupported (the device has no SMART, e.g. a virtual or RAID volume), denied (insufficient privileges) or error                                                                      |
    | source                    | Where the SMART data was read from: ioctl or wmi on Windows, sg_io or nvme_ioctl on Linux; empty when nothing was read                                                                                                            |
    | summary                   | One-line description: the verdict, any problems, temperature and wear ("PASSED, 34C, 3% worn")                                                                                                                                    |
    | temperature               | Drive temperature in degrees Celsius (ATA 194/190, NVMe composite); -1 when not reported                                                                                                                                          |
    | uncorrectable             | Sectors the offline scan could not read (ATA 198); 0 when not kept                                                                                                                                                                |
    | unsafe_shutdowns          | NVMe unsafe shutdowns (power lost before the drive was told); 0 when not kept                                                                                                                                                     |
    | wear                      | Percent of the rated write endurance used (may exceed 100): NVMe percentage used, or for an ATA SSD the Percentage Used Endurance Indicator of its Device Statistics log; -1 when not reported, and always -1 unless media is ssd |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_smb_client

*Available on Windows only.*

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check the SMB client side of remote shares: read/write latency, credit stalls and queued requests per share, from the SMB Client Shares performance counters. Windows only.

#### About `check_smb_client`

`check_smb_client` looks at SMB from the **client** side: one row per remote
share this host has open (`\\server\share`), read from the Windows
`SMB Client Shares` performance counter set (Windows 8 / Windows Server 2012
and later). It is the view an application server has of the file server or
Scale-Out File Server its data lives on. When a SQL Server database, a
Hyper-V VM or an IIS content directory sits on a share, a slow storage path
shows up here and nowhere else: the local disk counters `check_disk_io` reads
only cover local volumes.

The counter set is sampled twice, one second apart, so each run takes about a
second and the latencies and rates cover that second.

#### What the defaults alert on

| Condition                         | Status   |
|-----------------------------------|----------|
| `latency > 25` (ms)               | WARNING  |
| `credit_stalls > 0`               | WARNING  |
| `latency > 50` (ms)               | CRITICAL |
| no share open (the empty state)   | OK       |

- `latency` is the slower of `read_latency` and `write_latency`, so a
  read-mostly workload does not hide slow writes in the average
  (`total_latency`, the counter's own average over both, is there too).
- A **credit stall** is a request that had to wait because the server has not
  granted the client enough SMB credits for the load. A healthy share has
  none; a share that keeps stalling waits on the server whatever the network
  and the disks behind it do.
- `-w`/`-c` bound `latency`: `-w 10 -c 30` is `warning=latency > 10 or
  credit_stalls > 0`, `critical=latency > 30`.
- A share with no reads (or writes) in the sample reports a latency of 0, so
  an idle share never alerts on latency.

#### `IPC$` is left out

The default filter is `ipc = 0`. `IPC$` carries named pipes - RPC to a domain
controller, DFS referrals, the print spooler - and a pipe read waits until the
server has something to say, so its "latency" is not storage latency. Use
`filter=none` (or a filter of your own) to see it anyway.

#### Instance names

`server` is the name the client used to reach the share: a host name, an FQDN
or an address. A DFS path shows up under the server and share it resolved to,
not under the namespace. The performance data is labelled `server/share`.

#### Other platforms

The counter set is a Windows one. Elsewhere the check returns UNKNOWN
(`... is only available on Windows`) rather than an empty, healthy set.

**Jump to section:**

* [Sample Commands](#check_smb_client_samples)
* [Data sources and privileges](#check_smb_client_sources)
* [Command-line Arguments](#check_smb_client_options)
* [Filter keywords](#check_smb_client_filter_keys)


<a id="check_smb_client_samples"></a>
#### Sample Commands

**Default check:**

One share on a Scale-Out File Server is slow and the client is waiting for
credits; the share on `fs01` is healthy. `IPC$` (named pipes to the domain
controller) is left out by the default filter.

```
check_smb_client
WARNING: \\fs01\data: read 4.1ms, write 6.2ms, 0 credit stalls/s, queue 0, \\sofs01\VMs: read 31.2ms, write 18.7ms, 2 credit stalls/s, queue 7|'fs01/data_credit_stalls'=0;0 'fs01/data_latency'=6.2ms;25;50 'fs01/data_queue_length'=0 'fs01/data_read_latency'=4.1ms 'fs01/data_write_latency'=6.2ms 'sofs01/VMs_credit_stalls'=2;0 'sofs01/VMs_latency'=31.2ms;25;50 'sofs01/VMs_queue_length'=7 'sofs01/VMs_read_latency'=31.2ms 'sofs01/VMs_write_latency'=18.7ms
```

**Short thresholds:**

`-w` and `-c` bound `latency` (the slower of read and write, in
milliseconds); the warning keeps its credit-stall condition.

```
check_smb_client -w 10 -c 30
CRITICAL: \\fs01\data: read 4.1ms, write 6.2ms, 0 credit stalls/s, queue 0, \\sofs01\VMs: read 31.2ms, write 18.7ms, 2 credit stalls/s, queue 7|'fs01/data_credit_stalls'=0;0 'fs01/data_latency'=6.2ms;10;30 ...
```

**Credit stalls on one file server only:**

```
check_smb_client "filter=server = 'sofs01'" "warning=credit_stalls > 0" "critical=credit_stalls > 10" "detail-syntax=${share}: ${credit_stalls} stalls/s, ${queue_length} queued"
WARNING: VMs: 2 stalls/s, 7 queued|'sofs01/VMs_credit_stalls'=2;0;10 'sofs01/VMs_queue_length'=7 'sofs01/VMs_read_latency'=31.2ms 'sofs01/VMs_write_latency'=18.7ms
```

**A host that must always have its share open:**

SMB sessions close when they go idle, so by default no open share is OK. An
application server that should never be without its data share can make the
empty state an alert:

```
check_smb_client "filter=server = 'fs01' and share = 'data'" empty-state=critical
CRITICAL: No SMB client shares in use|
```



<a id="check_smb_client_sources"></a>
#### Data sources and privileges

| Platform | Source                                                              | Provides                                                      | Privilege        | Requires                                 | Notes  |
|----------|---------------------------------------------------------------------|---------------------------------------------------------------|------------------|------------------------------------------|--------|
| Windows  | PDH counter set `SMB Client Shares`, sampled twice one second apart | per-share latency, credit stalls, queue length, request rates | *not determined* | Windows 8 / Windows Server 2012 or later | note 1 |

1. *Without it:* UNKNOWN: "The SMB Client Shares performance counters are not available - they need Windows 8 / Windows Server 2012 or later (...)"

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_smb_client_options"></a>
#### Command-line Arguments

        
        
| Option                   | Default Value | Description                                                                                                                                                 |
|--------------------------|---------------|-------------------------------------------------------------------------------------------------------------------------------------------------------------|
| [w](#check_smb_client_w) | 25            | Short form of warning: -w N is the same as warning="latency > N or credit_stalls > 0": the default warning with its bound moved, the other conditions stay. |
| [c](#check_smb_client_c) | 50            | Short form of critical: -c N is the same as critical="latency > N" and replaces the default critical.                                                       |



<h5 id="check_smb_client_w">w:</h5>

Short form of warning: -w N is the same as warning="latency > N or credit_stalls > 0": the default warning with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `25`

<h5 id="check_smb_client_c">c:</h5>

Short form of critical: -c N is the same as critical="latency > N" and replaces the default critical.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `50`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                           | Default Value                                                                                                      |
|------------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------------------------------------------------------------|
| <a id="check_smb_client_filter"></a>[filter](../common-options.md#filter)                                        | ipc = 0                                                                                                            |
| <a id="check_smb_client_warning"></a>[warning](../common-options.md#warning)                                     | latency > 25 or credit_stalls > 0                                                                                  |
| <a id="check_smb_client_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                                                    |
| <a id="check_smb_client_critical"></a>[critical](../common-options.md#critical)                                  | latency > 50                                                                                                       |
| <a id="check_smb_client_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                                                    |
| <a id="check_smb_client_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                                                    |
| <a id="check_smb_client_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                                              |
| <a id="check_smb_client_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                                              |
| <a id="check_smb_client_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                                                                                                 |
| <a id="check_smb_client_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                                                    |
| <a id="check_smb_client_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                                              |
| <a id="check_smb_client_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                                                  |
| <a id="check_smb_client_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                                                 |
| <a id="check_smb_client_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                                                                                                                    |
| <a id="check_smb_client_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No SMB client shares in use                                                                             |
| <a id="check_smb_client_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name}: read ${read_latency}ms, write ${write_latency}ms, ${credit_stalls} credit stalls/s, queue ${queue_length} |
| <a id="check_smb_client_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${server}/${share}                                                                                                 |
| <a id="check_smb_client_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                                              |
| <a id="check_smb_client_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                                                    |
| <a id="check_smb_client_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                                                    |
| <a id="check_smb_client_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                                                 |
| <a id="check_smb_client_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                                                    |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_smb_client_filter_keys"></a>
#### Filter keywords

| Option              | Description                                                                                                                                                                                                                                     |
|---------------------|-------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| avg_queue_length    | Average number of read and write requests outstanding on the share over the sample (counter 'Avg. Data Queue Length')                                                                                                                           |
| convert_bytes()     | Convert a byte count to a specific unit and return the numeric value (1024-based). Useful in thresholds.                                                                                                                                        |
| credit_stalls       | Requests per second that had to wait because the client ran out of SMB credits (counter 'Credit Stalls/sec'): the server is granting fewer credits than the load needs, which delays I/O whatever the network and the disks behind the share do |
| format_bytes()      | Format a number as a human-readable byte string.                                                                                                                                                                                                |
| format_number()     | Render a number with a fixed number of decimals, using the check's decimal and thousands separators.                                                                                                                                            |
| ipc                 | 1 for the IPC$ share, which carries named pipes (RPC, DFS referrals) rather than file data: a pipe read waits until the server has something to say, so its latency is not storage latency. Left out by the default filter                      |
| latency             | The slower of read_latency and write_latency, in milliseconds                                                                                                                                                                                   |
| metadata_per_sec    | Metadata requests (opens, closes, directory and attribute queries) per second (counter 'Metadata Requests/sec')                                                                                                                                 |
| name                | The share as the counter set names it: \\server\share                                                                                                                                                                                           |
| queue_length        | Read and write requests outstanding on the share right now (counter 'Current Data Queue Length')                                                                                                                                                |
| read_bytes_per_sec  | Bytes read from the share per second                                                                                                                                                                                                            |
| read_latency        | Average time one read from the share took, in milliseconds (counter 'Avg. sec/Read', sampled over one second; 0 when nothing was read)                                                                                                          |
| reads_per_sec       | Read requests per second (counter 'Read Requests/sec')                                                                                                                                                                                          |
| scale()             | Divide a value by a divisor. Useful for arbitrary unit conversions (e.g. decimal Mbps with scale(value, 1000000)).                                                                                                                              |
| server              | The file server, as the client addressed it (a host name, an FQDN or an address; a DFS path resolves to the server behind it)                                                                                                                   |
| share               | The share name on the server                                                                                                                                                                                                                    |
| total_latency       | Average time one read or write took, in milliseconds (counter 'Avg. sec/Data Request')                                                                                                                                                          |
| write_bytes_per_sec | Bytes written to the share per second                                                                                                                                                                                                           |
| write_latency       | Average time one write to the share took, in milliseconds (counter 'Avg. sec/Write'; 0 when nothing was written)                                                                                                                                |
| writes_per_sec      | Write requests per second (counter 'Write Requests/sec')                                                                                                                                                                                        |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_storagepool

*Available on Windows only.*

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check Storage Spaces pool health and capacity. Windows only.

Checks the health and capacity of Windows Storage Spaces pools, read from
`MSFT_StoragePool` in the `root\Microsoft\Windows\Storage` WMI namespace. The
primordial pool (the reservoir of unpooled physical disks) is excluded, so only
real Storage Spaces are reported.

The capacity keywords (`capacity`, `used`, `free`, `free_pct`, `used_pct`) are
emitted as performance data when used in thresholds.

Defaults: WARNING on `Warning` health or `< 20%` free; CRITICAL on `Unhealthy`
health or `< 10%` free. If the Storage namespace/class is unavailable (no Storage
Spaces, older Windows) the check reports no pools and returns OK — it never fails
just because the feature is absent. This is a natural companion to the
physical-disk device state exposed by `check_disk_health`.

**Jump to section:**

* [Sample Commands](#check_storagepool_samples)
* [Data sources and privileges](#check_storagepool_sources)
* [Command-line Arguments](#check_storagepool_options)
* [Filter keywords](#check_storagepool_filter_keys)


<a id="check_storagepool_samples"></a>
#### Sample Commands

**Check Storage Spaces pool health and capacity (Windows):**

```
check_storagepool
OK: All storage pools are healthy.
'Pool1 free_pct'=64%;20;10 'Pool1 capacity'=8.0T;; 'Pool1 used'=2.9T;;
```

By default the check is WARNING when a pool reports `Warning` health or drops
below 20% free, and CRITICAL when a pool is `Unhealthy` or below 10% free. A
system with no Storage Spaces pools returns OK.

**Alert only on pool health, ignoring capacity:**

```
check_storagepool "warn=health_status = 'Warning'" "crit=health_status = 'Unhealthy' or is_readonly = 1" "detail-syntax=${name}: ${health_status} (${operational_status})"
CRITICAL: Data: Unhealthy (Unhealthy)
```

Keywords: `name`, `health_status` (Healthy/Warning/Unhealthy/Unknown),
`operational_status`, `capacity`, `used`, `free`, `free_pct`, `used_pct`,
`is_readonly`.



<a id="check_storagepool_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                               | Provides                                                    | Privilege        | Requires                                                                                                                               | Notes  |
|----------|--------------------------------------------------------------------------------------|-------------------------------------------------------------|------------------|----------------------------------------------------------------------------------------------------------------------------------------|--------|
| Windows  | WMI `MSFT_StoragePool` where `IsPrimordial=FALSE` (`root\Microsoft\Windows\Storage`) | name, health, capacity, used, read-only, operational status | *not determined* | Windows Management Instrumentation (`Winmgmt`) service<br>Storage Management WMI provider (`root\Microsoft\Windows\Storage` namespace) | note 1 |

1. *Without it:* WMI errors are swallowed: no pools are reported and the check returns its empty state (OK).

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_storagepool_options"></a>
#### Command-line Arguments

        
        
| Option                    | Default Value | Description                                                                                                                                                               |
|---------------------------|---------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| [w](#check_storagepool_w) | 20            | Short form of warning: -w N is the same as warning="health_status = 'Warning' or free_pct < N": the default warning with its bound moved, the other conditions stay.      |
| [c](#check_storagepool_c) | 10            | Short form of critical: -c N is the same as critical="health_status = 'Unhealthy' or free_pct < N": the default critical with its bound moved, the other conditions stay. |



<h5 id="check_storagepool_w">w:</h5>

Short form of warning: -w N is the same as warning="health_status = 'Warning' or free_pct < N": the default warning with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `20`

<h5 id="check_storagepool_c">c:</h5>

Short form of critical: -c N is the same as critical="health_status = 'Unhealthy' or free_pct < N": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `10`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                            | Default Value                                       |
|-------------------------------------------------------------------------------------------------------------------|-----------------------------------------------------|
| <a id="check_storagepool_filter"></a>[filter](../common-options.md#filter)                                        |                                                     |
| <a id="check_storagepool_warning"></a>[warning](../common-options.md#warning)                                     | health_status = 'Warning' or free_pct < 20          |
| <a id="check_storagepool_warn"></a>[warn](../common-options.md#warn)                                              |                                                     |
| <a id="check_storagepool_critical"></a>[critical](../common-options.md#critical)                                  | health_status = 'Unhealthy' or free_pct < 10        |
| <a id="check_storagepool_crit"></a>[crit](../common-options.md#crit)                                              |                                                     |
| <a id="check_storagepool_ok"></a>[ok](../common-options.md#ok)                                                    |                                                     |
| <a id="check_storagepool_debug"></a>[debug](../common-options.md#debug)                                           | false                                               |
| <a id="check_storagepool_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                               |
| <a id="check_storagepool_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                                  |
| <a id="check_storagepool_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                     |
| <a id="check_storagepool_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                               |
| <a id="check_storagepool_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                   |
| <a id="check_storagepool_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                  |
| <a id="check_storagepool_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All storage pools are healthy.           |
| <a id="check_storagepool_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No storage pools found                   |
| <a id="check_storagepool_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name}: ${health_status}, ${used}/${capacity} used |
| <a id="check_storagepool_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                                             |
| <a id="check_storagepool_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                               |
| <a id="check_storagepool_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                     |
| <a id="check_storagepool_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                     |
| <a id="check_storagepool_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                  |
| <a id="check_storagepool_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                     |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_storagepool_filter_keys"></a>
#### Filter keywords

| Option             | Description                                                                                                        |
|--------------------|--------------------------------------------------------------------------------------------------------------------|
| capacity           | Total pool capacity in bytes (takes units, e.g. free < 500G)                                                       |
| convert_bytes()    | Convert a byte count to a specific unit and return the numeric value (1024-based). Useful in thresholds.           |
| format_bytes()     | Format a number as a human-readable byte string.                                                                   |
| format_number()    | Render a number with a fixed number of decimals, using the check's decimal and thousands separators.               |
| free               | Unallocated (free) pool space in bytes (takes units, e.g. free < 500G)                                             |
| free_pct           | Percentage of free pool space                                                                                      |
| health_status      | Pool health: Healthy, Warning, Unhealthy or Unknown                                                                |
| is_readonly        | 1 if the pool is read-only                                                                                         |
| name               | Storage pool friendly name                                                                                         |
| operational_status | Pool operational status, synthesised single value: OK, ReadOnly, or the health string                              |
| scale()            | Divide a value by a divisor. Useful for arbitrary unit conversions (e.g. decimal Mbps with scale(value, 1000000)). |
| used               | Allocated (used) pool space in bytes (takes units, e.g. free < 500G)                                               |
| used_pct           | Percentage of used pool space                                                                                      |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_uncpath

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check free space on a UNC path (server share), with optional alternate credentials.

Checks free space on a UNC path (`\\server\share`), optionally authenticating
with alternate credentials. This fills a gap `check_drivesize` cannot: it only
sees OS-mounted drives and cannot take an arbitrary UNC path or supply
credentials.

The space keywords (`size`, `free`, `used`, `user_free`, `free_pct`,
`used_pct`) are emitted as performance data when used in thresholds.

Options: `path=` (repeatable), `user=`, `password=`. Defaults mirror
`check_drivesize` (`used_pct > 80` warning, `> 90` critical). On Windows the free
space comes from `GetDiskFreeSpaceEx`, with an optional `WNetAddConnection2` for
alternate credentials that is disconnected after the query. On non-Windows the
path must already be mounted (alternate-credential UNC access is Windows-only).

**Jump to section:**

* [Sample Commands](#check_uncpath_samples)
* [Data sources and privileges](#check_uncpath_sources)
* [Command-line Arguments](#check_uncpath_options)
* [Filter keywords](#check_uncpath_filter_keys)


<a id="check_uncpath_samples"></a>
#### Sample Commands

**Check free space on a UNC path:**

```
check_uncpath path=\\fileserver\data "crit=used_pct > 90"
OK: \\fileserver\data: 1.2T/2.0T used (800G free)
'\\fileserver\data used_pct'=60%;80;90 '\\fileserver\data free'=800G;;
```

Unlike `check_drivesize` (which only sees OS-mounted drives), `check_uncpath`
takes an arbitrary `\\server\share` and reports quota-aware free space.

**With alternate credentials (Windows):**

```
check_uncpath path=\\fileserver\backups user=DOMAIN\svc password=secret "crit=free < 100g"
OK: \\fileserver\backups: 400G/2.0T used (1.6T free)
```

`user`/`password` map to a temporary `WNetAddConnection2` before the query and
are disconnected afterwards. `user_free` reports the free space available to the
querying account (honouring per-user quotas) as distinct from the share's total
`free`.

**Multiple paths:**

```
check_uncpath path=\\a\share path=\\b\share "crit=free_pct < 10" "top-syntax=${status}: ${problem_list}"
```



<a id="check_uncpath_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                         | Provides                                                      | Privilege        | Requires                                         | Notes  |
|----------|--------------------------------------------------------------------------------|---------------------------------------------------------------|------------------|--------------------------------------------------|--------|
| Windows  | `GetDiskFreeSpaceEx` on the UNC path                                           | size, free, used, user_free and their percentages             | conditional      | Network reachability of the file server over SMB | note 1 |
| Windows  | `WNetAddConnection2` / `WNetCancelConnection2` (only with `user=`/`password=`) | alternate-credential connection for the duration of the query | *not determined* |                                                  | note 2 |
| Linux    | `statvfs` on an already-mounted path                                           | size, free, used, user_free and their percentages             | none             |                                                  | note 3 |
| macOS    | `statfs` on an already-mounted path                                            | size, free, used, user_free and their percentages             | none             |                                                  | note 3 |

1. Without `user=` the share is opened as the agent's account (LocalSystem reaches the network as the computer account), which needs access to the share. *Without it:* "Failed to query &lt;path&gt;: &lt;error&gt;"
2. *Without it:* "Failed to connect to &lt;path&gt; as &lt;user&gt;: &lt;error&gt;"
3. `user=`/`password=` are ignored; the share must already be mounted. *Without it:* "Failed to statvfs &lt;path&gt; (UNC credential access is Windows-only)"

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_uncpath_options"></a>
#### Command-line Arguments

<a id="check_uncpath_path"></a>
<a id="check_uncpath_user"></a>
<a id="check_uncpath_password"></a>

        
        
        
        
        
| Option                | Default Value | Description                                                                                            |
|-----------------------|---------------|--------------------------------------------------------------------------------------------------------|
| path                  |               | The UNC path(s) to check, e.g. \\server\share. Repeat for multiple.                                    |
| user                  |               | Optional user name for alternate credentials (Windows).                                                |
| password              |               | Optional password for alternate credentials (Windows).                                                 |
| [w](#check_uncpath_w) | 20            | Short form of warning: -w N is the same as warning="free_pct < N" and replaces the default warning.    |
| [c](#check_uncpath_c) | 10            | Short form of critical: -c N is the same as critical="free_pct < N" and replaces the default critical. |



<h5 id="check_uncpath_w">w:</h5>

Short form of warning: -w N is the same as warning="free_pct < N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `20`

<h5 id="check_uncpath_c">c:</h5>

Short form of critical: -c N is the same as critical="free_pct < N" and replaces the default critical.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `10`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                        | Default Value                                |
|---------------------------------------------------------------------------------------------------------------|----------------------------------------------|
| <a id="check_uncpath_filter"></a>[filter](../common-options.md#filter)                                        |                                              |
| <a id="check_uncpath_warning"></a>[warning](../common-options.md#warning)                                     | used_pct > 80                                |
| <a id="check_uncpath_warn"></a>[warn](../common-options.md#warn)                                              |                                              |
| <a id="check_uncpath_critical"></a>[critical](../common-options.md#critical)                                  | used_pct > 90                                |
| <a id="check_uncpath_crit"></a>[crit](../common-options.md#crit)                                              |                                              |
| <a id="check_uncpath_ok"></a>[ok](../common-options.md#ok)                                                    |                                              |
| <a id="check_uncpath_debug"></a>[debug](../common-options.md#debug)                                           | false                                        |
| <a id="check_uncpath_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                        |
| <a id="check_uncpath_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                      |
| <a id="check_uncpath_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                              |
| <a id="check_uncpath_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                        |
| <a id="check_uncpath_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                            |
| <a id="check_uncpath_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                           |
| <a id="check_uncpath_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All UNC paths are ok.             |
| <a id="check_uncpath_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No paths checked                  |
| <a id="check_uncpath_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${path}: ${used}/${size} used (${free} free) |
| <a id="check_uncpath_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${path}                                      |
| <a id="check_uncpath_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                        |
| <a id="check_uncpath_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                              |
| <a id="check_uncpath_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                              |
| <a id="check_uncpath_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                           |
| <a id="check_uncpath_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                              |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_uncpath_filter_keys"></a>
#### Filter keywords

| Option          | Description                                                                                                        |
|-----------------|--------------------------------------------------------------------------------------------------------------------|
| convert_bytes() | Convert a byte count to a specific unit and return the numeric value (1024-based). Useful in thresholds.           |
| format_bytes()  | Format a number as a human-readable byte string.                                                                   |
| format_number() | Render a number with a fixed number of decimals, using the check's decimal and thousands separators.               |
| free            | Free space on the share in bytes (takes units, e.g. free < 100g)                                                   |
| free_pct        | Percentage of free space                                                                                           |
| path            | The UNC path being checked                                                                                         |
| scale()         | Divide a value by a divisor. Useful for arbitrary unit conversions (e.g. decimal Mbps with scale(value, 1000000)). |
| size            | Total size of the share in bytes (takes units, e.g. free < 100g)                                                   |
| used            | Used space on the share in bytes (takes units, e.g. free < 100g)                                                   |
| used_pct        | Percentage of used space                                                                                           |
| user_free       | Free space available to the querying user (quota-aware) in bytes (takes units, e.g. free < 100g)                   |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

## Configuration

| Path / Section                                            | Description      |
|-----------------------------------------------------------|------------------|
| [/settings/disk](#/settings/disk)                         |                  |
| [/settings/disk/diagnostics](#/settings/disk/diagnostics) |                  |
| [/settings/disk/facts](#/settings/disk/facts)             |                  |
| [/settings/disk/files](#predefined-paths)                 | PREDEFINED PATHS |
| [/settings/disk/metrics](#/settings/disk/metrics)         |                  |


### /settings/disk <a id="/settings/disk"></a>



| Key                                                             | Default Value | Description                           |
|-----------------------------------------------------------------|---------------|---------------------------------------|
| [allowed files](#allowed-paths)                                 |               | ALLOWED PATHS                         |
| [collection interval](#collection-interval)                     | 10s           | Collection interval                   |
| [disable](#disable-automatic-checks)                            |               | Disable automatic checks              |
| [file access](#file-access-mode)                                | any           | FILE ACCESS MODE                      |
| [max collection errors](#maximum-consecutive-collection-errors) | 10            | Maximum consecutive collection errors |
| [trend interval](#trend-sampling-interval)                      | 5m            | Trend sampling interval               |
| [trend retention](#trend-history-retention)                     | 7d            | Trend history retention               |


```ini
# 
[/settings/disk]
collection interval=10s
file access=any
max collection errors=10
trend interval=5m
trend retention=7d
```

#### ALLOWED PATHS <a id="/settings/disk/allowed files"></a>

Comma separated list of paths the disk checks may use when 'file access' is set to allowed.
An entry naming a directory (or a path which does not exist yet) allows it and everything beneath it at any depth; an entry naming an existing file is that single file; an entry containing * or ? is a wildcard matched against the whole path, where * and ? do not cross a directory separator and ** does. Paths are resolved (\`..\` is flattened and symbolic links and junctions are followed) before they are matched, so a link planted inside an allowed directory does not widen it.


| Key            | Description                       |
|----------------|-----------------------------------|
| Path:          | [/settings/disk](#/settings/disk) |
| Key:           | allowed files                     |
| Default value: | _N/A_                             |


**Sample:**

```
[/settings/disk]
# ALLOWED PATHS
allowed files=
```

#### Collection interval <a id="/settings/disk/collection interval"></a>

How often disk I/O and disk free data is sampled. All rates (IOPS, bytes/sec) and latencies reported by check_disk_io and check_disk_health are averages over one such interval, so lowering it makes them react faster and follow short spikes more closely, at the cost of more frequent sampling. Duration, e.g. 10s.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/disk](#/settings/disk)   |
| Key:           | collection interval                 |
| Advanced:      | Yes (means it is not commonly used) |
| Default value: | `10s`                               |


**Sample:**

```
[/settings/disk]
# Collection interval
collection interval=10s
```

#### Disable automatic checks <a id="/settings/disk/disable"></a>

A comma separated list of checks to disable in the collector: disk_io, disk_free, trend. Please note disabling these will mean part of NSClient++ will no longer function as expected.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/disk](#/settings/disk)   |
| Key:           | disable                             |
| Advanced:      | Yes (means it is not commonly used) |
| Default value: | _N/A_                               |


**Sample:**

```
[/settings/disk]
# Disable automatic checks
disable=
```

#### FILE ACCESS MODE <a id="/settings/disk/file access"></a>

Which paths a caller may ask check_files, check_single_file, check_largest_files and check_disk_write to use: any (the default - any path the caller names, which is how every earlier release behaved), allowed (only paths matching 'allowed files') or predefined (only names defined in the [/settings/disk/files] section).
These checks do not return file contents, but they enumerate whole directory trees (name, size, timestamps) and can report a file's checksum, so on a host where callers may pass arguments (NRPE with 'allow arguments', or the REST API) this decides how much of the filesystem a check can describe. See the 'Restricting what a check may read' section of the documentation.


| Key            | Description                       |
|----------------|-----------------------------------|
| Path:          | [/settings/disk](#/settings/disk) |
| Key:           | file access                       |
| Default value: | `any`                             |


**Sample:**

```
[/settings/disk]
# FILE ACCESS MODE
file access=any
```

#### Maximum consecutive collection errors <a id="/settings/disk/max collection errors"></a>

How many consecutive failed fetches disable a collection (disk I/O or disk free) for the rest of the process lifetime. A single failure is not treated as the source being unavailable, since the collector retries on the next interval and any success resets the count. Set to 0 to retry forever.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/disk](#/settings/disk)   |
| Key:           | max collection errors               |
| Advanced:      | Yes (means it is not commonly used) |
| Default value: | `10`                                |


**Sample:**

```
[/settings/disk]
# Maximum consecutive collection errors
max collection errors=10
```

#### Trend sampling interval <a id="/settings/disk/trend interval"></a>

How often a used-space sample is kept per drive for the check_drivesize trend keywords (full_in/rate). Duration, e.g. 5m.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/disk](#/settings/disk)   |
| Key:           | trend interval                      |
| Advanced:      | Yes (means it is not commonly used) |
| Default value: | `5m`                                |


**Sample:**

```
[/settings/disk]
# Trend sampling interval
trend interval=5m
```

#### Trend history retention <a id="/settings/disk/trend retention"></a>

How much used-space history is kept per drive; bounds the largest useful trend-window. Duration, e.g. 7d.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/disk](#/settings/disk)   |
| Key:           | trend retention                     |
| Advanced:      | Yes (means it is not commonly used) |
| Default value: | `7d`                                |


**Sample:**

```
[/settings/disk]
# Trend history retention
trend retention=7d
```

### /settings/disk/diagnostics <a id="/settings/disk/diagnostics"></a>



| Key                                             | Default Value | Description           |
|-------------------------------------------------|---------------|-----------------------|
| [growth spots](#growth-spots)                   | false         | GROWTH SPOTS          |
| [growth spots interval](#growth-spots-interval) | 10m           | GROWTH SPOTS INTERVAL |


```ini
# 
[/settings/disk/diagnostics]
growth spots=false
growth spots interval=10m
```

#### GROWTH SPOTS <a id="/settings/disk/diagnostics/growth spots"></a>

Produce the disk.growth_spots diagnostics table: the size of the places that usually fill a disk - the temp directories (TEMP, the Windows Temp directory; TMPDIR, /tmp and /var/tmp), the log directories (the agent's own, the Windows Logs and event log directories; /var/log), the page and swap files and, on Windows, the shadow-copy storage in use per volume (which needs an elevated agent). Directories are walked by a thread of their own, the first time shortly after this is switched on and then every 'growth spots interval' (a settings reload keeps that schedule): one directory at a time with a pause between them, at background I/O priority, for at most 30 seconds per directory and 2 minutes per round; a walk that hits a limit reports the size so far and marks the table truncated. Links, junctions and mount points are not followed and entries that cannot be read are skipped and counted. Kept with a failed check and served on /api/v2/diagnostics while [/settings/core/failed checks] capture diagnostics is on. Paths and sizes leave the host with it.


| Key            | Description                                               |
|----------------|-----------------------------------------------------------|
| Path:          | [/settings/disk/diagnostics](#/settings/disk/diagnostics) |
| Key:           | growth spots                                              |
| Default value: | `false`                                                   |


**Sample:**

```
[/settings/disk/diagnostics]
# GROWTH SPOTS
growth spots=false
```

#### GROWTH SPOTS INTERVAL <a id="/settings/disk/diagnostics/growth spots interval"></a>

How often the growth spots are measured while 'growth spots' is on. Duration, at least 10s, e.g. 10m.


| Key            | Description                                               |
|----------------|-----------------------------------------------------------|
| Path:          | [/settings/disk/diagnostics](#/settings/disk/diagnostics) |
| Key:           | growth spots interval                                     |
| Default value: | `10m`                                                     |


**Sample:**

```
[/settings/disk/diagnostics]
# GROWTH SPOTS INTERVAL
growth spots interval=10m
```

### /settings/disk/facts <a id="/settings/disk/facts"></a>



| Key                                       | Default Value | Description           |
|-------------------------------------------|---------------|-----------------------|
| [storage.volumes](#storage-volumes-facts) | false         | STORAGE VOLUMES FACTS |


```ini
# 
[/settings/disk/facts]
storage.volumes=false
```

=== "Windows / Linux"

    #### STORAGE VOLUMES FACTS <a id="/settings/disk/facts/storage.volumes"></a>

    Collect the \`storage.volumes\` fact set: one record per volume check_drivesize drive=* would report - its mount point (the record id, the same value check_drivesize calls \`drive\`), the device behind it, the filesystem, the drive type, the label, the size, the mount options and the longest file name and path. Not the free space: that is monitoring, and it lives in check_drivesize. Cheap - the same enumeration the check does, re-read every facts round because volumes come and go - and a remote volume is listed without a size and limits rather than asked for them, so a dead share cannot stall the round. Nothing is collected while this is off.


    | Key            | Description                                   |
    |----------------|-----------------------------------------------|
    | Path:          | [/settings/disk/facts](#/settings/disk/facts) |
    | Key:           | storage.volumes                               |
    | Default value: | `false`                                       |


    **Sample:**

    ```
    [/settings/disk/facts]
    # STORAGE VOLUMES FACTS
    storage.volumes=false
    ```

=== "macOS"

    #### STORAGE VOLUMES FACTS <a id="/settings/disk/facts/storage.volumes"></a>

    Collect the \`storage.volumes\` fact set: one record per volume check_drivesize drive=* would report - its mount point (the record id, the same value check_drivesize calls \`drive\`), the device behind it, the filesystem, the drive type, the label and the size. Not the free space: that is monitoring, and it lives in check_drivesize. Cheap - the same enumeration the check does, re-read every facts round because volumes come and go - and a remote volume is listed without a size rather than asked for one, so a dead share cannot stall the round. Nothing is collected while this is off.


    | Key            | Description                                   |
    |----------------|-----------------------------------------------|
    | Path:          | [/settings/disk/facts](#/settings/disk/facts) |
    | Key:           | storage.volumes                               |
    | Default value: | `false`                                       |


    **Sample:**

    ```
    [/settings/disk/facts]
    # STORAGE VOLUMES FACTS
    storage.volumes=false
    ```

### PREDEFINED PATHS <a id="/settings/disk/files"></a>

Files and folders the disk checks may use by name, as <name> = <path>.
A name defined here can be used as file=<name> (or path=<name>) in any access mode, and is the only thing accepted when 'file access' is set to predefined.



```ini
# Files and folders the disk checks may use by name, as <name> = <path>.
[/settings/disk/files]
```

### /settings/disk/metrics <a id="/settings/disk/metrics"></a>



| Key                        | Default Value | Description       |
|----------------------------|---------------|-------------------|
| [default](#metrics-level)  | full          | Metrics level     |
| [free](#disk-free-metrics) |               | DISK FREE METRICS |
| [io](#disk-i/o-metrics)    |               | DISK I/O METRICS  |


```ini
# 
[/settings/disk/metrics]
default=full
```

#### Metrics level <a id="/settings/disk/metrics/default"></a>

How much of this module's metrics to publish (on /api/v2/metrics, /api/v2/openmetrics, the web UI dashboard and every metrics consumer): full (the default) publishes everything; summary keeps each section's totals and drops its per-instance samples (per core, per interface, per disk), and is a strict subset of full - no key moves; off publishes nothing. The other keys in this section override it for one section, and an empty one inherits it. Also accepted: true, on, yes, 1 (full) and false, no, 0 (off). Only what is published changes: collectors keep running and checks see the same data.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/disk/metrics](#/settings/disk/metrics) |
| Key:           | default                                           |
| Default value: | `full`                                            |


**Sample:**

```
[/settings/disk/metrics]
# Metrics level
default=full
```

#### DISK FREE METRICS <a id="/settings/disk/metrics/free"></a>

Level for disk.free, space per mounted volume plus disk.free.total.{total,free,used,user_free,free_pct,used_pct}: the space of every volume listed added up, with the shares recomputed from the sums. A filesystem mounted at several places (the same device id or block device) is counted once, and ZFS datasets are added as the pool they share (what each has used plus the pool's free space once, so snapshots and unmounted datasets are not in it); on Windows every volume listed is added. The total is published at full and at summary; summary keeps only it and drops the per-volume rows. It has no used_change_1h/24h, and it is left out when no volume reports a size, and when a volume is itself named total. Empty (the default) inherits 'default'.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/disk/metrics](#/settings/disk/metrics) |
| Key:           | free                                              |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/disk/metrics]
# DISK FREE METRICS
free=
```

#### DISK I/O METRICS <a id="/settings/disk/metrics/io"></a>

Level for disk.io, I/O rates, latencies and queue lengths per physical disk, and the _Total row that aggregates them. summary keeps the _Total row (disk.io._Total.*) and drops the per-disk rows. Empty (the default) inherits 'default'.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/disk/metrics](#/settings/disk/metrics) |
| Key:           | io                                                |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/disk/metrics]
# DISK I/O METRICS
io=
```
