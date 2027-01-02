# NSClient++ compared with SNClient

SNClient was written to take the place of NSClient++: it keeps the check names, the filter and threshold language
and the layout of the ini file. So the two agents look alike from the monitoring server, and differ in what is
around the checks. This page lists what each of them does, side by side, so you can tell which one a host needs.

- **NSClient++** is a monitoring agent with its own checks, written in C++. It speaks NRPE, NSCA, NRDP, REST,
  check_mk and others, serves a web interface and can be managed centrally.
- **SNClient**, the Secure Naemon Client, is the agent ConSol develops alongside OMD. It is written in Go as one binary,
  answers checks over NRPE and a REST API that follows the NSClient++ one, and carries the Prometheus
  `node_exporter` and `windows_exporter` with it.

To move a host from SNClient to NSClient++, see [Migrating from SNClient](../scenarios/migrating-from-snclient.md).

<!-- @formatter:off -->
!!! note "Where this comes from"
    The NSClient++ column describes this release. The SNClient column is taken from the public
    [SNClient repository](https://github.com/ConSol-Monitoring/snclient) - its README, documentation, changelog
    and stock `snclient.ini` - at version 1.02, as read in January 2027. That project moves on its own schedule,
    and a ❌ in its column means *not described there*, not *impossible*: both products run scripts, so anything
    can be added by hand. If a row is out of date, [open an issue](https://github.com/mickem/nscp/issues).
<!-- @formatter:on -->

**Legend:** ✅ supported out of the box · 🟡 partly, see the numbered note under the table · ❌ not provided

---

## Platform and packaging

|                                      | NSClient++   | SNClient |
|--------------------------------------|--------------|----------|
| Windows, x64                         | ✅ ¹          | ✅ ¹      |
| Windows, 32-bit                      | ✅ ¹          | ✅ ¹      |
| Windows, arm64                       | 🟡 ⁷         | ✅        |
| Windows XP / Server 2003             | 🟡 ²         | ❌        |
| Linux, x86-64 and arm64              | ✅            | ✅        |
| Linux, 32-bit x86 and ppc64le        | ❌            | ✅        |
| macOS, Apple silicon                 | 🟡 ³         | ✅ ³      |
| macOS, Intel                         | ❌            | ✅        |
| FreeBSD                              | ❌            | ✅        |
| One binary, no runtime to install    | 🟡 ⁴         | ✅        |
| Windows installer with a silent mode | ✅ MSI        | ✅ MSI    |
| winget                               | ✅            | ✅        |
| Linux packages (`.deb`, `.rpm`)      | ✅            | ✅        |
| Linux package repository (apt, yum)  | ❌            | ✅ ⁵      |
| Signed Windows binaries              | ✅            | ✅        |
| SBOM and build attestation           | ✅            | ❌        |
| Updates itself                       | ❌ ⁶          | ✅ ⁶      |
| License                              | Apache / GPL | MIT      |

1. NSClient++: Windows 7 / Server 2008 R2 and later. SNClient: Windows 10 / Server 2016 and later.
2. A legacy build that is installed by hand.
3. NSClient++: experimental, with fewer checks than on Linux. SNClient: macOS 13 and later. Neither package is
   signed.
4. A native service with its modules as separate libraries, all in the package.
5. The ConSol software repository. Arch Linux has community packages in the AUR.
6. SNClient can fetch and install a newer release on a schedule, from GitHub or a URL of your own, and restart.
   It is off by default. NSClient++ reports that a newer release exists (`check_nscp_update`) and leaves the
   installing to you; its web interface lists what an upgrade changes for the modules the agent runs.
7. Without the embedded Python scripts, and the Visual C++ runtime for ARM64 has to be installed first.

See [Supported platforms](../setup/supported-platforms.md) and [Installing](../setup/installing.md).

---

## Talking to the monitoring server

|                                              | NSClient++ | SNClient |
|----------------------------------------------|------------|----------|
| NRPE                                         | ✅          | ✅        |
| Checks over REST (`check_snclient`, `check_nsc_web`) | ✅ ¹ | ✅        |
| Prometheus: the host's metrics               | ✅ ²        | ✅ ²      |
| Prometheus: the agent's own metrics          | ✅          | ✅        |
| `node_exporter` / `windows_exporter` included | ❌         | ✅        |
| Fronts other Prometheus exporters            | ✅ ³        | ✅ ³      |
| Starts those exporters and restarts them     | ❌          | ✅ ³      |
| Checks on its own schedule, results sent in  | ✅ ⁴        | ❌        |
| NSCA, NSCA-NG                                | ✅          | ❌ ⁵      |
| NRDP                                         | ✅          | ❌ ⁵      |
| check_mk                                     | ✅          | ❌ ⁵      |
| Legacy `check_nt`                            | ✅          | ❌ ⁵      |
| Metrics to Graphite                          | ✅          | ❌ ⁵      |
| Results by SMTP                              | ✅          | ❌ ⁵      |
| Metrics to collectd, Elasticsearch; results to syslog | ✅ | ❌        |
| Icinga cluster protocol                      | ✅          | ❌        |
| NCPA API                                     | ✅          | ❌        |
| Mod-Gearman worker                           | ✅          | ❌        |
| REST API past running checks                 | ✅          | 🟡 ⁶     |

1. The `/query/<command>` route those plugins call is deprecated in NSClient++ and needs a user whose role grants
   the `legacy` permission; `/api/v1/queries/<command>/commands/execute` is served by both.
2. NSClient++ publishes what its own collectors measure on `/api/v2/openmetrics`. SNClient passes through the
   exporter it carries, on `/node/metrics`; the module is off by default.
3. NSClient++: the `PrometheusExporters` module, still marked experimental, serves an exporter that listens on
   loopback at `/api/v2/exporters/<name>/metrics`, behind the agent's TLS and login; you install the exporter as
   a service. SNClient: managed exporters, which it starts, restarts above a memory limit and publishes under a
   URL prefix, and an `exporter_exporter` proxy for those it does not start.
4. The `Scheduler` module, submitting through any of the clients.
5. Listed in the SNClient README under "Not gonna happen", with embedded Lua and Python and a web interface.
6. An optional admin module with its own password: reload, log level and log file, replacing the certificate,
   a CSR, installing an update. There is also an inventory of what the checks see, as JSON.

---

## How a check is written

The language is the same: `filter=`, `warning=` and `critical=` take expressions over the keywords of the check,
and `top-syntax`, `detail-syntax`, `ok-syntax`, `empty-syntax` and `perf-syntax` shape the output.

|                                           | NSClient++ | SNClient |
|-------------------------------------------|------------|----------|
| Threshold expressions over several values | ✅          | ✅        |
| Filter expression on what is checked      | ✅          | ✅ ¹      |
| Output text you define                    | ✅          | ✅        |
| Rename, rescale or drop performance data  | ✅          | ✅ ²      |
| Averages over time                        | ✅          | ✅        |
| Several checks in one result              | ✅          | ✅        |
| Aliases with fixed arguments on the host  | ✅          | ✅        |
| Real-time checks, fired by an event       | ✅ ³        | ❌        |
| Results cached for a later poll           | ✅          | ❌        |
| Try a check on the host                   | ✅ ⁴        | ✅ ⁴      |

1. Not on its built-in plugins (`check_http`, `check_tcp`, `check_dns`, `check_ssh`), which take the arguments of
   the monitoring-plugins they are modelled on.
2. `perf-config` in both. SNClient applies the first rule that matches and has a `magic` factor of its own.
3. Event log, log files, CPU, memory and processes.
4. `nscp test` and the query page of the web interface; `snclient run <check>`.

The same command line does not always give the same answer. SNClient lists where it departs on purpose in its
[compatibility notes](https://github.com/ConSol-Monitoring/snclient/blob/main/docs/compatibility/_index.md): byte
values in performance data are always in bytes, `G` means 1000³ and `GiB` 1024³, `check_drivesize` is UNKNOWN when
a drive it was given does not exist, and `check_files` has one metric per timestamp with a `timezone=` argument.

[Checks In Depth](../concepts/checks.md) describes the NSClient++ filter and threshold engine.

---

## Checks: operating system

A ✅ names the query. Some queries exist on one platform only: [Data sources](../reference/data-sources.md) says
which for NSClient++, the check's own page for SNClient.

|                              | NSClient++                    | SNClient                   |
|------------------------------|-------------------------------|----------------------------|
| CPU load                     | ✅ `check_cpu`                 | ✅ `check_cpu`              |
| CPU time by kind             | ✅ `check_cpu_utilization`     | ✅ `check_cpu_utilization`  |
| Load average                 | ✅ `check_load`                | ✅ `check_load`             |
| Memory                       | ✅ `check_memory`              | ✅ `check_memory`           |
| Page file, swap activity     | ✅ `check_pagefile`, `check_swap_io` | ✅ `check_pagefile`, `check_swap_io` |
| Disk space                   | ✅ `check_drivesize`           | ✅ `check_drivesize`        |
| Disk I/O                     | ✅ `check_disk_io`             | ✅ `check_drive_io`         |
| Mounts and their options     | ✅ `check_mount`               | ✅ `check_mount`            |
| S.M.A.R.T. attributes        | ✅ `check_smart`               | ❌                          |
| Files and directories        | ✅ `check_files`               | ✅ `check_files`            |
| Services                     | ✅ `check_service`             | ✅ `check_service`          |
| Processes                    | ✅ `check_process`             | ✅ `check_process`          |
| Uptime                       | ✅ `check_uptime`              | ✅ `check_uptime`           |
| Network interfaces           | ✅ `check_network`             | ✅ `check_network`          |
| TCP connections              | ✅ `check_connections`         | ✅ `check_connections`      |
| Kernel counters              | ✅ `check_kernel_stats`        | ✅ `check_kernel_stats`     |
| Pressure stall information   | ✅ `check_pressure`            | ❌                          |
| Logged-on users              | ✅ `check_users`               | ❌                          |
| OS version                   | ✅ `check_os_version`          | ✅ `check_os_version`       |
| Pending updates              | ✅ `check_os_updates`          | ✅ `check_os_updates`       |
| Pending reboot               | ✅ `check_pending_reboot`      | ❌                          |
| Installed software           | ✅ `check_installed_software`  | ❌                          |
| Time synchronisation         | ✅ `check_ntp_offset`, `check_w32time` | ✅ `check_ntp_offset` |
| Temperature                  | ✅ `check_temperature`         | ✅ `check_temperature`      |
| Hardware, sensors, battery   | ✅ `check_hardware`            | ❌                          |
| Performance counters         | ✅ `check_pdh`                 | ✅ `check_pdh`              |
| Event log                    | ✅ `check_eventlog`            | ✅ `check_eventlog`         |
| Text log files               | ✅ `check_logfile`             | ✅ `check_logfile`          |
| WMI queries                  | ✅ `check_wmi`                 | ✅ `check_wmi`              |
| Registry keys and values     | ✅ `check_registry_key`        | ❌                          |
| Scheduled tasks              | ✅ `check_tasksched`           | ✅ `check_tasksched`        |
| Mail queue                   | ❌                             | ✅ `check_mailq`            |
| OMD sites                    | ❌                             | ✅ `check_omd`              |
| The agent's own version      | ✅ `check_nscp_version`        | ✅ `check_snclient_version` |
| Another agent, over REST     | ✅ `check_remote_nscp`         | ✅ `check_snclient`         |

## Checks: everything else

|                              | NSClient++                                                                  | SNClient |
|------------------------------|-----------------------------------------------------------------------------|----------|
| Network services             | ✅ `check_ping`, `check_tcp`, `check_http`, `check_dns`, `check_ssh` and others | ✅ `check_ping`, `check_tcp`, `check_http`, `check_dns`, `check_ssh` |
| Certificates                 | ✅ `check_certificate`                                                       | 🟡 ¹     |
| Web and application servers  | ✅ Apache, nginx, PHP-FPM, Tomcat, JVM, IIS                                  | ❌        |
| Host security                | ✅ firewall, antivirus, Defender, BitLocker, Secure Boot, local accounts, file permissions | ❌ |
| Databases                    | ✅ Microsoft SQL Server, MySQL / MariaDB                                     | ❌        |
| Virtualisation, containers   | ✅ Hyper-V, Proxmox VE, Docker, Kubernetes                                   | ❌        |
| Windows server roles         | ✅ Active Directory, failover cluster, Remote Desktop Services, DHCP, Network Policy Server | ❌ |

1. The expiry of the certificate a server presents, with `check_http -C`. NSClient++ also reads certificate stores
   and files.

The [Reference](../reference/index.md) lists every NSClient++ query with its keywords.

---

## Extending

|                                       | NSClient++ | SNClient |
|---------------------------------------|------------|----------|
| Runs any existing plugin or script    | ✅          | ✅        |
| Interpreter chosen by file extension  | ✅          | ✅        |
| PowerShell kept loaded between checks | ✅ ¹        | ❌        |
| Embedded scripting                    | ✅ ²        | ❌ ³      |
| Compiled plugins                      | ✅ ⁴        | ❌        |
| Packaged extensions                   | ✅ ⁵        | ❌        |

1. With `CheckPowershell`; `CheckExternalScripts` starts a new PowerShell per check, as SNClient does.
2. Lua and Python.
3. Ruled out in its README.
4. C++ and .NET modules.
5. Zip modules.

See [Extending NSClient++](../extending/index.md).

---

## Security

|                                         | NSClient++ | SNClient |
|-----------------------------------------|------------|----------|
| TLS on by default                       | ✅          | ✅        |
| Mutual TLS with a CA                    | ✅          | ✅        |
| Limit which addresses may connect       | ✅          | ✅        |
| No credential until you set one         | ✅          | ✅ ¹      |
| Password stored hashed                  | ✅ ²        | ✅ ²      |
| Refuse arguments from the network       | ✅          | ✅ ³      |
| Users and roles                         | ✅          | 🟡 ⁴     |
| Limit which commands a caller may run   | ✅          | ❌ ⁵      |
| Limit which paths a check may read      | ✅          | 🟡 ⁶     |
| Unprivileged service account by default | 🟡 ⁷       | 🟡 ⁷     |
| Secrets outside the configuration file  | ✅ ⁸        | 🟡 ⁸     |

1. The stock password is `CHANGEME`, and a login is refused while it is.
2. NSClient++: salted PBKDF2. SNClient: `SHA256:` followed by the digest of the password, when you store it that
   way with `snclient hash`.
3. `allow arguments` in both. The stock SNClient configuration allows them on its own checks and refuses them on
   external scripts.
4. One password for running checks and another for the admin module.
5. Checks are switched on and off per module for every caller.
6. `allowed pattern` for `check_logfile`; the other checks read what the account can.
7. NSClient++ runs as LocalSystem on Windows unless you choose an account, and as `nsclient` (`_nsclient` on
   macOS) elsewhere. SNClient's systemd unit runs it as `snclient`; the sources read here do not say which
   account its Windows service uses.
8. NSClient++: Windows Credential Manager. SNClient: `$ENV{NAME}` in the ini file reads an environment variable.

See [Securing NSClient++](../setup/securing.md), [Permissions](../concepts/permissions.md) and
[Restricting What A Check May Read](../concepts/check-access.md).

---

## Managing the agent

|                                         | NSClient++ | SNClient |
|-----------------------------------------|------------|----------|
| Web interface on the host               | ✅          | ❌ ¹      |
| Settings edited in the web interface    | ✅          | ❌        |
| Configuration in text files             | ✅          | ✅        |
| Configuration fetched from a URL        | ✅          | ✅ ²      |
| Configuration in the registry           | ✅          | ❌        |
| Environment variables in the configuration | ❌       | ✅        |
| Updates itself                          | ❌          | ✅        |
| Central management of many agents       | ✅ ³        | 🟡 ³     |
| Host inventory                          | ✅ ⁴        | ✅ ⁴      |

1. Ruled out in its README.
2. HTTPS includes, cached on the host so the agent starts when the server is away.
3. NSClient++: [NSClient Fleet](../setup/fleet.md), a separate server. SNClient: every agent includes the same
   configuration from a web server and updates itself from a URL you name.
4. NSClient++: [Facts](../concepts/facts.md), over REST and to Fleet. SNClient: `/api/v1/inventory`, what its
   checks see.

See [Web interface](../setup/web-interface.md).

---

## Which one for which host?

- **An OMD or Naemon site that polls over NRPE or `check_snclient`.** Both agents answer it with the same check
  names. SNClient is the one OMD documents and ConSol supports.
- **A host that needs more than the operating system checked** - SQL Server, Active Directory, Hyper-V, Docker,
  BitLocker. In NSClient++ those are queries; with SNClient each is a script to find, install and keep updated on
  the host.
- **A host that reports by itself** - NSCA, NRDP, a result when an event is logged, metrics pushed to Graphite.
  Only NSClient++ sends; SNClient answers when asked.
- **A host scraped by Prometheus with `node_exporter` or `windows_exporter` dashboards.** SNClient carries those
  exporters and keeps them running. NSClient++ can put an exporter you install behind its own port and login, and
  has metrics of its own, under other names, on `/api/v2/openmetrics`.
- **A host where someone has to look at the agent** - see what it measures, change a setting, try a check.
  NSClient++ has a web interface and a REST API for that; SNClient has its ini file and command line.
- **A host where callers must not all get the same access.** NSClient++ has users, roles and a policy per query.
  An SNClient password runs every check that is switched on.
- **Agents that must keep themselves current.** SNClient can install its own updates; NSClient++ is updated by
  your package tooling.
- **FreeBSD, macOS on Intel, 32-bit or ppc64le Linux.** Only SNClient has a build.
- **Windows before 10 / Server 2016.** Only NSClient++ has a current build.
