# NSClient++ compared with the Icinga agents

Three pieces of software can sit on a Windows host that an Icinga 2 master monitors. This page lists what each of
them does, side by side, so you can tell which one a host needs - or whether it needs two of them.

| Product                 | What it is                                                                                                                                                                              |
|-------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| **NSClient++**          | A monitoring agent with its own checks, written in C++. Speaks NRPE, NSCA, REST, check_mk and others, and the Icinga cluster protocol through its `IcingaAgent` module.                   |
| **Icinga 2 agent**      | The Icinga 2 daemon itself, installed on the host in the agent role. It connects the host to the master and runs whatever plugin the master names. On Windows it ships a dozen plugins.    |
| **Icinga for Windows**  | A set of PowerShell modules: a framework, a plugin collection and add-on plugin packs. It supplies the checks; the Icinga 2 agent normally stays installed next to it as the transport.   |

So the two Icinga products are usually run **together**: the agent carries the connection, Icinga for Windows
provides the checks. The Icinga for Windows column below describes that setup. Its newer PowerShell-only mode
connects to the master without the Icinga 2 agent; the rows on the cluster protocol do not cover it. NSClient++ can
take the place of both, see
[Migrating from the Icinga 2 Windows Agent](scenarios/migrating-from-icinga-agent.md).

<!-- @formatter:off -->
!!! note "Where this comes from"
    The NSClient++ columns describe this release. The Icinga columns are taken from the public documentation of
    [Icinga 2](https://github.com/Icinga/icinga2/tree/master/doc), the
    [Icinga PowerShell Framework](https://github.com/Icinga/icinga-powershell-framework/tree/master/doc) and its
    plugin repositories, as read in December 2026. Those projects move on their own schedule, and a ❌ in their
    columns means *not described there*, not *impossible*: all three products run scripts, so anything can be added
    by hand. If a row is out of date, [open an issue](https://github.com/mickem/nscp/issues).
<!-- @formatter:on -->

**Legend:** ✅ supported out of the box · 🟡 partly, see the note · ❌ not provided

---

## Platform and packaging

|                                             | NSClient++                                 | Icinga 2 agent                       | Icinga for Windows                    |
|---------------------------------------------|--------------------------------------------|--------------------------------------|---------------------------------------|
| Windows                                     | ✅ Windows 7 / Server 2008 R2 and later     | ✅                                    | ✅ Windows 8 / Server 2012 and later   |
| Windows XP / Server 2003                    | 🟡 legacy build, installed by hand          | ❌                                    | ❌                                     |
| Linux                                       | ✅ `.deb` and `.rpm`                        | ✅                                    | ❌                                     |
| macOS                                       | 🟡 experimental, Apple silicon only         | ❌ no package                         | ❌                                     |
| Implementation                              | Native C++ service                         | Native C++ service                   | PowerShell modules                    |
| Runtime the host must have                  | Visual C++ runtime (in the installer)      | .NET Framework 4.6                   | PowerShell 4.0 (5.1 recommended), .NET Framework 4.0 |
| Windows installer                           | ✅ MSI, silent install with properties      | ✅ MSI                                | 🟡 PowerShell installer and its own repositories |
| One package for agent and checks            | ✅                                          | 🟡 plugins on Windows only            | ❌ framework, plugins and add-ons are separate components |
| Updates itself from a repository            | ❌ (`check_nscp_update` reports a new release) | ❌                                | ✅ repository manager, `Update-Icinga`  |
| SBOM and build attestation for each release | ✅                                          | ❌                                    | ❌                                     |
| License                                     | Apache-2.0 or GPL-2.0                      | GPL-2.0 or later                     | MIT                                   |

See [Supported platforms](setup/supported-platforms.md) and [Installing](setup/installing.md).

---

## Talking to the monitoring server

|                                                          | NSClient++                                    | Icinga 2 agent                  | Icinga for Windows                          |
|----------------------------------------------------------|-----------------------------------------------|---------------------------------|---------------------------------------------|
| Icinga cluster protocol (JSON-RPC, port `5665`)          | ✅ `IcingaAgent` (experimental)                | ✅                               | 🟡 the Icinga 2 agent, or its PowerShell-only mode |
| Checks run on the host when the master asks (`command_endpoint`) | ✅                                    | ✅                               | ✅ through the Icinga 2 agent                |
| The agent connects out to its parent                     | ✅                                             | ✅                               | ❌                                           |
| The parent connects in to the agent                      | ❌                                             | ✅                               | ❌                                           |
| Two parents (a zone with two masters or satellites)      | ❌ one connection                              | ✅                               | ❌                                           |
| Certificate signed by the Icinga CA, ticket or on demand | ✅                                             | ✅                               | ❌                                           |
| Certificate renewed by the master                        | ✅                                             | ✅                               | ❌                                           |
| Takes over an existing agent's certificate and endpoint  | ✅ `nscp icinga-agent import`                  | not applicable                  | ❌                                           |
| Receives Icinga configuration from the master (`zones.d`) | ❌ none is needed                             | ✅                               | ❌                                           |
| Schedules its own checks while the master is away, and replays them | 🟡 `Scheduler` with a passive channel, not on the cluster protocol | ✅ with config sync | ❌                          |
| Runs event commands and notifications for the master     | ❌ check queries only                          | ✅                               | ❌                                           |
| Answers the ITL's `*-windows` commands                   | ✅ translated to its own queries               | ✅ its bundled plugins           | ❌                                           |
| Answers the ITL's `nscp-local` commands                  | ✅                                             | 🟡 needs NSClient++ installed    | ❌                                           |
| Answers the ITL's `ifw-api` command                      | ✅ over the cluster connection                 | ❌                               | ✅ its REST API, port `5668`                 |
| Passive results to the Icinga 2 REST API                 | ✅ `IcingaClient`                              | ❌                               | ❌                                           |
| NRPE server and client                                   | ✅                                             | ❌                               | ❌                                           |
| NSCA, NSCA-NG and NRDP (passive results)                 | ✅                                             | ❌                               | ❌                                           |
| check_mk agent protocol                                  | ✅                                             | ❌                               | ❌                                           |
| Mod-Gearman worker (Naemon, Nagios Core)                 | ✅ (experimental)                              | ❌                               | ❌                                           |
| Nagios NCPA API                                          | ✅ (experimental)                              | ❌                               | ❌                                           |
| Legacy `check_nt`                                        | ✅                                             | ❌                               | ❌                                           |
| REST API for running checks                              | ✅ users, roles and TLS                        | ✅ the Icinga 2 API              | ✅ a whitelist of commands, the agent's certificates |
| Prometheus / OpenMetrics endpoint                        | ✅ `/api/v2/openmetrics`                       | ❌                               | ❌                                           |
| Metrics to Graphite, collectd, Elasticsearch             | ✅                                             | 🟡 the daemon's writers, normally enabled on the master | ❌                   |
| Results to syslog or SMTP                                | ✅                                             | ❌                               | ❌                                           |
| Works with a monitoring server that is not Icinga        | ✅ Nagios, Naemon, Op5, Checkmk, Prometheus    | ❌                               | ❌                                           |

On the cluster protocol the Icinga 2 agent is the complete implementation and NSClient++ implements the part an
agent needs to run checks. [Does the host fit?](scenarios/migrating-from-icinga-agent.md#before-you-start-does-the-host-fit)
lists what that leaves out; [Native Icinga 2 Agent](scenarios/icinga-agent.md) describes the module.

---

## How a check is written

|                                                           | NSClient++                                     | Icinga 2 agent                    | Icinga for Windows                       |
|-----------------------------------------------------------|------------------------------------------------|-----------------------------------|------------------------------------------|
| Thresholds as one number or range per side                | ✅                                              | ✅                                 | ✅                                        |
| Thresholds as expressions over several values (`used > 90% and free < 10G`) | ✅                           | ❌                                 | ❌                                        |
| A filter choosing what is checked (`filter=type = 'fixed'`) | ✅ every check                               | 🟡 include / exclude lists         | 🟡 include / exclude arguments            |
| Output text you define (`top-syntax`, `detail-syntax`)    | ✅                                              | ❌                                 | 🟡 verbosity levels                       |
| Performance data you rename, rescale or drop              | ✅ `perf-config`                                | ❌                                 | ❌                                        |
| Averages over time instead of one sample                  | ✅ 1 Hz collector, any window (`time=5m`)       | ❌                                 | ✅ background daemon, `-ThresholdInterval` |
| Several checks combined into one result                   | ✅ `check_multi`                                | ❌ done on the master              | ❌ done on the master                     |
| Arguments fixed on the host under a new name (aliases)    | ✅                                              | ❌                                 | ❌                                        |
| Real-time checks that fire on an event, not on a schedule | ✅ event log, log files, CPU, memory, processes | ❌                                 | ❌                                        |
| Results cached on the host for a later poll               | ✅ `SimpleCache`                                | ❌                                 | ❌                                        |
| An interactive shell to try a check                       | ✅ `nscp test`                                  | 🟡 run the plugin by hand          | ✅ the `icinga` PowerShell shell          |

[Checks In Depth](concepts/checks.md) describes the filter and threshold engine.

---

## Checks: operating system

A ✅ names the query or plugin. For the Icinga 2 agent these are the Windows plugins it installs (`check_disk.exe`
and so on, the ITL's `*-windows` commands); the Icinga documentation marks them as deprecated in favour of the
PowerShell plugins and due for removal in Icinga 2.18. On Linux the Icinga 2 agent ships no plugins and uses the
distribution's `monitoring-plugins`.

|                                          | NSClient++                               | Icinga 2 agent           | Icinga for Windows                     |
|------------------------------------------|------------------------------------------|--------------------------|----------------------------------------|
| CPU load                                 | ✅ `check_cpu`                            | ✅ `load-windows`         | ✅ `Invoke-IcingaCheckCPU`              |
| Memory                                   | ✅ `check_memory`                         | ✅ `memory-windows`       | ✅ `Invoke-IcingaCheckMemory`           |
| Page file                                | ✅ `check_pagefile`                       | ✅ `swap-windows`         | ✅ in `Invoke-IcingaCheckMemory`        |
| Disk space                               | ✅ `check_drivesize`                      | ✅ `disk-windows`         | ✅ `Invoke-IcingaCheckUsedPartitionSpace` |
| Disk health and I/O                      | ✅ `check_disk_health`, `check_disk_io`, `check_smart` | ❌          | ✅ `Invoke-IcingaCheckDiskHealth`       |
| Storage Spaces pools                     | ✅ `check_storagepool`                    | ❌                        | ✅ `Invoke-IcingaCheckStoragePool`      |
| Multipath I/O (MPIO) paths               | ❌                                        | ❌                        | ✅ `Invoke-IcingaCheckMPIO`             |
| Volume shadow copies                     | ✅ `check_shadowcopy`                     | ❌                        | ❌                                      |
| UNC path / share free space              | ✅ `check_uncpath`                        | ❌                        | ✅ `Invoke-IcingaCheckUNCPath`          |
| SMB shares and SMB client                | ✅ `check_share`, `check_smb_client`      | ❌                        | ❌                                      |
| Files and directories (count, age, size) | ✅ `check_files`, `check_single_file`     | 🟡 `file-age-windows`     | ✅ `Invoke-IcingaCheckDirectory`        |
| File checksum                            | ✅ `check_files` (MD5, SHA-1 to SHA-512)  | ❌                        | ✅ `Invoke-IcingaCheckCheckSum`         |
| Services                                 | ✅ `check_service`                        | ✅ `service-windows`      | ✅ `Invoke-IcingaCheckService`          |
| Processes: count                         | ✅ `check_process`                        | ✅ `procs-windows`        | ✅ `Invoke-IcingaCheckProcessCount`     |
| Processes: resource use of each          | ✅ `check_process`                        | ❌                        | ✅ `Invoke-IcingaCheckProcess`          |
| Process history (what has run)           | ✅ `check_process_history`                | ❌                        | ❌                                      |
| Uptime                                   | ✅ `check_uptime`                         | ✅ `uptime-windows`       | ✅ `Invoke-IcingaCheckUptime`           |
| Network interfaces                       | ✅ `check_network`                        | ✅ `network-windows`      | ✅ `Invoke-IcingaCheckNetworkInterface` |
| Performance counters                     | ✅ `check_pdh`                            | ✅ `perfmon-windows`      | ✅ `Invoke-IcingaCheckPerfCounter`      |
| WMI queries                              | ✅ `check_wmi`                            | ❌                        | ❌                                      |
| Registry keys and values                 | ✅ `check_registry_key`, `check_registry_value` | ❌                  | ❌                                      |
| Event log                                | ✅ `check_eventlog`                       | ❌                        | ✅ `Invoke-IcingaCheckEventlog`         |
| Text log files and CSV                   | ✅ `check_logfile`, `check_csv`           | ❌                        | ❌                                      |
| Scheduled tasks                          | ✅ `check_tasksched`                      | ❌                        | ✅ `Invoke-IcingaCheckScheduledTask`    |
| Windows updates                          | ✅ `check_os_updates`, `check_patch_age`  | ✅ `update-windows`       | ✅ `Invoke-IcingaCheckUpdates`          |
| Pending reboot                           | ✅ `check_pending_reboot`                 | 🟡 in `update-windows`    | ❌                                      |
| OS version and installed software        | ✅ `check_os_version`, `check_installed_software` | ❌                | ❌                                      |
| Hardware inventory, BIOS serial          | ✅ `check_hardware`                       | ❌                        | ✅ `Invoke-IcingaCheckBiosSerial`       |
| Time synchronisation                     | ✅ `check_w32time`, `check_ntp_offset`    | ❌                        | ✅ `Invoke-IcingaCheckTimeSync`         |
| Temperature, battery, GPU, CPU frequency | ✅                                        | ❌                        | ❌                                      |
| Print queues and jobs                    | ✅ `check_printqueue`, `check_printjobs`  | ❌                        | ❌                                      |
| The agent's own health and version       | ✅ `check_nscp`, `check_nscp_version`     | ✅ `icinga`, `cluster-zone` | ❌                                    |

## Checks: network

|                                          | NSClient++                               | Icinga 2 agent           | Icinga for Windows                     |
|------------------------------------------|------------------------------------------|--------------------------|----------------------------------------|
| Ping (ICMP)                              | ✅ `check_ping`                           | ✅ `ping-windows`         | ✅ `Invoke-IcingaCheckICMP`             |
| TCP port                                 | ✅ `check_tcp`                            | ❌                        | ✅ `Invoke-IcingaCheckTCP`              |
| HTTP status, time and content            | ✅ `check_http`                           | ❌                        | ✅ `Invoke-IcingaCheckHTTPStatus`       |
| Values in a JSON response                | ✅ `check_http` with `json-path`          | ❌                        | ✅ `Invoke-IcingaCheckHttpJsonResponse` |
| DNS, SSH, RADIUS, domain expiry          | ✅ `check_dns`, `check_ssh`, `check_radius`, `check_domain` | ❌     | ❌                                      |
| Connection counts                        | ✅ `check_connections`                    | ❌                        | ❌                                      |
| Apache, nginx, PHP-FPM, Tomcat, JVM status | ✅                                      | ❌                        | ❌                                      |

## Checks: security

|                                          | NSClient++ (`CheckSecurity`, experimental) | Icinga 2 agent         | Icinga for Windows                     |
|------------------------------------------|------------------------------------------|--------------------------|----------------------------------------|
| Certificate expiry and trust             | ✅ `check_certificate`                    | ❌                        | ✅ `Invoke-IcingaCheckCertificate`      |
| Firewall profiles                        | ✅ `check_firewall`                       | ❌                        | ✅ `Invoke-IcingaCheckFirewall`         |
| Firewall rules                           | ✅ `check_firewall_rules`                 | ❌                        | ❌                                      |
| Network location awareness (NLA)         | ✅ `check_nla`                            | ❌                        | ✅ `Invoke-IcingaCheckNLA`              |
| Logged-on users                          | ✅ `check_users`                          | ✅ `users-windows`        | ✅ `Invoke-IcingaCheckUsers`            |
| Antivirus and Microsoft Defender         | ✅ `check_antivirus`, `check_defender`    | ❌                        | ❌                                      |
| BitLocker and Secure Boot                | ✅ `check_bitlocker`, `check_secureboot`  | ❌                        | ❌                                      |
| Local accounts and group membership      | ✅ `check_local_accounts`, `check_group_members` | ❌                 | ❌                                      |
| Windows activation                       | ✅ `check_activation`                     | ❌                        | ❌                                      |
| File ownership and permissions           | ✅ `check_file_security`                  | ❌                        | ❌                                      |

## Checks: applications and server roles

The Icinga for Windows plugins in this table are add-on packs, installed separately from the base plugins. Most of
the NSClient++ modules here are marked experimental.

|                                          | NSClient++                               | Icinga 2 agent           | Icinga for Windows                     |
|------------------------------------------|------------------------------------------|--------------------------|----------------------------------------|
| Microsoft SQL Server                     | ✅ 13 queries: health, databases, backups, jobs, blocking, waits, tempdb, availability groups, counters, custom queries | ❌ | ✅ 4 plugins: health, backup status, resources, performance counters |
| MySQL / MariaDB                          | ✅ `check_mysql`, `check_mysql_query`     | ❌                        | ❌                                      |
| Hyper-V host, VMs, checkpoints, over-commitment, switches | ✅ 4 queries            | ❌                        | ✅ 7 plugins                            |
| Hyper-V through Virtual Machine Manager  | ❌                                        | ❌                        | ✅ `Invoke-IcingaCheckHyperVVMM`        |
| Failover cluster: nodes, groups, resources, networks | ✅ 4 queries                 | ❌                        | ✅ `ClusterHealth`, `ClusterNetwork`    |
| Cluster shared volumes: free space       | ❌                                        | ❌                        | ✅ `Invoke-IcingaCheckClusterSharedVolume` |
| IIS: sites, application pools, worker processes, queues | ✅ 4 queries              | ❌                        | ✅ 2 plugins: health, application pools |
| Active Directory: replication, secure channel, KDC | ✅ `CheckActiveDirectory`      | ❌                        | ❌                                      |
| Remote Desktop Services                  | ✅ 4 queries                              | ❌                        | ❌                                      |
| DHCP server and scopes                   | ✅                                        | ❌                        | ❌                                      |
| Network Policy Server (RADIUS)           | ✅                                        | ❌                        | ❌                                      |
| Docker                                   | ✅ `CheckDocker`                          | ❌                        | ❌                                      |
| Kubernetes                               | ✅ `CheckKubernetes`                      | ❌                        | ❌                                      |
| Proxmox VE                               | ✅ `CheckProxmox`                         | ❌                        | ❌                                      |

The [Reference](reference/index.md) lists every NSClient++ query with its keywords.

---

## Extending

|                                                        | NSClient++                                 | Icinga 2 agent                 | Icinga for Windows                  |
|--------------------------------------------------------|--------------------------------------------|--------------------------------|-------------------------------------|
| Runs any existing plugin or script (exe, batch, VBScript) | ✅ `CheckExternalScripts`               | ✅                              | ❌ PowerShell plugins                |
| PowerShell checks                                      | ✅ external scripts, or hosted in-process (`CheckPowershell`) | ✅ a new PowerShell per check | ✅ native, kept loaded by its service |
| A library for writing checks in PowerShell             | ❌                                          | ❌                              | ✅ the framework's cmdlets           |
| Embedded scripting                                     | ✅ Lua and Python                           | 🟡 the Icinga DSL               | ❌                                   |
| Compiled plugins                                       | ✅ C++ and .NET modules                     | ❌                              | ❌                                   |
| Packaged extensions                                    | ✅ zip modules                              | ❌                              | ✅ components from a repository      |

See [Extending NSClient++](extending/index.md).

---

## Security

|                                                        | NSClient++                                 | Icinga 2 agent                 | Icinga for Windows                  |
|--------------------------------------------------------|--------------------------------------------|--------------------------------|-------------------------------------|
| TLS on every network protocol                          | ✅ (not legacy `check_nt`; NSCA has its own encryption) | ✅                              | ✅                                   |
| Mutual TLS with a CA                                   | ✅                                          | ✅ always                       | ✅ the agent's certificates          |
| Limit which commands a caller may run                  | ✅ a policy per caller and query            | 🟡 `accept_commands` on or off  | ✅ REST API whitelist and blacklist  |
| Refuse arguments from the network                      | ✅ per protocol, and per REST role          | ❌                              | ❌                                   |
| Limit which files and paths a check may read           | ✅ [check access](concepts/check-access.md) | ❌                              | ❌                                   |
| Runs checks without full administrator rights          | 🟡 a service account you choose             | ✅ `Network Service` by default | ✅ JEA profiles, managed service account |
| Users and roles on the local API                       | ✅                                          | ✅ API users and permissions    | ❌                                   |
| Secrets kept out of the configuration file             | ✅ Windows Credential Manager               | ❌                              | not applicable                      |

See [Securing NSClient++](setup/securing.md) and [Permissions](concepts/permissions.md).

---

## Managing the agent

|                                                        | NSClient++                                 | Icinga 2 agent                 | Icinga for Windows                  |
|--------------------------------------------------------|--------------------------------------------|--------------------------------|-------------------------------------|
| Web interface on the host                              | ✅ [Web interface](setup/web-interface.md)  | ❌                              | ❌                                   |
| Interactive console for setup                          | ✅ `nscp` commands and the test shell       | ✅ setup wizard, `icinga2 node` | ✅ Icinga Management Console         |
| Configuration in one text file                         | ✅ `nsclient.ini` (or the registry)         | ✅ Icinga DSL files             | ❌ PowerShell commands and its own store |
| Configuration fetched from a URL                       | ✅                                          | ❌                              | ❌                                   |
| Central management of many agents                      | ✅ [NSClient Fleet](setup/fleet.md), a separate server | ✅ config sync from the master | 🟡 installation templates, repositories |
| Icinga Director self-service enrolment                 | ❌                                          | ✅ through Icinga for Windows   | ✅                                   |
| Host inventory (hardware, software, services)          | ✅ [facts](concepts/facts.md), over REST and to Fleet | ❌                     | ✅ inventory component, over its REST API |
| Reads the Icinga 2 agent's logs, manages its features  | ❌                                          | not applicable                 | ✅                                   |
| Logs to the systemd journal (Linux)                    | ✅                                          | ✅                              | ❌                                   |

---

## Which one for which host?

- **A host on Icinga for Windows plugins that works.** Nothing here says to change it. Icinga for Windows is the
  path the Icinga project recommends, it updates itself, and it reaches a few things NSClient++ does not: MPIO,
  Virtual Machine Manager, cluster shared volumes, Director self-service.
- **A host on the Icinga 2 agent's bundled plugins** (`disk-windows`, `load-windows`, ...). Those plugins are
  deprecated. NSClient++ answers the same commands under the same names, so the host can move without touching its
  services: see [Migrating from the Icinga 2 Windows Agent](scenarios/migrating-from-icinga-agent.md).
- **A host that needs both agents today** - the Icinga 2 agent for the connection and NSClient++ behind
  `nscp-local` for the checks. NSClient++ alone now does both.
- **A host with two parents, a parent that connects in, or checks that must run while the master is away.** Keep
  the Icinga 2 agent: NSClient++ does not implement those parts of the cluster protocol.
- **A host monitored by more than one system** - Icinga and Prometheus, or Icinga now and Nagios until a migration
  ends. NSClient++ serves all of them from one agent.
- **Linux and macOS hosts.** Icinga for Windows does not apply. The choice is between the Icinga 2 agent with
  `monitoring-plugins` and NSClient++ with its own checks.
