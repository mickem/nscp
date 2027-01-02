`NCPAServer` serves the [Nagios Cross-Platform Agent](https://github.com/NagiosEnterprises/ncpa) (NCPA) HTTP API on
port `5693`, so Nagios Core and Nagios XI can poll NSClient++ with the stock `check_ncpa.py` plugin and the XI NCPA
wizard, unmodified. The module measures nothing itself: it authenticates the request with the NCPA token and answers
it from what the agent already has - its checks, and the facts its system module collects.

Two parts of the NCPA API are served:

*   The **built-in nodes** `cpu/`, `memory/`, `disk/`, `interface/`, `services/`, `processes/`, `system/` and
    `user/`, with NCPA's own check semantics (`-w`, `-c`, `-u`, `aggregate=`, `delta`), and `/testconnect/`, so the
    Nagios XI NCPA wizard and the checks it or an existing NCPA service definition sends work as they are. See
    [The built-in nodes](#the-built-in-nodes).
*   The **`plugins/` node**, which puts every NSClient++ check, alias and external script behind
    `check_ncpa.py -M plugins/<name>`.

NCPA's Windows nodes `windowscounters/` and `logs/` are not served; asking for one of them is answered the way NCPA
answers any node that does not exist.

The quickest way to set it up is the install command, which enables the module and the three modules the built-in
nodes are answered by (`CheckSystem`, `CheckDisk` and `CheckSecurity`), switches on the
`os` and `storage.volumes` facts they read, and stores the token hashed:

```
nscp ncpa install --token <a long random string> --allowed-hosts 127.0.0.1,192.168.0.10
```

To do the same by hand, enable the modules and give the server a token:

```
[/modules]
NCPAServer = enabled
CheckSystem = enabled
CheckDisk = enabled
CheckSecurity = enabled

[/settings/system/unix/facts]   ; /settings/system/windows/facts on Windows
os = true

[/settings/disk/facts]
storage.volumes = true

[/settings/default]
allowed hosts = 127.0.0.1,192.168.0.10
```

```
nscp ncpa token --set <a long random string>
```

The command stores a hash of the token (`pbkdf2-sha256$...`) under `[/settings/NCPA/server]`, so the token cannot be
read back out of the configuration; the agent verifies the clear text `check_ncpa.py` sends against it. Writing
`token = <the string>` into the file by hand works too, and is compared in constant time, but then anyone who can read
the file has the token.

#### Running checks with check_ncpa.py

The `-a` string is split into tokens, and each token is passed to the check as one argument, the way the REST API
passes `key=value`. Quote a token that contains spaces:

```
check_ncpa.py -H agent.example.com -t '<token>' -M plugins/check_cpu
check_ncpa.py -H agent.example.com -t '<token>' -M plugins/check_cpu -a '"warning=load > 80" "critical=load > 90"'
check_ncpa.py -H agent.example.com -t '<token>' -M plugins -l
```

The answer is the check's own output, unchanged: the Nagios exit code becomes `returncode` and the message, followed by
`|` and the performance data, becomes `stdout`. The `-w`, `-c`, `-u` and `-n` options of `check_ncpa.py` do not
apply to `plugins/`, unlike the built-in nodes: the thresholds belong in the check's own arguments.

`check_ncpa.py -M plugins -l` lists the queries the server exposes, aliases included.

The arguments are split the way NCPA splits them: any `args=` parameters first, then the path segments after the query
name, joined with spaces and split again. The quoting rules are those of the NSClient++ prompt:

| Written                       | Reaches the check as        | Why                                                         |
|-------------------------------|-----------------------------|-------------------------------------------------------------|
| `"warning=load > 80"`         | `warning=load > 80`         | double quotes group and are removed                         |
| `path='C:\Program Files\app'` | `path=C:\Program Files\app` | a single quote groups where a whole value starts            |
| `filter=core='total'`         | `filter=core='total'`       | a single quote anywhere else is kept, for the filter syntax |
| `path=C:\Windows\Temp`        | `path=C:\Windows\Temp`      | a backslash is an ordinary character                        |

A backslash is never an escape, not even before a quote, so `"path=C:\Temp\"` ends where it appears to. To pass a
double quote, put the value in single quotes.

#### The built-in nodes

```
check_ncpa.py -H agent.example.com -t '<token>' -M cpu/percent -w 80 -c 90 -q 'aggregate=avg'
check_ncpa.py -H agent.example.com -t '<token>' -M memory/virtual -w 80 -c 90
check_ncpa.py -H agent.example.com -t '<token>' -M memory/swap/percent -w 50 -c 80
check_ncpa.py -H agent.example.com -t '<token>' -M system/uptime
check_ncpa.py -H agent.example.com -t '<token>' -M user/count -w 5 -c 10
check_ncpa.py -H agent.example.com -t '<token>' -M 'disk/logical/|' -w 70 -c 90
check_ncpa.py -H agent.example.com -t '<token>' -M interface/eth0/bytes_sent -d -u M -w 10 -c 100
check_ncpa.py -H agent.example.com -t '<token>' -M disk/physical/sda/write_bytes -d -u M -w 200
check_ncpa.py -H agent.example.com -t '<token>' -M services -q 'service=ssh,status=running'
check_ncpa.py -H agent.example.com -t '<token>' -M processes -q 'name=nscp' -c 1:
check_ncpa.py -H agent.example.com -t '<token>' -M memory -l
```

```
OK: Percent was 0.20 % | 'percent'=0.20%;80;90;
OK: Memory usage was 20.10 % (Available: 12.55 GiB, Total: 15.71 GiB, Free: 12.55 GiB, Used: 3.16 GiB) | 'available'=12.55GiB;;; 'total'=15.71GiB;;; 'percent'=20.10%;80;90; 'free'=12.55GiB;;; 'used'=3.16GiB;;;
OK: Uptime was 49 minutes 1 second | 'uptime'=2941.00s;;;
OK: Used disk space was 13.80 % (Used: 1.07 GiB, Free: 6.31 GiB, Total: 7.78 GiB) | 'used'=1.07GiB;;; 'free'=6.31GiB;;; 'total'=7.78GiB;;;
OK: Bytes_sent was 0.06 MB/s | 'bytes_sent'=0.06;10;100;
OK: Write_bytes was 0.03 MB/s | 'write_bytes'=0.03;200;;
OK: ssh is running
OK: Process count for processes named nscp was 1 
Processes Matched
PID: Name: Username: Exe: Memory: CPU
-----------------------------------
21586: nscp: root: 0.59 % (VMS 1.25 GiB, RSS 0.09 GiB): 0.25 %

Total Memory: 0.59 % (VMS 1.25 GiB, RSS 0.09 GiB)
Total CPU: 0.25 %
 |  'process_count'=1;;1:; 'cpu'=0.25%;;; 'memory'=0.59%;;; 'memory_vms'=1.25GiB;;; 'memory_rss'=0.09GiB;;;
```

| Node                      | Serves                                                                               |
|---------------------------|--------------------------------------------------------------------------------------|
| `cpu/percent`             | Load per core, in percent; `aggregate=avg` (or `max`, `min`, `sum`) makes it one value |
| `cpu/user`, `system`, `idle` | The share of each core's time spent in user code, in the kernel and idle          |
| `cpu/count`               | The number of cores                                                                  |
| `memory/virtual`          | Physical memory: `total`, `available`, `free`, `used`, `percent`                     |
| `memory/swap`             | Swap (the page file on Windows): `total`, `free`, `used`, `percent`, and off Windows `swapped_in` and `swapped_out`, the bytes swapped since boot |
| `disk/logical/<mount>`    | A file system: `used_percent`, `used`, `free`, `total`, `device_name`, `fstype`, and off Windows the inode counts `inodes`, `inodes_used`, `inodes_free`, `inodes_used_percent`; with the `storage.volumes` facts also `opts`, `max_file_length` and off Windows `max_path_length` |
| `disk/physical/<device>`  | Off Windows, a disk (`sda`, `nvme0n1`): `read_bytes`, `write_bytes`, `read_count`, `write_count`, `read_time`, `write_time` and on Linux `busy_time` (milliseconds), all since boot |
| `interface/<name>`        | A network interface, named as NCPA names it: on Windows by its connection (`Ethernet`), not the adapter (`Intel(R) PRO/1000 MT Desktop Adapter`), which names only an adapter without a connection, with any `/` written `\|`. Its children: `bytes_sent`, `bytes_recv`, `packets_sent`, `packets_recv`, `errin`, `errout`, `dropin`, `dropout` (since boot, or with `delta` per second), `status` (0 up, 2 down, 3 unknown) |
| `services`                | Each service and whether it is `running` or `stopped`; checked with `service=` (and `status=`, `match=`) |
| `processes`               | The processes: `name`, `exe`, `cmd`, `pid`, `username`, `cpu_percent`, `mem_percent`, `mem_rss`, `mem_vms`; checked as a count, with the processes and their totals listed below the line. Selected with `name=`, `exe=`, `username=`, `cmd=` (and `match=`), `cpu_percent=`, `mem_percent=`, `mem_rss=`, `mem_vms=` (at least that much, the last two in `-u`) and `combiner=`; `short_output=1` leaves the list out |
| `system`                  | `uptime`, `node`, `system`, `release`, `version`, `machine`, `processor`, `time`, `timezone`, `agent_version`, and on Linux `os_release` |
| `user`                    | `count` and `list`: the users logged on                                              |

A disk is named by its mount point with every `/` (or `\`) written as `|`, as in NCPA: `disk/logical/|` is `/`,
`disk/logical/|var|lib` is `/var/lib` and `disk/logical/C:|` is `C:\`. Off Windows every mount is listed, as in
NCPA, less the file system types NCPA leaves out (`tmpfs`, `proc`, `overlayfs`, `fuse`, ... ), which are never
looked into (`check_drivesize drive=all-mounts` with an `exclude-type=` for each). That includes the APFS volumes
macOS hides from the Finder: `disk/logical/|System|Volumes|Data` is the volume the user's files are on, while `/`
is the read-only system volume. `/testconnect/` answers
`{"value": "Success."}` to a valid token and `{"error": "Bad token."}` to any other, as NCPA does.

`-w` and `-c` take Nagios ranges (`80`, `10:`, `@10:20`) and are judged by the check that measures the node (see
below), `-u` scales a byte value (`k`, `M`, `G`, `T`, `Ki`, `Mi`,
`Gi`, `Ti`, or `B` for whole bytes) and a request that names no unit gets `default units`, which is `Gi` as in the
configuration a stock NCPA agent ships with.

The module measures nothing and judges no threshold itself. Each node is answered by one of the agent's own checks,
run with the request's `-w` and `-c` translated into the check's filter expressions, so the status is the check's:

| Node                                  | Answered by                                          | `-w 80` becomes          |
|---------------------------------------|------------------------------------------------------|--------------------------|
| `cpu/percent`, `user`, `system`, `idle` | `check_cpu time=5s`, per core (`aggregate=avg`: the `total` row) | `load > 80`, `user > 80`, ... |
| `cpu/count`                           | `check_cpu`, the number of cores it lists             | `count > 80`             |
| `memory/virtual`                      | `check_memory type=available type=physical` (`type=physical` on Windows), judged on the available row | `type = 'available' and (used > 80%)` |
| `memory/swap`                         | `check_pagefile`, its `total` row                     | `used > 80%`             |
| `memory/*/used`, `total`, `free`      | as their parent, in bytes after `-u`                  | `used > 85899345920B` (`-u Gi`) |
| `memory/swap/swapped_in`, `swapped_out` | `check_swap_io rates=false`                         | `swap_in_total_bytes > 85899345920` (`-u Gi`) |
| `system/uptime`                       | `check_uptime`                                        | `uptime > 80`            |
| `user/count`, `user/list`             | `check_users` (`CheckSecurity`)                       | `count > 80`             |
| `disk/logical/<mount>`                | `check_drivesize` (`CheckDisk`), that drive alone     | `used > 80%`             |
| `disk/logical/<mount>/used`, `free`, `total` | as their parent, in bytes after `-u` (`free` is `user_free`) | `used > 85899345920B` (`-u Gi`) |
| `disk/physical/<device>/<value>`      | `check_disk_io` (`CheckDisk`), that disk alone (`read_bytes_total`, `reads_total`, `read_time_total`, ...); with `-d` `read_bytes_per_sec`, `reads_per_sec`, ... | `reads_total > 80` |
| `interface/<name>/<value>`            | `check_network`, that interface alone (`sent_total`, `received_packets_total`, `rx_errors`, `tx_dropped`, ...) | `sent_total > 80000000` (`-u M`) |
| `interface/<name>/<value>` with `-d`  | `check_network` (`sent`, `received`, `sent_packets`, `received_packets`, on Windows `packets_out`, `packets_in`; `errors_in`, `errors_out`, `discards_in`, `discards_out`) | `sent > 80000000` (`-u M`) |
| `services`                            | `check_service`, the services named; `status=running` makes it `critical=` not running | - |
| `processes`                           | `check_process delta=true`, the processes selected (`exe`, `filename` for `exe=`, `command_line` for `cmd=`, `cpu_pct`, `memory_pct`, `rss`, and for `mem_vms` `virtual`, on Windows `pagefile`) | `count > 80`             |

The rest of `system` - `system`, `release`, `version`, `machine`, `processor`, `timezone` and `os_release` - is only
shown, never judged, and comes from the system module's `os` facts. They are off until switched on (`os = true` above, which
`nscp ncpa install` writes); without them `system` reports only `node`, `uptime`, `time` and `agent_version`. The NCPA
server page of the web UI says when the facts are off or a module is missing, and switches the facts on.

A disk's `opts`, `max_file_length` and `max_path_length` are only shown too. They come from `CheckDisk`'s
`storage.volumes` facts, which are switched on the same way and read once an hour (`interval` under
`/settings/facts`), so new mount options can take that long to show. To be alerted on them, use `check_mount`.

A check that does not answer - its module is not loaded, or its collector is still warming up in the first seconds
after a start - leaves its part of the tree out of a walk, and a check request it would judge answers with the
check's own message as UNKNOWN.

##### Differences from a real NCPA agent

*   `cpu/user`, `cpu/system` and `cpu/idle` are percentages of the last sample; NCPA reports milliseconds of CPU time
    since boot. `cpu/percent`, the node the wizard and nearly every service definition use, means the same in both.
*   The CPU values are `check_cpu`'s, averaged over the last five seconds; NCPA measures for half a second while the
    request waits.
*   The thresholds are judged by the check, on the value it measured: a memory percentage is compared unrounded
    (NCPA rounds to one decimal first), and the range syntax the check accepts is a little wider than NCPA's.
*   Thresholds on a value NCPA changes before judging it - `aggregate=max`, `min` or `sum` on a `cpu` node, or
    `delta` on anything but an interface or the bytes and counts of a disk - and on `system/time`, which no check
    measures, answer UNKNOWN with a message saying so. Without thresholds those options work as in NCPA.
    `aggregate=avg`, what the Nagios XI wizard sends, is judged on `check_cpu`'s `total` row.
*   `system/timezone`, like NCPA's, is read when the agent starts: restart it after changing the time zone.
*   `system/processor` is the architecture; NCPA's is what `uname -p` prints, which is empty on Debian and
    Ubuntu, and on Windows the CPU's name (`Intel64 Family 15 Model 107 Stepping 1, GenuineIntel`).
*   `memory/virtual/used` off Windows is total less available, the share `percent` is computed from; psutil, and so
    NCPA, also leaves the reclaimable cache out of its `used`, so on Linux the two can differ by a little. `percent`,
    `available` and `free` are the same as NCPA's: `available` is `MemAvailable` (`check_memory type=available`) and
    `free` is `MemFree` (`type=physical`).
*   `user` has no `countlist`.
*   A literal `delta=False` (or `0`, `no`, `off`) is read as "no delta"; a real agent reads any value at all, that
    one included, as "delta". `check_ncpa.py` sends `delta=1` or nothing, which mean the same in both.
*   A request without a token is answered with `{"error": "Incorrect credentials given."}`; a real agent redirects it
    to its login page. `check_ncpa.py` reports both as a failure.
*   `system/agent_version` is the NSClient++ version, or `hidden` with `expose version = false`.
*   With `delta` (`-d`) an interface value, or the bytes and counts of a disk, is the rate `check_network` or
    `check_disk_io` measured over its last sample: a second for an interface (about twelve on Windows), ten for a
    disk (`collection interval` under `/settings/disk`). NCPA works out the average since the last request for the
    same value, so its first `-d` check after a start reports 0, and a burst between two polls that shows in its
    average is not in the sample here. The rate is shown as a whole number, but a threshold is judged on the decimals.
*   A disk's `used_percent` is used over total, the share
    `check_drivesize` judges; NCPA's is used over used plus the space left to users, so on a file system with
    reserved blocks it is a little higher.
*   On Windows the loopback (`Loopback Pseudo-Interface 1`) is not listed under `interface`: `check_network` lists
    network adapters, and it is not one. Interfaces may also be listed in another order than NCPA's.
*   A walk of the root fills `cpu/percent` and `services`, which NCPA leaves empty there.
*   `disk/logical` lists the mounts NSClient++ can see. The packaged systemd unit runs it in a mount namespace of its
    own, where systemd's per-service credential mounts (`/run/credentials/<unit>`, `ramfs`, size 0) are not
    mounted, so the ones NCPA lists there are missing.
*   `disk/physical` lists whole disks; NCPA on Linux lists the partitions, loop devices and device mapper volumes too.
    On Windows it is empty: NCPA names the drives (`PhysicalDrive0`), where `check_disk_io` counts per volume.
*   The time counters of a disk come from the Linux kernel as 32-bit milliseconds, so they start over after some 49
    days of being busy.
*   `disk/mount` is empty: the mounts that are not directories are not listed.
*   `opts`, `max_file_length` and `max_path_length` are there for the volumes `check_drivesize drive=*` lists, not for
    `cgroup2`, snap images, an `overlay` root in a container or the volumes macOS hides. A network drive on Windows has
    none of them, and a network mount elsewhere only `opts`: asking a dead server for the rest would hang. Windows has
    no `max_path_length`. macOS names some options as `mount` does (`nobrowse`, `noowners`) where NCPA has names of its
    own (`dontbrowse`, `ignore-ownership`).
*   A process's CPU use is measured over one second, as a share of every core. Off Windows the request waits that
    second, for a check and for a walk of `processes`; NCPA takes the use since it last looked at the process, and
    so has 0 the first time. A walk of the root leaves `cpu_percent` out, so as not to wait, and on
    Windows `username` too, whose lookup can be slow for domain accounts. On Windows the CPU use is
    measured by `CheckSystem`'s collector, once `process cpu = true` is set under `/settings/system/windows`
    (`nscp ncpa install` writes it). Until it is, the CPU use is not known and `cpu_percent=` answers UNKNOWN with
    a message saying so; the rest of the node works.
*   The owners in the list a `processes` check prints are looked up once per account and then remembered until the
    agent restarts, so where accounts are in a directory, a domain or LDAP, the first checks after a start can be
    slow. On Windows an account that could not be looked up is tried again after five minutes. `short_output=1`
    leaves the list out and looks none up, unless `username=` is asked for.
*   A process value that could not be read is left out of a walk, and in a check it is `Unknown` in the list and in
    no total; NCPA says 0. Every process passes a filter of 0 (`mem_percent=0`), as with
    NCPA. A total that is not known for any process has no perfdata.
*   The process totals are rounded to two decimals in the perfdata, where NCPA prints what adding them up gives
    (`7.949999999999999MiB`). In the list, a `|` in a process name is written `/` and a control character as a
    space.
*   A process filter given twice (`name=ssh,name=sshd`) selects the processes that match either; NCPA wants both to
    match, unless `combiner=or` is given, and so finds none.
*   A process `name` is the short name, completed from the command line where the kernel cut it at 15 characters
    (`systemd-journald`), as psutil does; it is matched exactly, with case (NCPA ignores case). A process `exe` the
    agent may not read (another user's, when NSClient++ does not run as root) is the command line's first argument
    when that is the path of an executable file, and `Unknown` otherwise, as in NCPA. `match=search` and `match=regex` are handed to the check as
    `like` and `regexp`. A process that rewrote its command line (`sshd-session: root@notty`) has `cmd` without the
    trailing spaces NCPA keeps.
*   On Windows a process `exe` is the path as Windows reports it for the loaded image, which can differ in case from
    NCPA's (`C:\WINDOWS\system32\lsass.exe` against `C:\Windows\System32\lsass.exe`); as `exe=` is matched with
    case, write it as `processes` lists it. A process with no image file has its name as `exe`; NCPA has the
    same for Registry, but an empty `exe` for System and `Unknown` for the System Idle Process.

#### Securing the server

*   **`token`** - required. There is no default: until one is set every request is refused, and the log says why. The
    plugin passes it with `-t`, and it travels in the query string, so it is only as private as the connection: keep
    TLS on. `nscp ncpa token --set <token>` stores it hashed (`pbkdf2-sha256$...`, the same form as the WEB password),
    so reading the configuration does not give it away; a clear-text value written by hand is accepted as well and
    compared in constant time. The token is never logged. A wrong or missing token is answered with
    `{"error": "Incorrect credentials given."}`, which `check_ncpa.py` reports as `CRITICAL`, and ten wrong tokens in a
    row from one address block it for a minute (`auth rate limit max failures`, `auth rate limit block seconds`). A
    block survives a settings reload.
*   **`backup token`** - a second accepted token, so the token can be rotated without a window where pollers fail.
    `nscp ncpa token --set <token> --backup` stores it hashed.
*   **`allowed hosts`** - which addresses may connect at all, inherited from `[/settings/default]`. A connection from
    a host outside the list is closed as soon as it is accepted, before the TLS handshake, and logged - once a minute
    per address, with a count of the refusals left out in between. Host names in the list are resolved when the
    listener starts and, with `cache allowed hosts = false`, again for every connection, as on the other servers.
*   **`allow arguments`** - `false` by default, with the same meaning as the NRPE server's: a request to `plugins/`
    that carries arguments is refused with `UNKNOWN`. The caller can run the commands the agent defines but cannot
    shape what they do. Define an alias to give a check fixed arguments, or set `allow arguments = true`.
*   **`plugins`** - which queries `plugins/` exposes: `any` (the default, every registered query), `scripts` (only
    what CheckExternalScripts registers) or a comma-separated list of names. A query that is not exposed is answered
    exactly like one that does not exist.

#### TLS

The listener serves HTTPS with the same certificate as the WEB server (`${certificate-path}/certificate.pem`, generated
on first start when missing), so one certificate serves both. `check_ncpa.py` does not verify the certificate unless it
is run with `-s`, so the generated self-signed one works out of the box; give it a real one and pass `-s` to have the
monitoring server check it. Unless the certificate and its key actually load (and belong together), the listener
refuses to start rather than send the token in clear.

To serve plain HTTP, for instance behind a TLS-terminating proxy, both settings are needed: an empty `certificate`
(otherwise the default one is generated and used) and `allow insecure = true` (otherwise a missing certificate stops
the listener). `allow insecure` covers a *missing* certificate only, as on the WEB server: a certificate that is
configured but does not load (no key, a key for another certificate, an unreadable file) stops the listener whatever
the flag says, so a damaged file never turns into a cleartext listener.

```
[/settings/NCPA/server]
certificate =
allow insecure = true
```

#### Listening address

The listener binds to `bind to`, set under `[/settings/NCPA/server]` or inherited from `[/settings/default]` like the
NRPE and NSCA servers, and to every interface when that is empty. An IPv6 address is written bare (`bind to = ::1`).

#### Concurrency

Up to `threads` requests (default 10) are answered at the same time, so a slow check - an external script close to its
timeout - only delays the polls behind it once every thread is busy.

The NCPA server and the WEB server are separate listeners with separate credentials and allow-lists, so either can run
without the other.
