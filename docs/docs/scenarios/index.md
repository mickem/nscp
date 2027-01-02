# Monitoring Scenarios

These guides walk you through complete, end-to-end monitoring setups for the most common real-world use cases.

Each scenario follows the same structure:

- **Goal** — what you are trying to achieve
- **Prerequisites** — which modules to enable
- **Configuration** — the minimal `nsclient.ini` changes needed
- **Command** — the exact check command to run
- **Expected output** — what good and alert output look like
- **Customisation** — how to adjust thresholds or extend the check
- **Next steps** — where to go from here

---

## Available Scenarios

<!-- @formatter:off -->
!!! tip "Looking for install / hardening / web UI?"
    Agent setup, TLS hardening, and the web management UI live in the
    [Setup](../setup/installing.md) section.
<!-- @formatter:on -->

### Infrastructure / System Health

| Scenario                                              | Description                                                               |
|-------------------------------------------------------|---------------------------------------------------------------------------|
| [Windows Server Health](windows-server-health.md)     | Monitor CPU, memory, disk, and uptime together as a baseline health check |
| [Linux Server Health](linux-server-health.md)         | Load, CPU, memory/swap, pressure, kernel activity, disk and systemd services on Linux |
| [Disk Space Alerting](disk-space.md)                  | Alert when drives are running low on free space (Windows & Linux)         |
| [Stand-alone E-mail Alerts](standalone-email-alerts.md) | Mail a problem, reminders and the recovery straight from the agent, plus a daily heartbeat, with no monitoring server |
| [Service & Process Monitoring](service-monitoring.md) | Ensure critical services (Windows services / Linux systemd units) and processes are running |
| [Real-Time System Monitoring](realtime-monitoring.md) | Push CPU/memory/process alerts the second they happen (Windows & Linux)   |
| [Event Log Monitoring](event-log.md)                  | Alert on errors and warnings in the Windows Event Log                     |
| [Performance Counter (PDH) Monitoring](counters.md)   | Read Windows performance counters, average them over time, and alert      |

### Applications

| Scenario                              | Description                                                                     |
|---------------------------------------|---------------------------------------------------------------------------------|
| [SQL Server Monitoring](sql-server.md) | Microsoft SQL Server end to end: services, connectivity, database state, data/log disk usage, memory pressure, backups, Agent jobs and workload |
| [Kubernetes Cluster Monitoring](kubernetes.md) | API server health, node readiness, pod status and workload replicas through the Kubernetes API with a service account token (experimental) |
| [Proxmox VE Monitoring](proxmox.md) | API, quorum, node load, storage fill and guest state of a Proxmox VE node or cluster through its API with a read-only token, plus fact sets, discovery probes and metrics (experimental) |

### Network

| Scenario                            | Description                                                                     |
|-------------------------------------|---------------------------------------------------------------------------------|
| [Network Checks](network-checks.md) | Ping, TCP/SSH port checks (incl. TLS), HTTP/HTTPS health, DNS, and remote-agent availability |

### Security

| Scenario                                        | Description                                                                     |
|-------------------------------------------------|---------------------------------------------------------------------------------|
| [Host Security Posture](security-posture.md)    | Certificate expiry/hygiene and logon sessions (Windows & Linux), plus Windows firewall, antivirus, BitLocker and Secure Boot |
| [Active Directory & Identity](active-directory.md) | DC replication, machine secure channel, Kerberos KDC probing (experimental), plus NTDS/ADCS/ADFS performance counters |

### Monitoring Server Integration

How NSClient++ exchanges results with your monitoring server — pick the
direction (active vs. passive) and protocol that matches your setup.

| Scenario                                                      | Description                                                                      |
|---------------------------------------------------------------|----------------------------------------------------------------------------------|
| [Active Monitoring with NRPE](nrpe.md)                        | Let the monitoring server poll NSClient++ over NRPE (Nagios-style active checks) |
| [Nagios NCPA](ncpa.md)                                        | Let Nagios Core or XI poll NSClient++ as an NCPA agent: stock `check_ncpa.py`, existing service definitions and the XI wizard (experimental) |
| [Passive Monitoring (NSCA/NRDP)](passive-monitoring-nsca.md)  | Have NSClient++ push results to your monitoring server on a schedule             |
| [Passive Monitoring (NSCA-NG)](passive-monitoring-nsca-ng.md) | TLS-PSK successor to NSCA — modern crypto, same passive-push pattern             |
| [Native Icinga 2 Agent](icinga-agent.md)                      | Let an Icinga 2 master schedule checks on NSClient++ over the cluster protocol, with certificates from the Icinga CA (experimental) |
| [Migrating from the Icinga 2 Windows Agent](migrating-from-icinga-agent.md) | Replace the Icinga 2 agent or Icinga for Windows on a host with NSClient++, keeping the master, the services and the host's certificate (experimental) |
| [Migrating from SNClient](migrating-from-snclient.md) | Replace SNClient on a host with NSClient++, keeping the monitoring server, the services and their check commands |
| [Passive Monitoring (Icinga 2)](passive-monitoring-icinga.md) | Submit scheduled check results to the Icinga 2 REST API                          |
| [Passive Monitoring (Graphite)](passive-monitoring-graphite.md) | Push perfdata and system metrics to a Graphite/carbon backend for graphing     |
| [Polled Passive Checks (Nagios Core)](nagios-result-cache.md) | Cache scheduled results in the agent and let one active `check_nsclient` check feed them all into Nagios as passive checks |
| [Mod-Gearman (Naemon / Nagios Core)](mod-gearman.md)          | Pull the checks a Naemon or Nagios Core schedules off a gearmand queue — as an agent for one host or a proxy for a whole hostgroup — and submit passive results down the same connection |
| [Checkmk Agent Integration](check-mk.md)                      | Serve a Checkmk-compatible agent dump from NSClient++ on TCP/6556                |
| [Prometheus Scraping](prometheus.md)                          | Expose metrics on `/api/v2/openmetrics` for Prometheus to scrape                 |
| [Fronting Prometheus Exporters](prometheus-exporters.md) | Serve the metrics of `node_exporter`, `windows_exporter` or another exporter behind the web server's TLS and login (experimental) |
| [Explaining Alerts with a Local LLM (Fleet)](fleet-llm-enrichment.md) | Have a fleet server explain a Nagios or Icinga alert with a model on your own network, from the metrics and diagnostics the agent captured when the check failed |
| [Failure Context and LLM Explanations (check_nsclient)](explained-checks.md) | Run a check through `check_nsclient` and get the metrics and diagnostics the agent recorded when it failed, or a language model's explanation below the check's own output — no fleet server needed |

### Extensibility

| Scenario                                | Description                                               |
|-----------------------------------------|-----------------------------------------------------------|
| [External Scripts](external-scripts.md) | Run your own scripts and batch files as monitoring checks |

### Fleet Management

| Scenario                                                            | Description                                                               |
|---------------------------------------------------------------------|---------------------------------------------------------------------------|
| [Configuration Management with NSClient Fleet](fleet-config-management.md) | Run a fleet server, enroll agents, and manage their configuration centrally in layers: a baseline, per-OS and per-role bundles, host overrides, staged rollouts and git-backed configuration |

---

## Not sure where to start?

If this is your first time, read the [Quick Start](../quick-start.md) guide first, then come back here and pick the scenario that matches what you need to monitor.

To understand the filter and threshold engine that all checks share, see [Checks In Depth](../concepts/checks.md).
