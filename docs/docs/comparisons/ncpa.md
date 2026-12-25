# NSClient++ compared with NCPA

Two agents can answer a Nagios server that polls with `check_ncpa.py`. This page lists what each of them does, side
by side, so you can tell which one a host needs.

- **NSClient++** is a monitoring agent with its own checks, written in C++. It speaks NRPE, NSCA, NRDP, REST,
  check_mk and others, and the NCPA API through its `NCPAServer` module.
- **NCPA**, the Nagios Cross-Platform Agent, is the agent Nagios Enterprises ships for Nagios Core and Nagios XI. It
  is written in Python, serves one HTTPS API on port `5693` that `check_ncpa.py` and the Nagios XI wizard poll, and
  sends passive results over NRDP.

Because NSClient++ serves the same API, a host can change agent without its service definitions changing:
[The NCPA API](#the-ncpa-api-a-real-agent-and-nsclient) below says, node by node, how far that goes.

<!-- @formatter:off -->
!!! note "Where this comes from"
    The NSClient++ column describes this release. The NCPA column is taken from the public
    [NCPA repository](https://github.com/NagiosEnterprises/ncpa) - its README, changelog, stock `ncpa.cfg` and the
    agent's source - at version 3.5.1, as read in December 2026. That project moves on its own schedule, and a ❌
    in its column means *not described there*, not *impossible*: both products run scripts, so anything can be added
    by hand. If a row is out of date, [open an issue](https://github.com/mickem/nscp/issues).
<!-- @formatter:on -->

**Legend:** ✅ supported out of the box · 🟡 partly, see the numbered note under the table · ❌ not provided

---

## Platform and packaging

|                                      | NSClient++   | NCPA                |
|--------------------------------------|--------------|---------------------|
| Windows                              | ✅ ¹          | ✅ ¹                 |
| Windows, 32-bit                      | ✅            | ❌ ²                 |
| Windows XP / Server 2003             | 🟡 ³         | ❌ ²                 |
| Linux, x86-64                        | ✅            | ✅                   |
| Linux, arm64                         | ✅            | ❌ ⁴                 |
| macOS                                | 🟡 ⁵         | ✅ ⁵                 |
| Solaris, AIX                         | ❌            | ✅                   |
| Native service (no interpreter)      | ✅            | 🟡 ⁶                |
| Windows installer with a silent mode | ✅ MSI        | ✅ NSIS              |
| Linux packages (`.deb`, `.rpm`)      | ✅            | ✅                   |
| Linux package repository (apt, yum)  | ❌            | ✅                   |
| SBOM and build attestation           | ✅            | ❌                   |
| License                              | Apache / GPL | Nagios Community    |

1. NSClient++: Windows 7 / Server 2008 R2 and later. NCPA: Windows 10 / Server 2016 and later.
2. Older NCPA releases remain in its archive: 2.4.1 was the last for 32-bit Windows, 1.8.1 the last for XP.
3. A legacy build that is installed by hand.
4. The README lists x86-64 builds only.
5. NSClient++: Apple silicon only, experimental, without the log-file checks and disk I/O. NCPA: macOS 13 and later.
6. NCPA is Python, packaged together with its interpreter, so the host needs no Python of its own.

See [Supported platforms](../setup/supported-platforms.md) and [Installing](../setup/installing.md).

---

## Talking to the monitoring server

|                                              | NSClient++ | NCPA  |
|----------------------------------------------|------------|-------|
| NCPA API (port `5693`)                       | 🟡 ¹       | ✅     |
| Polled by the stock `check_ncpa.py`          | ✅          | ✅     |
| Nagios XI NCPA wizard                        | ✅          | ✅     |
| Passive results over NRDP                    | ✅          | ✅     |
| Checks on its own schedule                   | ✅ ²        | ✅ ²   |
| Forwards other hosts' NRDP results           | ❌          | ✅ ³   |
| Results to Kafka                             | ❌          | ✅     |
| Live values over a WebSocket                 | ❌          | ✅     |
| NRPE                                         | ✅          | ❌     |
| NSCA, NSCA-NG                                | ✅          | ❌     |
| check_mk                                     | ✅          | ❌     |
| Mod-Gearman worker                           | ✅          | ❌     |
| Icinga cluster protocol                      | ✅          | ❌     |
| Legacy `check_nt`                            | ✅          | ❌     |
| REST API with users and roles                | ✅          | ❌     |
| Prometheus / OpenMetrics endpoint            | ✅          | ❌     |
| Metrics to Graphite, collectd, Elasticsearch | ✅          | ❌     |
| Results to syslog or SMTP                    | ✅          | ❌     |
| Monitoring servers other than Nagios         | ✅ ⁴        | ❌ ⁴   |

1. The `NCPAServer` module, which is still marked experimental. It serves the nodes in the next section; NCPA's
   web GUI is not part of it.
2. NSClient++: the `Scheduler` module, submitting through any of its clients. NCPA: `[passive checks]` in
   `ncpa.cfg.d`, sent over NRDP or to Kafka.
3. Its `/nrdp/` endpoint passes what it receives on to the NRDP server the agent is configured with.
4. NSClient++: Icinga, Naemon, Op5, Checkmk, Prometheus. NCPA has no protocol but its own.

---

## The NCPA API: a real agent and NSClient++

The same request, sent to both. NSClient++ answers each node from one of its own checks, so the status is that
check's verdict on the value it measured.

|                                               | NSClient++ | NCPA |
|-----------------------------------------------|------------|------|
| `/testconnect/`                               | ✅          | ✅    |
| Walking the tree (`-l`)                       | ✅          | ✅    |
| `-w`, `-c` as Nagios ranges                   | ✅          | ✅    |
| `-u` units (`M`, `Gi`, ...)                   | ✅          | ✅    |
| `aggregate=avg`                               | ✅          | ✅    |
| Thresholds on `aggregate=max`, `min`, `sum`   | ❌ ¹        | ✅    |
| Thresholds on a `delta` value                 | 🟡 ¹       | ✅    |
| `cpu/percent`, `cpu/count`                    | ✅          | ✅    |
| `cpu/user`, `cpu/system`, `cpu/idle`          | 🟡 ²       | ✅    |
| `memory/virtual`                              | ✅          | ✅    |
| `memory/swap`                                 | 🟡 ³       | ✅    |
| `disk/logical/<mount>`                        | 🟡 ⁴       | ✅    |
| `disk/physical`, `disk/mount`                 | ❌          | ✅    |
| `interface/<name>`                            | 🟡 ⁵       | ✅    |
| `services`                                    | ✅          | ✅    |
| `processes`, counted by name or path          | 🟡 ⁹       | ✅    |
| `processes`, by user, command line, CPU, memory | ❌        | ✅    |
| `system`                                      | 🟡 ⁶       | ✅    |
| `user/count`, `user/list`                     | ✅          | ✅    |
| `plugins/<name>`                              | ✅ ⁷        | ✅ ⁷  |
| `windowscounters/`                            | ❌ ⁸        | ✅    |
| `logs/` (Windows event log)                   | ❌ ⁸        | ✅    |
| Backup token for rotation                     | ✅          | ✅    |

1. These answer UNKNOWN with a message saying so; without thresholds the options work. A threshold on an
   interface's `delta` value does work, since NSClient++ holds those as rates already.
2. Percentages of the last sample; NCPA reports milliseconds of CPU time since boot.
3. Without `swapped_in` and `swapped_out`.
4. Without `opts`, `max_file_length` and `max_path_length`, and without the pseudo file systems NCPA lists with a
   size of 0 (`cgroup2`, `/run/credentials/*`). On macOS the volumes the system hides (`/System/Volumes/Data`,
   `Preboot`, `VM`, `Update`) are left out too, so only `/` and the volumes the Finder shows are listed.
5. Without `dropin` and `dropout`. The values are per-second rates, not counters since boot, so without `delta`
   they differ from NCPA's. The Windows loopback interface is not listed.
6. Without `timezone` and `os_release`, and with one of `release` and `version` depending on the platform.
   `processor` is the architecture; NCPA's is what `uname -p` prints, and the CPU's name on Windows.
7. NCPA runs the files in its plugin directory. NSClient++ runs its queries, aliases and external scripts, and
   refuses arguments unless `allow arguments` is set.
8. The same data is reached through `plugins/check_pdh` and `plugins/check_eventlog`, with different arguments, so
   services that use these two nodes have to be rewritten.
9. The count and the status are the same, but the check has no "Processes Matched" list and no CPU or memory
   performance data. Names are matched with case, where NCPA ignores it, and on Windows a path can differ in case
   from NCPA's (`C:\WINDOWS\system32` against `C:\Windows\System32`).

The [NCPAServer reference](../reference/client/NCPAServer.md#differences-from-a-real-ncpa-agent) lists every
difference, down to rounding.

---

## How a check is written

|                                           | NSClient++ | NCPA  |
|-------------------------------------------|------------|-------|
| One number or range per threshold         | ✅          | ✅     |
| Threshold expressions over several values | ✅ ¹        | ❌     |
| Filter expression on what is checked      | ✅ ¹        | 🟡 ²  |
| Output text you define                    | ✅          | 🟡 ³  |
| Rename, rescale or drop performance data  | ✅          | 🟡 ³  |
| Rate between two polls                    | ✅ ⁴        | ✅ ⁴   |
| Averages over time                        | ✅ ⁵        | ❌     |
| Several checks in one result              | ✅          | ❌     |
| Aliases with fixed arguments on the host  | ✅          | ❌     |
| Real-time checks, fired by an event       | ✅ ⁶        | ❌     |
| Results cached for a later poll           | ✅          | ❌     |
| Try a check before defining the service   | ✅ ⁷        | ✅ ⁷   |

1. For example `warning=used > 90% and free < 10G` and `filter=type = 'fixed'`, on every filter check - not on
   helpers such as `check_multi`, or on external scripts.
2. Fixed parameters on some nodes: `service=` and `status=` on services, `name=`, `username=`, `cpu_percent=` and
   others on processes, `severity=`, `event_id=` and `logged_after=` on the event log.
3. `title=` replaces the name in the status line, `perfdata_label=` renames the performance data and `-u` scales
   byte values.
4. NCPA: `delta` on any counter, worked out between this poll and the last. NSClient++: network values are
   collected as rates.
5. NSClient++ samples once a second and takes any window (`time=5m`).
6. Event log, log files, CPU, memory and processes.
7. `nscp test` and the query page of the web interface; the API browser of NCPA's web GUI.

[Checks In Depth](../concepts/checks.md) describes the filter and threshold engine.

---

## Checks: operating system

A ✅ names the query or the API node. NCPA's nodes are the same on every platform it runs on, apart from the two
Windows nodes. Some NSClient++ queries exist on one platform only: [Data sources](../reference/data-sources.md)
says which.

|                              | NSClient++                    | NCPA                   |
|------------------------------|-------------------------------|------------------------|
| CPU load                     | ✅ `check_cpu`                 | ✅ `cpu/percent`        |
| Memory                       | ✅ `check_memory`              | ✅ `memory/virtual`     |
| Swap / page file             | ✅ `check_pagefile`            | ✅ `memory/swap`        |
| Disk space and inodes        | ✅ `check_drivesize`           | ✅ `disk/logical`       |
| Disk I/O                     | ✅ `check_disk_io`             | ✅ `disk/physical`      |
| Mounts and their options     | ✅ `check_mount`               | 🟡 ¹                   |
| S.M.A.R.T. attributes        | ✅ `check_smart`               | ❌                      |
| Files and directories        | ✅ `check_files`               | ❌                      |
| Services                     | ✅ `check_service`             | ✅ `services`           |
| Process count                | ✅ `check_process`             | ✅ `processes`          |
| Resource use per process     | ✅ `check_process`             | ✅ `processes`          |
| Uptime                       | ✅ `check_uptime`              | ✅ `system/uptime`      |
| Network interfaces           | ✅ `check_network`             | ✅ `interface`          |
| Logged-on users              | ✅ `check_users`               | ✅ `user/count`         |
| OS version                   | ✅ `check_os_version`          | 🟡 ¹                   |
| Performance counters         | ✅ `check_pdh`                 | ✅ `windowscounters`    |
| Event log                    | ✅ `check_eventlog`            | ✅ `logs`               |
| Text log files               | ✅ `check_logfile`             | ❌                      |
| WMI queries                  | ✅ `check_wmi`                 | ❌                      |
| Registry keys and values     | ✅ `check_registry_key`        | ❌                      |
| Scheduled tasks              | ✅ `check_tasksched`           | ❌                      |
| Pending updates and reboot   | ✅ `check_os_updates`          | ❌                      |
| Installed software           | ✅ `check_installed_software`  | ❌                      |
| Time synchronisation         | ✅ `check_w32time`             | ❌                      |
| Hardware, temperature, battery | ✅ `check_hardware`          | ❌                      |
| The agent's own health       | ✅ `check_nscp`                | 🟡 ²                   |

1. The node shows the value (`disk/mount`, `system/release`) but has no check that judges it.
2. `system/agent_version` reports the version.

## Checks: everything else

NCPA measures the operating system. Anything past it is a plugin you install in its plugin directory, usually the
same Nagios plugin the monitoring server would otherwise run itself. NSClient++ has these built in:

|                              | NSClient++                                                                  | NCPA |
|------------------------------|-----------------------------------------------------------------------------|------|
| Network services             | ✅ `check_ping`, `check_tcp`, `check_http`, `check_dns`, `check_ssh`, `check_ntp_offset` and others | ❌ |
| Web and application servers  | ✅ Apache, nginx, PHP-FPM, Tomcat, JVM, IIS                                  | ❌    |
| Certificates                 | ✅ `check_certificate`                                                       | ❌    |
| Host security                | ✅ firewall, antivirus, Defender, BitLocker, Secure Boot, local accounts, file permissions | ❌ |
| Databases                    | ✅ Microsoft SQL Server, MySQL / MariaDB                                     | ❌    |
| Virtualisation, containers   | ✅ Hyper-V, Proxmox VE, Docker, Kubernetes                                   | ❌    |
| Windows server roles         | ✅ Active Directory, failover cluster, Remote Desktop Services, DHCP, Network Policy Server | ❌ |

The [Reference](../reference/index.md) lists every NSClient++ query with its keywords.

---

## Extending

|                                       | NSClient++ | NCPA  |
|---------------------------------------|------------|-------|
| Runs any existing plugin or script    | ✅          | ✅     |
| Interpreter chosen by file extension  | ✅          | ✅     |
| PowerShell kept loaded between checks | ✅ ¹        | ❌     |
| Embedded scripting                    | ✅ ²        | ❌     |
| Compiled plugins                      | ✅ ³        | ❌     |
| Packaged extensions                   | ✅ ⁴        | ❌     |

1. With `CheckPowershell`; `CheckExternalScripts` starts a new PowerShell per check, as NCPA does.
2. Lua and Python.
3. C++ and .NET modules.
4. Zip modules.

See [Extending NSClient++](../extending/index.md).

---

## Security

|                                         | NSClient++ | NCPA  |
|-----------------------------------------|------------|-------|
| TLS on by default                       | ✅          | ✅     |
| Mutual TLS with a CA                    | ✅ ¹        | ❌     |
| Limit which addresses may connect       | ✅          | ✅     |
| Token rotation without downtime         | ✅          | ✅     |
| No credential until you set one         | ✅          | 🟡 ²  |
| Token stored hashed                     | ✅          | ❌     |
| Blocks an address after wrong tokens    | ✅          | ❌     |
| Limit which commands a caller may run   | ✅ ³        | ❌ ³   |
| Refuse arguments from the network       | ✅          | ❌     |
| Limit which paths a check may read      | ✅          | ❌     |
| Users and roles                         | ✅          | 🟡 ⁴  |
| Unprivileged service account by default | 🟡 ⁵       | 🟡 ⁵  |
| Secrets outside the configuration file  | ✅ ⁶        | ❌     |

1. On NRPE and the Icinga cluster protocol, among others. The NCPA API authenticates with its token in both
   products.
2. The stock `ncpa.cfg` ships with `community_string = mytoken`; the Windows installer asks for a token.
3. NSClient++: a policy per caller and query, and on the NCPA server the `plugins` setting. NCPA: a token holder
   reaches every node and every file in the plugin directory.
4. One token for the API and the web GUI, plus a password for the GUI's admin section that is unset by default.
5. Both run as LocalSystem on Windows unless you choose an account, and as an account of their own elsewhere:
   `nsclient` (`_nsclient` on macOS) and `nagios`.
6. Windows Credential Manager.

See [Securing NSClient++](../setup/securing.md), [Permissions](../concepts/permissions.md) and
[Restricting What A Check May Read](../concepts/check-access.md).

---

## Managing the agent

|                                         | NSClient++ | NCPA  |
|-----------------------------------------|------------|-------|
| Web interface on the host               | ✅          | ✅     |
| Live graphs in the web interface        | ✅          | ✅     |
| Live process list, event log tail       | ❌          | ✅     |
| History of the checks that ran          | 🟡 ¹       | ✅ ¹   |
| Settings edited in the web interface    | ✅          | 🟡 ²  |
| Configuration in text files             | ✅          | ✅     |
| Configuration in the registry or from a URL | ✅      | ❌     |
| Central management of many agents       | ✅ ³        | ❌ ³   |
| Host inventory                          | ✅ ⁴        | ❌     |
| Logs to the systemd journal (Linux)     | ✅          | ❌     |

1. NCPA keeps every check, active and passive, in a database for 30 days and lists them in its GUI. NSClient++
   keeps the checks that failed.
2. The logging, NRDP and Kafka settings, and the passive checks; not the listener, the token or the plugin
   settings.
3. NSClient++: [NSClient Fleet](../setup/fleet.md), a separate server. NCPA: its NRDS handler, which fetched
   configuration and plugins from the server, is switched off in this release. Nagios XI has its own tooling for
   deploying agents, which the sources read here do not cover.
4. [Facts](../concepts/facts.md), over REST and to Fleet.

See [Web interface](../setup/web-interface.md).

---

## Which one for which host?

- **A Nagios XI host on NCPA that works.** Nothing here says to change it. NCPA is the agent Nagios supports for
  XI, and the wizard, the graphs and the passive setup are built around it.
- **A host that needs more than the operating system checked** - SQL Server, Active Directory, certificates,
  Hyper-V, a log file. With NCPA each of those is a plugin to find, install and keep updated on the host; in
  NSClient++ they are queries.
- **A host moving from NCPA to NSClient++.** `nscp ncpa install` makes NSClient++ answer on port `5693`, and
  services on `cpu/`, `memory/`, `disk/logical/`, `interface/`, `services`, `processes`, `system/` and `user/`
  keep working. Services on `windowscounters/` and `logs/` have to be rewritten, and the plugins in NCPA's plugin
  directory have to be registered as external scripts. See the
  [NCPAServer reference](../reference/client/NCPAServer.md).
- **A host monitored by more than one system** - Nagios and Prometheus, or Nagios now and Icinga after a
  migration. NSClient++ serves all of them from one agent.
- **A host where the poller must not choose the arguments.** NSClient++ can refuse arguments, limit a caller to
  named queries and limit the paths a check reads. An NCPA token is all or nothing.
- **Solaris and AIX hosts.** Only NCPA has a package.
- **32-bit Windows, Windows before 10, Linux on arm64.** Only NSClient++ has a current build.
- **A host that reports to Kafka.** Only NCPA does that.
