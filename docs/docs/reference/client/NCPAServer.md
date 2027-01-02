# NCPAServer

!!! warning "Experimental"

    This module is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

A server that serves the Nagios NCPA HTTP API, so Nagios Core and XI can poll NSClient++ with the stock check_ncpa.py plugin and the XI NCPA wizard.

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
| `user`                    | `count` and `list`: the users logged on; `countlist`: the count with the names in its text, `2 [alice,bob] users` |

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
| `user/count`, `user/countlist`        | `check_users` (`CheckSecurity`)                       | `count > 80`             |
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

*   `cpu/user`, `cpu/system` and `cpu/idle` are percentages of the last sample; NCPA reports the CPU time
    since boot, in seconds though it labels them `ms`. `cpu/percent`, the node the wizard and nearly every service definition use, means the same in both.
*   The CPU values are `check_cpu`'s, averaged over the last five seconds; NCPA measures for half a second while the
    request waits.
*   The thresholds are judged by the check, on the value it measured: a memory percentage is compared unrounded
    (NCPA rounds to one decimal first), and the range syntax the check accepts is a little wider than NCPA's.
*   Thresholds on a value NCPA changes before judging it - `aggregate=max`, `min` or `sum` on a `cpu` node, or
    `delta` on anything but an interface or the bytes and counts of a disk - and on `system/time`, which no check
    measures, answer UNKNOWN with a message saying so. Without thresholds those options work as in NCPA.
    `aggregate=avg`, what the Nagios XI wizard sends, is judged on `check_cpu`'s `total` row.
*   `system/timezone`, like NCPA's, is read when the agent starts: restart it after changing the time zone.
*   On Linux `system/processor` is always the architecture; NCPA's is empty where `uname -p` does not know it, as on
    Debian.
*   `memory/virtual/used` off Windows is total less available, the share `percent` is computed from; psutil, and so
    NCPA, also leaves the reclaimable cache out of its `used`, so on Linux the two can differ by a little. `percent`,
    `available` and `free` are the same as NCPA's: `available` is `MemAvailable` (`check_memory type=available`) and
    `free` is `MemFree` (`type=physical`).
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


## Enable module

To enable this module and allow using the commands you need to add `NCPAServer = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
NCPAServer = enabled
```


## Configuration

| Path / Section                                  | Description       |
|-------------------------------------------------|-------------------|
| [/settings/NCPA/server](#ncpa-server)           | NCPA server       |
| [/settings/NCPA/server/log](#log-configuration) | Log configuration |
| [/settings/default](#default-values)            | Default values    |


### NCPA server <a id="/settings/NCPA/server"></a>

Section for the NCPA (NCPAServer) protocol: the Nagios NCPA HTTP API, polled with check_ncpa.py and the Nagios XI NCPA wizard.

| Key                                                             | Default Value                       | Description                     |
|-----------------------------------------------------------------|-------------------------------------|---------------------------------|
| [allow arguments](#allow-arguments)                             | false                               | ALLOW ARGUMENTS                 |
| [allow insecure](#allow-insecure-cleartext-http)                | false                               | ALLOW INSECURE (CLEARTEXT HTTP) |
| [allowed ciphers](#allowed-ciphers)                             |                                     | ALLOWED CIPHERS                 |
| [allowed hosts](#allowed-hosts)                                 | 127.0.0.1                           | Allowed hosts                   |
| [auth rate limit block seconds](#auth-rate-limit-block-seconds) | 60                                  | AUTH RATE LIMIT (BLOCK SECONDS) |
| [auth rate limit max failures](#auth-rate-limit-failures)       | 10                                  | AUTH RATE LIMIT (FAILURES)      |
| [backup token](#backup-token)                                   |                                     | BACKUP TOKEN                    |
| [bind to](#bind-to-address)                                     |                                     | BIND TO ADDRESS                 |
| [cache allowed hosts](#cache-list-of-allowed-hosts)             | true                                | Cache list of allowed hosts     |
| [certificate](#tls-certificate)                                 | ${certificate-path}/certificate.pem | TLS CERTIFICATE                 |
| [certificate key](#tls-private-key)                             |                                     | TLS PRIVATE KEY                 |
| [default units](#default-units)                                 | Gi                                  | DEFAULT UNITS                   |
| [expose version](#expose-version)                               | true                                | EXPOSE VERSION                  |
| [plugins](#exposed-plugins)                                     | any                                 | EXPOSED PLUGINS                 |
| [port](#port-number)                                            | 5693                                | PORT NUMBER                     |
| [threads](#worker-threads)                                      | 10                                  | WORKER THREADS                  |
| [tls version](#tls-version)                                     | 1.2+                                | TLS VERSION                     |
| [token](#token)                                                 |                                     | TOKEN                           |


```ini
# Section for the NCPA (NCPAServer) protocol: the Nagios NCPA HTTP API, polled with check_ncpa.py and the Nagios XI NCPA wizard.
[/settings/NCPA/server]
allow arguments=false
allow insecure=false
allowed hosts=127.0.0.1
auth rate limit block seconds=60
auth rate limit max failures=10
cache allowed hosts=true
certificate=${certificate-path}/certificate.pem
default units=Gi
expose version=true
plugins=any
port=5693
threads=10
tls version=1.2+
```

#### ALLOW ARGUMENTS <a id="/settings/NCPA/server/allow arguments"></a>

Whether a request to the plugins node may carry arguments - path segments after the query name (check_ncpa -a) or \`args=\` parameters. False (the default) runs only the commands the agent defines, exactly as the NRPE server's \`allow arguments\`; define an alias to give a check fixed arguments.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | allow arguments                                 |
| Default value: | `false`                                         |


**Sample:**

```
[/settings/NCPA/server]
# ALLOW ARGUMENTS
allow arguments=false
```

#### ALLOW INSECURE (CLEARTEXT HTTP) <a id="/settings/NCPA/server/allow insecure"></a>

When false (the default) the listener refuses to start without a TLS certificate, rather than serve the token in clear. True covers a *missing* certificate only, as on the WEB server: a certificate that is there but does not load (no key, a key for another certificate, an unreadable file) stops the listener whatever this says, since serving in clear would turn a broken file into a leaked token. A missing default certificate is generated, so it never counts as missing: to serve plain HTTP - behind a TLS-terminating proxy, or on loopback - set \`certificate\` to empty as well as this to true. Note that check_ncpa.py always connects with https.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | allow insecure                                  |
| Default value: | `false`                                         |


**Sample:**

```
[/settings/NCPA/server]
# ALLOW INSECURE (CLEARTEXT HTTP)
allow insecure=false
```

#### ALLOWED CIPHERS <a id="/settings/NCPA/server/allowed ciphers"></a>

OpenSSL cipher list the listener is restricted to. Empty (the default) leaves the library's own selection in place.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | allowed ciphers                                 |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NCPA/server]
# ALLOWED CIPHERS
allowed ciphers=
```

#### Allowed hosts <a id="/settings/NCPA/server/allowed hosts"></a>

A comma separated list of allowed hosts. You can use a /N prefix length (10.0.0.0/24) or * (10.0.0.*) to create ranges.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | allowed hosts                                   |
| Default value: | `127.0.0.1`                                     |


**Sample:**

```
[/settings/NCPA/server]
# Allowed hosts
allowed hosts=127.0.0.1
```

#### AUTH RATE LIMIT (BLOCK SECONDS) <a id="/settings/NCPA/server/auth rate limit block seconds"></a>

How long a blocked address stays blocked. Default 60 s, doubling for an address that keeps guessing at machine speed, up to an hour - the same limiter the WEB server uses.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | auth rate limit block seconds                   |
| Default value: | `60`                                            |


**Sample:**

```
[/settings/NCPA/server]
# AUTH RATE LIMIT (BLOCK SECONDS)
auth rate limit block seconds=60
```

#### AUTH RATE LIMIT (FAILURES) <a id="/settings/NCPA/server/auth rate limit max failures"></a>

How many consecutive wrong tokens from one address block it. Default 10; 0 disables the limiter.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | auth rate limit max failures                    |
| Default value: | `10`                                            |


**Sample:**

```
[/settings/NCPA/server]
# AUTH RATE LIMIT (FAILURES)
auth rate limit max failures=10
```

#### BACKUP TOKEN <a id="/settings/NCPA/server/backup token"></a>

A second accepted token (NCPA's \`backup_community_string\`), so the token can be rotated without a window where pollers fail. Empty (the default) accepts only \`token\`. Stored hashed by \`nscp ncpa token --set <token> --backup\`, or written in clear.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | backup token                                    |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NCPA/server]
# BACKUP TOKEN
backup token=
```

#### BIND TO ADDRESS <a id="/settings/NCPA/server/bind to"></a>

Allows you to bind server to a specific local address. This has to be a dotted ip address not a host name. Leaving this blank will bind to all available IP addresses.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | bind to                                         |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NCPA/server]
# BIND TO ADDRESS
bind to=
```

#### Cache list of allowed hosts <a id="/settings/NCPA/server/cache allowed hosts"></a>

If host names (DNS entries) should be cached, improves speed and security somewhat but won't allow you to have dynamic IPs for your Nagios server.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | cache allowed hosts                             |
| Default value: | `true`                                          |


**Sample:**

```
[/settings/NCPA/server]
# Cache list of allowed hosts
cache allowed hosts=true
```

#### TLS CERTIFICATE <a id="/settings/NCPA/server/certificate"></a>

The certificate the listener serves. The default is the same file the WEB server uses, so one certificate serves both; a default one is generated when it is missing. check_ncpa.py only verifies it when run with -s.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | certificate                                     |
| Default value: | `${certificate-path}/certificate.pem`           |


**Sample:**

```
[/settings/NCPA/server]
# TLS CERTIFICATE
certificate=${certificate-path}/certificate.pem
```

#### TLS PRIVATE KEY <a id="/settings/NCPA/server/certificate key"></a>

The private key for the certificate if it is not in the same file.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | certificate key                                 |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NCPA/server]
# TLS PRIVATE KEY
certificate key=
```

#### DEFAULT UNITS <a id="/settings/NCPA/server/default units"></a>

The \`units\` a request to the built-in tree gets when it names none (NCPA's \`[general] default_units\`): k, Ki, M, Mi, G, Gi, T or Ti, scaling byte values such as memory/virtual. The default, Gi, is what a stock NCPA agent ships with. B reports whole bytes. check_ncpa.py -u overrides it per check; the plugins node is not affected.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | default units                                   |
| Default value: | `Gi`                                            |


**Sample:**

```
[/settings/NCPA/server]
# DEFAULT UNITS
default units=Gi
```

#### EXPOSE VERSION <a id="/settings/NCPA/server/expose version"></a>

Whether system/agent_version reports the NSClient++ version. False answers \`hidden\`; the node stays, since the Nagios XI wizard reads it.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | expose version                                  |
| Default value: | `true`                                          |


**Sample:**

```
[/settings/NCPA/server]
# EXPOSE VERSION
expose version=true
```

#### EXPOSED PLUGINS <a id="/settings/NCPA/server/plugins"></a>

Which queries the plugins node exposes: \`any\` (every registered query - checks, aliases and external scripts), \`scripts\` (only the commands CheckExternalScripts registers) or a comma-separated list of query names. A query that is not exposed answers exactly like one that does not exist.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | plugins                                         |
| Default value: | `any`                                           |


**Sample:**

```
[/settings/NCPA/server]
# EXPOSED PLUGINS
plugins=any
```

#### PORT NUMBER <a id="/settings/NCPA/server/port"></a>

Port to listen on. 5693 is the port check_ncpa.py and the XI wizard default to.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | port                                            |
| Default value: | `5693`                                          |


**Sample:**

```
[/settings/NCPA/server]
# PORT NUMBER
port=5693
```

#### WORKER THREADS <a id="/settings/NCPA/server/threads"></a>

How many requests are answered at the same time. A check blocks the thread answering it until it returns, so a slow external script only delays the polls behind it once all threads are busy. Default 10.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | threads                                         |
| Default value: | `10`                                            |


**Sample:**

```
[/settings/NCPA/server]
# WORKER THREADS
threads=10
```

#### TLS VERSION <a id="/settings/NCPA/server/tls version"></a>

Which TLS versions the listener negotiates, in the same vocabulary as the WEB server: an exact version (1.0, 1.1, 1.2, 1.3), a trailing + for that version or later, or \`any\`. Honoured on builds using the beast web backend (all Linux packages).


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | tls version                                     |
| Default value: | `1.2+`                                          |


**Sample:**

```
[/settings/NCPA/server]
# TLS VERSION
tls version=1.2+
```

#### TOKEN <a id="/settings/NCPA/server/token"></a>

The NCPA token (NCPA's \`community_string\`), passed by check_ncpa.py as -t. There is no default: until one is set every request is refused. Set it with \`nscp ncpa token --set <token>\`, which stores a hash (\`pbkdf2-sha256$...\`) rather than the token itself, so reading the configuration does not give the token away. A clear-text value written by hand works too (compared in constant time) and is never logged. The agent verifies either form.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NCPA/server](#/settings/NCPA/server) |
| Key:           | token                                           |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NCPA/server]
# TOKEN
token=
```

### Log configuration <a id="/settings/NCPA/server/log"></a>

Configure which messages from the NCPA listener are logged.

| Key                  | Default Value | Description |
|----------------------|---------------|-------------|
| [debug](#log-debug)  | false         | LOG DEBUG   |
| [error](#log-errors) | true          | LOG ERRORS  |
| [info](#log-info)    | false         | LOG INFO    |


```ini
# Configure which messages from the NCPA listener are logged.
[/settings/NCPA/server/log]
debug=false
error=true
info=false
```

#### LOG DEBUG <a id="/settings/NCPA/server/log/debug"></a>

Log debug messages from the HTTP listener.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/NCPA/server/log](#/settings/NCPA/server/log) |
| Key:           | debug                                                   |
| Default value: | `false`                                                 |


**Sample:**

```
[/settings/NCPA/server/log]
# LOG DEBUG
debug=false
```

#### LOG ERRORS <a id="/settings/NCPA/server/log/error"></a>

Log errors from the HTTP listener.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/NCPA/server/log](#/settings/NCPA/server/log) |
| Key:           | error                                                   |
| Default value: | `true`                                                  |


**Sample:**

```
[/settings/NCPA/server/log]
# LOG ERRORS
error=true
```

#### LOG INFO <a id="/settings/NCPA/server/log/info"></a>

Log informational messages from the HTTP listener.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/NCPA/server/log](#/settings/NCPA/server/log) |
| Key:           | info                                                    |
| Default value: | `false`                                                 |


**Sample:**

```
[/settings/NCPA/server/log]
# LOG INFO
info=false
```

### Default values <a id="/settings/default"></a>

Default values used in other config sections.

| Key                                                 | Default Value | Description                 |
|-----------------------------------------------------|---------------|-----------------------------|
| [allowed hosts](#allowed-hosts)                     | 127.0.0.1     | Allowed hosts               |
| [bind to](#bind-to-address)                         |               | BIND TO ADDRESS             |
| [cache allowed hosts](#cache-list-of-allowed-hosts) | true          | Cache list of allowed hosts |
| [encoding](#nrpe-payload-encoding)                  |               | NRPE PAYLOAD ENCODING       |
| [inbox](#inbox)                                     | inbox         | INBOX                       |
| [password](#password)                               |               | Password                    |
| [script root](#script-root)                         |               | Script root                 |
| [socket queue size](#listen-queue)                  | 0             | LISTEN QUEUE                |
| [thread pool](#thread-pool)                         | 10            | THREAD POOL                 |
| [timeout](#timeout)                                 | 30            | TIMEOUT                     |
| [timezone](#timezone)                               | local         | Timezone                    |


```ini
# Default values used in other config sections.
[/settings/default]
allowed hosts=127.0.0.1
cache allowed hosts=true
inbox=inbox
socket queue size=0
thread pool=10
timeout=30
timezone=local
```

#### Allowed hosts <a id="/settings/default/allowed hosts"></a>

A comma separated list of allowed hosts. You can use a /N prefix length (10.0.0.0/24) or * (10.0.0.*) to create ranges.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | allowed hosts                           |
| Default value: | `127.0.0.1`                             |


**Sample:**

```
[/settings/default]
# Allowed hosts
allowed hosts=127.0.0.1
```

#### BIND TO ADDRESS <a id="/settings/default/bind to"></a>

Allows you to bind server to a specific local address. This has to be a dotted ip address not a host name. Leaving this blank will bind to all available IP addresses.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | bind to                                 |
| Default value: | _N/A_                                   |


**Sample:**

```
[/settings/default]
# BIND TO ADDRESS
bind to=
```

#### Cache list of allowed hosts <a id="/settings/default/cache allowed hosts"></a>

If host names (DNS entries) should be cached, improves speed and security somewhat but won't allow you to have dynamic IPs for your Nagios server.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | cache allowed hosts                     |
| Default value: | `true`                                  |


**Sample:**

```
[/settings/default]
# Cache list of allowed hosts
cache allowed hosts=true
```

#### NRPE PAYLOAD ENCODING <a id="/settings/default/encoding"></a>




| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | encoding                                |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | _N/A_                                   |


**Sample:**

```
[/settings/default]
# NRPE PAYLOAD ENCODING
encoding=
```

#### INBOX <a id="/settings/default/inbox"></a>

The default channel to post incoming messages on


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | inbox                                   |
| Default value: | `inbox`                                 |


**Sample:**

```
[/settings/default]
# INBOX
inbox=inbox
```

#### Password <a id="/settings/default/password"></a>

Password an inbound caller has to present. Stored hashed (pbkdf2-sha256$...) when written by \`nscp web install\` or \`nscp web password --set\`; a clear-text value written by hand is still accepted, and is hashed in place when re-set. This is a password to verify against, not key material: NSCA encrypts with its shared secret instead of verifying it, so it keeps its own key under /settings/NSCA/server (or the NSCAClient default target) and never reads this one.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | password                                |
| Default value: | _N/A_                                   |


**Sample:**

```
[/settings/default]
# Password
password=
```

=== "Windows / Linux"

    #### Script root <a id="/settings/default/script root"></a>

    The folder this module's scripts live in: ${scripts} by default (empty, or \`default\`). \`fleet\` is ${fleet-folder}/scripts, where the fleet sync stages a bundle's \`scripts/\` entries - a bundle that ships scripts sets this to \`fleet\` and refers to them as \`scripts\\<name>\`. \`shared\` is ${shared-path}/scripts; any other value is a folder (${...} tokens expanded). Python and Lua scripts live in its \`python\` and \`lua\` sub-folders. An external script is started in the folder *above* it, with a relative command such as \`scripts\\check.bat\` resolved against that folder - the rule the default layout has always followed, so a scripts folder moved elsewhere runs unchanged, scripts that call each other by relative path included. Set it under [/settings/default] to apply to every script module at once. SECURITY: whoever can write to this folder can change what the service runs. It is also what ext-scr show/delete are confined to and where ext-scr add --import copies to; ext-scr add --script <path> is not bounded by it (an administrator-only action, equivalent to editing the configuration directly).


    | Key            | Description                             |
    |----------------|-----------------------------------------|
    | Path:          | [/settings/default](#/settings/default) |
    | Key:           | script root                             |
    | Default value: | _N/A_                                   |


    **Sample:**

    ```
    [/settings/default]
    # Script root
    script root=
    ```

=== "macOS"

    #### Script root <a id="/settings/default/script root"></a>

    The folder this module's scripts live in: ${scripts} by default (empty, or \`default\`). \`fleet\` is ${fleet-folder}/scripts, where the fleet sync stages a bundle's \`scripts/\` entries - a bundle that ships scripts sets this to \`fleet\` and refers to them as \`scripts\\<name>\`. \`shared\` is ${shared-path}/scripts; any other value is a folder (${...} tokens expanded). Python and Lua scripts live in its \`python\` and \`lua\` sub-folders. An external script is started in the folder *above* it, with a relative command such as \`scripts\\check.bat\` resolved against that folder - the rule the default layout has always followed, so a scripts folder moved elsewhere runs unchanged, scripts that call each other by relative path included. Set it under [/settings/default] to apply to every script module at once. SECURITY: whoever can write to this folder can change what the service runs.


    | Key            | Description                             |
    |----------------|-----------------------------------------|
    | Path:          | [/settings/default](#/settings/default) |
    | Key:           | script root                             |
    | Default value: | _N/A_                                   |


    **Sample:**

    ```
    [/settings/default]
    # Script root
    script root=
    ```

#### LISTEN QUEUE <a id="/settings/default/socket queue size"></a>

Number of sockets to queue before starting to refuse new incoming connections. This can be used to tweak the amount of simultaneous sockets that the server accepts.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | socket queue size                       |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | `0`                                     |


**Sample:**

```
[/settings/default]
# LISTEN QUEUE
socket queue size=0
```

#### THREAD POOL <a id="/settings/default/thread pool"></a>




| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | thread pool                             |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | `10`                                    |


**Sample:**

```
[/settings/default]
# THREAD POOL
thread pool=10
```

#### TIMEOUT <a id="/settings/default/timeout"></a>

Timeout (in seconds) when reading packets on incoming sockets. If the data has not arrived within this time we will bail out.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | timeout                                 |
| Default value: | `30`                                    |


**Sample:**

```
[/settings/default]
# TIMEOUT
timeout=30
```

#### Timezone <a id="/settings/default/timezone"></a>

Timezone used to render dates such as boot time. Accepts 'local' (default), 'utc', or any POSIX TZ string parseable by Boost.Date_time (e.g. 'MST-07' or 'EST-05EDT,M3.2.0,M11.1.0').


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | timezone                                |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | `local`                                 |


**Sample:**

```
[/settings/default]
# Timezone
timezone=local
```
