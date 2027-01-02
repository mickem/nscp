# NSClient++ compared with the Icinga agents

Three pieces of software can sit on a Windows host that an Icinga 2 master monitors. This page lists what each of
them does, side by side, so you can tell which one a host needs - or whether it needs two of them.

- **NSClient++** is a monitoring agent with its own checks, written in C++. It speaks NRPE, NSCA, REST, check_mk
  and others, and the Icinga cluster protocol through its `IcingaAgent` module.
- **The Icinga 2 agent** is the Icinga 2 daemon itself, installed on the host in the agent role. It connects the
  host to the master and runs whatever plugin the master names. On Windows it ships a dozen plugins.
- **Icinga for Windows** (IfW) is a set of PowerShell modules: a framework, a plugin collection and add-on plugin
  packs. It supplies the checks; the Icinga 2 agent normally stays installed next to it as the transport.

So the two Icinga products are usually run **together**: the agent carries the connection, Icinga for Windows
provides the checks. The Icinga for Windows column describes that setup. Its newer PowerShell-only mode connects to
the master without the Icinga 2 agent; the rows on the cluster protocol do not cover it. NSClient++ can take the
place of both, see [Migrating from the Icinga 2 Windows Agent](../scenarios/migrating-from-icinga-agent.md).

<!-- @formatter:off -->
!!! note "Where this comes from"
    The NSClient++ columns describe this release. The Icinga columns are taken from the public documentation of
    [Icinga 2](https://github.com/Icinga/icinga2/tree/master/doc), the
    [Icinga PowerShell Framework](https://github.com/Icinga/icinga-powershell-framework/tree/master/doc) and its
    plugin repositories, as read in December 2026. Those projects move on their own schedule, and a ❌ in their
    columns means *not described there*, not *impossible*: all three products run scripts, so anything can be added
    by hand. If a row is out of date, [open an issue](https://github.com/mickem/nscp/issues).
<!-- @formatter:on -->

**Legend:** ✅ supported out of the box · 🟡 partly, see the numbered note under the table · ❌ not provided ·
*via agent*: provided by the Icinga 2 agent that Icinga for Windows runs next to

---

## Platform and packaging

|                                    | NSClient++   | Icinga 2 agent | Icinga for Windows |
|------------------------------------|--------------|----------------|--------------------|
| Windows                            | ✅ ¹          | ✅              | ✅ ¹                |
| Windows XP / Server 2003           | 🟡 ²         | ❌              | ❌                  |
| Linux                              | ✅            | ✅              | ❌                  |
| macOS                              | 🟡 ³         | ❌              | ❌                  |
| Native service (no interpreter)    | ✅            | ✅              | ❌ PowerShell       |
| Works without .NET                 | ✅            | ❌ 4.6          | ❌ 4.0              |
| MSI installer                      | ✅            | ✅              | ❌ ⁴                |
| Agent and checks in one package    | ✅            | 🟡 ⁵           | ❌ ⁴                |
| Updates itself from a repository   | ❌ ⁶          | ❌              | ✅                  |
| SBOM and build attestation         | ✅            | ❌              | ❌                  |
| License                            | Apache / GPL | GPL            | MIT                |

1. NSClient++: Windows 7 / Server 2008 R2 and later. Icinga for Windows: Windows 8 / Server 2012 and later, with
   PowerShell 4.0 (5.1 recommended).
2. A legacy build that is installed by hand.
3. Apple silicon only.
4. Installed by PowerShell from its own repositories; the framework, the plugins and each add-on are separate
   components.
5. The Windows package includes plugins; on Linux they come from the distribution's `monitoring-plugins`.
6. `check_nscp_update` reports a new release; `nscp update` installs it, by hand or from a scheduled job you enable
   (see [Updating the agent](../setup/updating.md)).

See [Supported platforms](../setup/supported-platforms.md) and [Installing](../setup/installing.md).

---

## Talking to the monitoring server

|                                              | NSClient++ | Icinga 2 agent | Icinga for Windows |
|----------------------------------------------|------------|----------------|--------------------|
| Icinga cluster protocol (port `5665`)        | ✅          | ✅              | via agent ¹        |
| Master runs checks on the host               | ✅          | ✅              | via agent ¹        |
| Agent connects out to its parent             | ✅          | ✅              | via agent ¹        |
| Parent connects in to the agent              | ❌          | ✅              | via agent ¹        |
| Two parents (HA zone)                        | ✅          | ✅              | via agent ¹        |
| Certificate signed by the Icinga CA          | ✅          | ✅              | via agent ¹        |
| Certificate renewed by the master            | ✅          | ✅              | via agent ¹        |
| Imports an existing agent's identity         | ✅ ²        | n/a            | n/a                |
| Config sync from the master (`zones.d`)      | ❌ ³        | ✅              | via agent ¹        |
| Checks on its own while the master is away   | 🟡 ⁴       | ✅              | via agent ¹        |
| Event commands and notifications             | ❌          | ✅              | via agent ¹        |
| Answers the ITL's `*-windows` commands       | ✅          | ✅              | via agent ¹        |
| Answers the ITL's `nscp-local` commands      | ✅          | 🟡 ⁵           | via agent ¹        |
| Answers the ITL's `ifw-api` command          | ✅          | ❌              | ✅ ⁶                |
| Passive results to the Icinga 2 API          | ✅          | ❌              | ❌                  |
| NRPE                                         | ✅          | ❌              | ❌                  |
| NSCA, NSCA-NG, NRDP                          | ✅          | ❌              | ❌                  |
| check_mk                                     | ✅          | ❌              | ❌                  |
| Mod-Gearman worker                           | ✅          | ❌              | ❌                  |
| Nagios NCPA API                              | ✅          | ❌              | ❌                  |
| Legacy `check_nt`                            | ✅          | ❌              | ❌                  |
| REST API for running checks                  | ✅          | ✅              | ✅                  |
| Prometheus / OpenMetrics endpoint            | ✅          | ❌              | ❌                  |
| Metrics to Graphite, collectd, Elasticsearch | ✅          | 🟡 ⁷           | ❌                  |
| Results to syslog or SMTP                    | ✅          | ❌              | ❌                  |
| Monitoring servers other than Icinga         | ✅ ⁸        | ❌              | ❌                  |

1. Icinga for Windows has no connection of its own in this setup: the Icinga 2 agent next to it provides this, so
   the Icinga 2 agent column applies. Its PowerShell-only mode, which connects by itself, is not covered here.
2. `nscp icinga-agent import` copies the Icinga agent's key, certificate and endpoint name.
3. None is needed: there is no Icinga configuration on the host.
4. The `Scheduler` runs checks and submits them over a passive channel, but not on the cluster protocol, and
   nothing is replayed.
5. Needs NSClient++ installed next to the agent.
6. Its REST API on port `5668`; NSClient++ answers the same command over the cluster connection.
7. The daemon has metric writers, normally enabled on the master and not on agents.
8. Nagios, Naemon, Op5, Checkmk, Prometheus.

On the cluster protocol the Icinga 2 agent is the complete implementation and NSClient++ implements the part an
agent needs to run checks.
[Does the host fit?](../scenarios/migrating-from-icinga-agent.md#before-you-start-does-the-host-fit) lists what
that leaves out; [Native Icinga 2 Agent](../scenarios/icinga-agent.md) describes the module.

---

## How a check is written

|                                          | NSClient++ | Icinga 2 agent | Icinga for Windows |
|------------------------------------------|------------|----------------|--------------------|
| One number or range per threshold        | ✅          | ✅              | ✅                  |
| Threshold expressions over several values | ✅ ¹       | ❌              | ❌                  |
| Filter expression on what is checked     | ✅ ¹        | 🟡 ²           | 🟡 ²               |
| Output text you define                   | ✅          | ❌              | 🟡 ³               |
| Rename, rescale or drop performance data | ✅          | ❌              | ❌                  |
| Averages over time                       | ✅ ⁴        | ❌              | ✅ ⁴                |
| Several checks in one result             | ✅          | ❌              | ❌                  |
| Aliases with fixed arguments on the host | ✅          | ❌              | ❌                  |
| Real-time checks, fired by an event      | ✅ ⁵        | ❌              | ❌                  |
| Results cached for a later poll          | ✅          | ❌              | ❌                  |
| Interactive shell to try a check         | ✅ ⁶        | ❌              | ✅ ⁶                |

1. For example `warning=used > 90% and free < 10G` and `filter=type = 'fixed'`, on every filter check - not on
   helpers such as `check_multi`, or on external scripts.
2. Include and exclude arguments on some plugins.
3. Verbosity levels.
4. NSClient++ samples once a second and takes any window (`time=5m`). Icinga for Windows collects in a background
   daemon and compares with `-ThresholdInterval`.
5. Event log, log files, CPU, memory and processes.
6. `nscp test` and the `icinga` PowerShell shell. With the Icinga 2 agent the plugin is run by hand.

[Checks In Depth](../concepts/checks.md) describes the filter and threshold engine.

---

## Checks: operating system

A ✅ names the query or plugin where one name says it. Icinga for Windows plugins are written without their
`Invoke-IcingaCheck` prefix: `CPU` is `Invoke-IcingaCheckCPU`. For the Icinga 2 agent the names are the ITL commands
of the Windows plugins it installs; the Icinga documentation marks those plugins as deprecated in favour of the
PowerShell plugins and due for removal in Icinga 2.18.

|                              | NSClient++                | Icinga 2 agent       | Icinga for Windows      |
|------------------------------|---------------------------|----------------------|-------------------------|
| CPU load                     | ✅ `check_cpu`             | ✅ `load-windows`     | ✅ `CPU`                 |
| Memory                       | ✅ `check_memory`          | ✅ `memory-windows`   | ✅ `Memory`              |
| Page file                    | ✅ `check_pagefile`        | ✅ `swap-windows`     | ✅ `Memory`              |
| Disk space                   | ✅ `check_drivesize`       | ✅ `disk-windows`     | ✅ `UsedPartitionSpace`  |
| Disk health and I/O          | ✅ `check_disk_health`     | ❌                    | ✅ `DiskHealth`          |
| S.M.A.R.T. attributes        | ✅ `check_smart`           | ❌                    | ❌                       |
| Storage Spaces pools         | ✅ `check_storagepool`     | ❌                    | ✅ `StoragePool`         |
| Multipath I/O (MPIO)         | ❌                         | ❌                    | ✅ `MPIO`                |
| Volume shadow copies         | ✅ `check_shadowcopy`      | ❌                    | ❌                       |
| UNC path free space          | ✅ `check_uncpath`         | ❌                    | ✅ `UNCPath`             |
| SMB shares and client        | ✅ `check_share`           | ❌                    | ❌                       |
| Files and directories        | ✅ `check_files`           | ❌                    | ✅ `Directory`          |
| File checksum                | ✅ `check_files`           | ❌                    | ✅ `CheckSum`            |
| Services                     | ✅ `check_service`         | ✅ `service-windows`  | ✅ `Service`             |
| Process count                | ✅ `check_process`         | ✅ `procs-windows`    | ✅ `ProcessCount`        |
| Resource use per process     | ✅ `check_process`         | ❌                    | ✅ `Process`             |
| Process history              | ✅ `check_process_history` | ❌                    | ❌                       |
| Uptime                       | ✅ `check_uptime`          | ✅ `uptime-windows`   | ✅ `Uptime`              |
| Network interfaces           | ✅ `check_network`         | ✅ `network-windows`  | ✅ `NetworkInterface`    |
| Performance counters         | ✅ `check_pdh`             | ✅ `perfmon-windows`  | ✅ `PerfCounter`         |
| WMI queries                  | ✅ `check_wmi`             | ❌                    | ❌                       |
| Registry keys and values     | ✅ `check_registry_key`    | ❌                    | ❌                       |
| Event log                    | ✅ `check_eventlog`        | ❌                    | ✅ `Eventlog`            |
| Text log files               | ✅ `check_logfile`         | ❌                    | ❌                       |
| CSV files                    | ✅ `check_csv`             | ❌                    | ❌                       |
| Scheduled tasks              | ✅ `check_tasksched`       | ❌                    | ✅ `ScheduledTask`       |
| Windows updates              | ✅ `check_os_updates`      | ✅ `update-windows`   | ✅ `Updates`             |
| Pending reboot               | ✅ `check_pending_reboot`  | 🟡 ¹                 | ❌                       |
| OS version                   | ✅ `check_os_version`      | ❌                    | ❌                       |
| Installed software           | ✅ `check_installed_software` | ❌                 | ❌                       |
| Hardware and BIOS serial     | ✅ `check_hardware`        | ❌                    | ✅ `BiosSerial`          |
| Time synchronisation         | ✅ `check_w32time`         | ❌                    | ✅ `TimeSync`            |
| Temperature, battery, GPU    | ✅                         | ❌                    | ❌                       |
| Print queues and jobs        | ✅ `check_printqueue`      | ❌                    | ❌                       |
| The agent's own health       | ✅ `check_nscp`            | ✅ `icinga`           | ❌                       |

1. `update-windows` counts a reboot that pending updates need; there is no check for a pending reboot as such.

## Checks: network

|                              | NSClient++                | Icinga 2 agent       | Icinga for Windows      |
|------------------------------|---------------------------|----------------------|-------------------------|
| Ping (ICMP)                  | ✅ `check_ping`            | ✅ `ping-windows`     | ✅ `ICMP`                |
| TCP port                     | ✅ `check_tcp`             | ❌                    | ✅ `TCP`                 |
| HTTP status, time, content   | ✅ `check_http`            | ❌                    | ✅ `HTTPStatus`          |
| Values in a JSON response    | ✅ `check_http`            | ❌                    | ✅ `HttpJsonResponse`    |
| DNS                          | ✅ `check_dns`             | ❌                    | ❌                       |
| SSH                          | ✅ `check_ssh`             | ❌                    | ❌                       |
| RADIUS                       | ✅ `check_radius`          | ❌                    | ❌                       |
| Domain expiry                | ✅ `check_domain`          | ❌                    | ❌                       |
| NTP offset                   | ✅ `check_ntp_offset`      | ❌                    | ✅ `TimeSync`            |
| Connection counts            | ✅ `check_connections`     | ❌                    | ❌                       |
| Apache, nginx, PHP-FPM       | ✅                         | ❌                    | ❌                       |
| Tomcat, JVM                  | ✅                         | ❌                    | ❌                       |

## Checks: security

|                              | NSClient++                | Icinga 2 agent       | Icinga for Windows      |
|------------------------------|---------------------------|----------------------|-------------------------|
| Certificate expiry and trust | ✅ `check_certificate`     | ❌                    | ✅ `Certificate`         |
| Firewall profiles            | ✅ `check_firewall`        | ❌                    | ✅ `Firewall`            |
| Firewall rules               | ✅ `check_firewall_rules`  | ❌                    | ❌                       |
| Network location (NLA)       | ✅ `check_nla`             | ❌                    | ✅ `NLA`                 |
| Logged-on users              | ✅ `check_users`           | ✅ `users-windows`    | ✅ `Users`               |
| Antivirus                    | ✅ `check_antivirus`       | ❌                    | ❌                       |
| Microsoft Defender           | ✅ `check_defender`        | ❌                    | ❌                       |
| BitLocker                    | ✅ `check_bitlocker`       | ❌                    | ❌                       |
| Secure Boot                  | ✅ `check_secureboot`      | ❌                    | ❌                       |
| Local accounts               | ✅ `check_local_accounts`  | ❌                    | ❌                       |
| Group membership             | ✅ `check_group_members`   | ❌                    | ❌                       |
| Windows activation           | ✅ `check_activation`      | ❌                    | ❌                       |
| File ownership, permissions  | ✅ `check_file_security`   | ❌                    | ❌                       |

## Checks: applications and server roles

A number is how many queries or plugins cover the row. The Icinga for Windows plugins here are add-on packs,
installed separately from the base plugins.

|                              | NSClient++ | Icinga 2 agent | Icinga for Windows |
|------------------------------|------------|----------------|--------------------|
| Microsoft SQL Server         | ✅ 13 ¹     | ❌              | ✅ 4 ¹              |
| MySQL / MariaDB              | ✅ 2        | ❌              | ❌                  |
| Hyper-V                      | ✅ 4        | ❌              | ✅ 6                |
| Hyper-V through VMM          | ❌          | ❌              | ✅ 1                |
| Failover cluster             | ✅ 4 ²      | ❌              | ✅ 2                |
| Cluster shared volume space  | ❌          | ❌              | ✅ 1                |
| IIS                          | ✅ 4 ³      | ❌              | ✅ 2 ³              |
| Active Directory             | ✅ 3        | ❌              | ❌                  |
| Remote Desktop Services      | ✅ 4        | ❌              | ❌                  |
| DHCP server and scopes       | ✅ 2        | ❌              | ❌                  |
| Network Policy Server        | ✅ 3        | ❌              | ❌                  |
| Docker                       | ✅ 5        | ❌              | ❌                  |
| Kubernetes                   | ✅ 4        | ❌              | ❌                  |
| Proxmox VE                   | ✅ 4        | ❌              | ❌                  |

1. NSClient++: health, databases, backups, jobs, sessions, blocking, waits, tempdb, integrity, transactions,
   availability groups, counters and custom queries. Icinga for Windows: health, backup status, resources and
   performance counters.
2. Nodes, groups, resources and networks.
3. NSClient++: sites, application pools, worker processes and request queues. Icinga for Windows: health and
   application pools.

The [Reference](../reference/index.md) lists every NSClient++ query with its keywords.

---

## Extending

|                                      | NSClient++ | Icinga 2 agent | Icinga for Windows |
|--------------------------------------|------------|----------------|--------------------|
| Runs any existing plugin or script   | ✅          | ✅              | ❌ ¹                |
| PowerShell checks                    | ✅          | ✅              | ✅                  |
| PowerShell kept loaded between checks | ✅ ²       | ❌              | ✅                  |
| Library for writing PowerShell checks | ❌         | ❌              | ✅                  |
| Embedded scripting                   | ✅ ³        | 🟡 ³           | ❌                  |
| Compiled plugins                     | ✅ ⁴        | ❌              | ❌                  |
| Packaged extensions                  | ✅ ⁵        | ❌              | ✅ ⁵                |

1. Its plugins are PowerShell; other executables are run by the Icinga 2 agent.
2. With `CheckPowershell`; `CheckExternalScripts` starts a new PowerShell per check, as the Icinga 2 agent does.
3. Lua and Python in NSClient++; the Icinga DSL in the Icinga 2 agent.
4. C++ and .NET modules.
5. Zip modules in NSClient++; components from a repository in Icinga for Windows.

See [Extending NSClient++](../extending/index.md).

---

## Security

|                                        | NSClient++ | Icinga 2 agent | Icinga for Windows |
|----------------------------------------|------------|----------------|--------------------|
| TLS on the network protocols           | ✅ ¹        | ✅              | ✅                  |
| Mutual TLS with a CA                   | ✅          | ✅              | ✅                  |
| Limit which commands a caller may run  | ✅ ²        | 🟡 ²           | ✅ ²                |
| Refuse arguments from the network      | ✅          | ❌              | ❌                  |
| Limit which paths a check may read     | ✅          | ❌              | ❌                  |
| Unprivileged service account by default | 🟡 ³       | ✅ ³            | 🟡 ³               |
| Users and roles on the local API       | ✅          | ✅              | ❌                  |
| Secrets outside the configuration file | ✅ ⁴        | ❌              | n/a                |

1. Not the legacy `check_nt`; NSCA has its own encryption.
2. NSClient++: a policy per caller and query. Icinga 2 agent: `accept_commands` on or off. Icinga for Windows: a
   whitelist and blacklist on its REST API.
3. NSClient++ runs as LocalSystem on Windows unless you choose an account, and as an unprivileged account of its
   own on Linux (`nsclient`) and macOS (`_nsclient`). The Icinga 2 agent runs as `Network Service`.
   Icinga for Windows offers JEA profiles and a managed service account.
4. Windows Credential Manager.

See [Securing NSClient++](../setup/securing.md), [Permissions](../concepts/permissions.md) and
[Restricting What A Check May Read](../concepts/check-access.md).

---

## Managing the agent

|                                        | NSClient++ | Icinga 2 agent | Icinga for Windows |
|----------------------------------------|------------|----------------|--------------------|
| Web interface on the host              | ✅          | ❌              | ❌                  |
| Interactive setup                      | ✅          | ✅              | ✅                  |
| Configuration in text files            | ✅          | ✅              | ❌                  |
| Configuration fetched from a URL       | ✅          | ❌              | ❌                  |
| Central management of many agents      | ✅ ¹        | ✅ ¹            | 🟡 ¹               |
| Icinga Director self-service           | ❌          | ✅ ²            | ✅                  |
| Host inventory                         | ✅ ³        | ❌              | ✅ ³                |
| Manages the Icinga 2 agent             | ❌          | n/a            | ✅                  |
| Logs to the systemd journal (Linux)    | ✅          | ✅              | ❌                  |

1. NSClient++: [NSClient Fleet](../setup/fleet.md), a separate server. Icinga 2 agent: config sync from the master.
   Icinga for Windows: installation templates and repositories.
2. Through Icinga for Windows.
3. NSClient++: [facts](../concepts/facts.md), over REST and to Fleet. Icinga for Windows: its inventory component,
   over its REST API.

See [Web interface](../setup/web-interface.md).

---

## Which one for which host?

- **A host on Icinga for Windows plugins that works.** Nothing here says to change it. Icinga for Windows is the
  path the Icinga project recommends, it updates itself, and it reaches a few things NSClient++ does not: MPIO,
  Virtual Machine Manager, cluster shared volumes, Director self-service.
- **A host on the Icinga 2 agent's bundled plugins** (`disk-windows`, `load-windows`, ...). Those plugins are
  deprecated. NSClient++ answers the same commands under the same names, so the host can move without touching its
  services: see [Migrating from the Icinga 2 Windows Agent](../scenarios/migrating-from-icinga-agent.md).
- **A host that needs both agents today** - the Icinga 2 agent for the connection and NSClient++ behind
  `nscp-local` for the checks. NSClient++ alone now does both.
- **A host whose parent connects in, or with checks that must run while the master is away.** Keep the Icinga 2
  agent: NSClient++ does not implement those parts of the cluster protocol.
- **A host monitored by more than one system** - Icinga and Prometheus, or Icinga now and Nagios until a migration
  ends. NSClient++ serves all of them from one agent.
- **Linux hosts.** Icinga for Windows does not apply. The choice is between the Icinga 2 agent with
  `monitoring-plugins` and NSClient++ with its own checks.
- **macOS hosts.** Of the three only NSClient++ has a package.
