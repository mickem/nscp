# Setup wizard

**Goal:** Take a freshly installed agent to usefully monitored in one pass: tell it which monitoring system it
reports to, enable the modules that fit the host, and add checks for what was found on it.

!!! warning "Experimental"
    `nscp setup` is new. Its options, the checks it proposes and what it prints may still change.

`nscp setup` does three things, in order:

1. **The monitoring system** (the *target*): the settings NSClient++ needs to talk to it.
2. **The modules**: the ones [discovery suggests](../api/rest/discovery.md#suggested-modules) for what is installed
   and running on the host.
3. **The checks**: one for each thing found on the host that is worth watching - a service of software it
   recognises, a volume, a scheduled task - delivered the way the target takes them.

It shows the complete settings change before it writes anything, and writes only when told to.

---

## At a terminal

Run it without arguments and it asks:

```
$ nscp setup
Which monitoring system receives the checks?
  nrpe: NRPE (Nagios, Naemon, Icinga 1)
  nsca: NSCA, passive
  ...
Target: nsca
Address of the NSCA server: mon.example.com
The port the nsca daemon listens on (5667 unless it was changed):
The key in the daemon's nsca.cfg:
The cipher, the daemon's decryption_method [aes256]:
The name the monitoring system knows this host by (auto: the computer name):
Modules that fit this host and are not enabled:
  CheckSystem: CPU, memory, uptime and services: worth watching on every host.
  CheckDisk: Free space on the drives: worth watching on every host.
Modules to enable (suggested, none, or names separated by commas) [suggested]:
Proposed checks:
Found on this host:
  service_nginx (recommended): check_service service=nginx
    nginx: the service nginx starts automatically and is running.
  service_postgresql (recommended): check_service service=postgresql
    PostgreSQL: the service postgresql starts automatically and is running.
  disk_root (recommended): check_drivesize drive=/
    Fixed volume / (ext4, 252 GB): free space.
  disk_mnt_backup (optional): check_drivesize drive=/mnt/backup
    Remote volume /mnt/backup (nfs4): free space. Optional: the check waits on the server the volume is on.
For every host:
  cpu: check_cpu
    CPU, memory, uptime and services: worth watching on every host.
  memory: check_memory
    CPU, memory, uptime and services: worth watching on every host.
  ...
Checks to add (recommended, found, all, none, or names separated by commas) [recommended]:
Target: NSCA, passive
Checks:
  service_nginx: check_service service=nginx
    nginx: the service nginx starts automatically and is running.
  ...
Changes:
  [/modules]
  + NSCAClient = enabled
  + Scheduler = enabled
  + CheckSystem = enabled
  + CheckDisk = enabled
  [/settings/NSCA/client/targets/default]
  + address = mon.example.com
  + encryption = aes256
  + password = ***
  [/settings/scheduler/schedules/service_nginx]
  + command = check_service service=nginx
  + interval = 5m
  + channel = NSCA
  ...
Write these changes to the configuration? [y/N]: y
Wrote 19 changes. Restart the service for them to take effect. What the monitoring server needs: nscp setup --export --target nsca
```

An empty answer takes what is in the brackets: the value the configuration already has, or the default. A password,
key or token is not echoed while it is typed and is shown as `***` in the plan. `+` is a key that is added, `~` one
whose value changes, with the value it replaces.

Restart the service afterwards: the running agent does not notice the change.

## In a script

Everything the prompts ask for can be given as options, and then nothing is asked:

```
nscp setup --target nrpe --set ca=/etc/nscp/ca.pem --checks recommended --dry-run
nscp setup --target nsca --set address=mon.example.com --set password=... --yes
nscp setup --target nrpe --set tls=encrypted --json
```

| Option            | Does                                                                                                   |
|-------------------|--------------------------------------------------------------------------------------------------------|
| `--target <id>`   | The monitoring system. `--list-targets` lists them.                                                    |
| `--set key=value` | One setting of the target; repeat it for each. One left out keeps the value the configuration has, then the default. |
| `--modules`       | `suggested` (the default), `none`, or module names separated by commas.                                |
| `--checks`        | `recommended` (the default: what was found on the host and is recommended), `found` (those and the optional ones), `all` (also the checks every host is offered), `none`, or check names separated by commas. |
| `--dry-run`       | Shows the changes and writes nothing, whatever else is given.                                          |
| `--yes`           | Writes the changes without asking.                                                                     |
| `--json`          | Prints the plan as JSON instead of text.                                                               |
| `--interactive`   | Asks for what was not given, reading the answers from standard input. The default at a terminal.       |
| `--list-targets`  | Lists the targets with the settings each takes.                                                        |
| `--export`        | Prints [what the monitoring server needs](#what-the-monitoring-server-needs) for `--target`.           |

Away from a terminal, and without `--yes`, the plan is printed and nothing is written; a line on standard error says
so. `--json` and `--yes` do not prompt, at a terminal either. The exit code is 0, or 1 when the plan could not be
made (no target, a required setting missing, an unknown setting or check name) or the configuration could not be
saved.

The JSON plan:

```json
{
    "target": { "id": "nrpe", "name": "NRPE (Nagios, Naemon, Icinga 1)" },
    "checks": [
        { "id": "disk_root", "module": "CheckDisk", "command": "check_drivesize", "arguments": "drive=/",
          "why": "Fixed volume / (ext4, 252 GB): free space.", "tier": "recommended", "interval": "5m", "baseline": false }
    ],
    "changes": [
        { "path": "/modules", "key": "NRPEServer", "value": "enabled", "secret": false },
        { "path": "/settings/check helpers/alias", "key": "disk_root", "value": "check_drivesize drive=/", "secret": false }
    ],
    "notes": [ "Only this machine may call NRPE. Name the monitoring server with --set allowed-hosts=<address>." ]
}
```

A change that replaces a value carries the old one as `previous`. A secret's `value` and `previous` are `***`.

Running the command twice changes nothing the second time: the plan lists only what differs from the configuration,
and a setting that was not named again is read back from it.

## Targets

| Target            | Monitoring system                 | Modules                             | `--set`                                                              | A check becomes |
|-------------------|-----------------------------------|-------------------------------------|----------------------------------------------------------------------|-----------------|
| `nrpe`            | Nagios, Naemon, Icinga 1 via NRPE | NRPEServer, CheckHelpers            | `allowed-hosts`, `port`, `tls`, `ca`                                 | An alias under `[/settings/check helpers/alias]`, called by name |
| `nsca`            | NSCA, passive                     | NSCAClient, Scheduler               | `address` (required), `port`, `password`, `encryption`, `hostname`   | A schedule entry on the `NSCA` channel |
| `nrdp`            | NRDP, passive                     | NRDPClient, Scheduler               | `address` and `token` (required), `hostname`                         | A schedule entry on the `NRDP` channel |
| `checkmk`         | Checkmk                           | CheckMKServer, CheckSystem, CheckDisk | `allowed-hosts` (required), `port`                                 | Nothing: the agent's sections come with the module |
| `icinga2-agent`   | Icinga 2, which schedules the checks | IcingaAgent                      | `parent-host` and `parent-endpoint` (required), `parent-port`, `endpoint-name`, `ticket` | A command under `[/settings/Icinga/agent/commands]` |
| `icinga2-passive` | Icinga 2, through its REST API    | IcingaClient, Scheduler             | `address`, `username` and `password` (required), `hostname`          | A schedule entry on the `ICINGA` channel |
| `op5`             | Op5 Monitor                       | Op5Client                           | `server`, `user` and `password` (required), `interval`               | A check under `[/settings/op5/checks]` |
| `prometheus`      | Prometheus                        | WEBServer                           | `user`, `password` (required for a new user), `allowed-hosts`        | Nothing: the metrics are scraped |
| `graphite`        | Graphite                          | GraphiteClient, Scheduler           | `address` (required), `hostname`                                     | A schedule entry on the `GRAPHITE` channel, for its performance data |

Icinga 2 is two targets, and `--target icinga2` is refused with the two names: `icinga2-agent` is the
[native agent](../scenarios/icinga-agent.md), where Icinga schedules the checks and this agent runs them;
`icinga2-passive` [submits results](../scenarios/passive-monitoring-icinga.md) through the Icinga 2 REST API and
creates the host and its services there.

#### Secure unless told otherwise

A setting that was not given never makes a target less secure than it could be. Where the secure way needs
something only the operator has, the wizard stops and says what, and names the lower mode as a thing to ask for:

| Target | With nothing said                                             | Less, when asked for                                   |
|--------|---------------------------------------------------------------|--------------------------------------------------------|
| `nrpe` | `tls=certificate`: needs `--set ca=<file>`, or there is no plan | `--set tls=encrypted`, `--set tls=legacy`              |
| `nsca` | A password is needed: without one the key is one everybody knows | `--set encryption=none` for a daemon that takes results unencrypted |
| `nrdp`, `op5` | The url is the operator's; an `http://` one is flagged in the plan's notes | |

A host that was already set up keeps the mode it runs in when the wizard is run again without naming one: an NRPE
server set up as `legacy` or `encrypted` (by the wizard, `nscp nrpe install` or by hand) stays that way, and the plan's
notes still say what that mode means. The same goes for the Prometheus scrape user: a second run finds the web user
holding the `metrics` role rather than adding `prometheus` beside it.

Notes on single targets:

- **`nrpe`.** `tls` is `certificate` (two-way TLS: callers present a certificate issued by `ca`; the default),
  `encrypted` (TLS, callers checked against `allowed-hosts` only) or `legacy` (old `check_nrpe`, nothing verified).
  See [Secure unless told otherwise](#secure-unless-told-otherwise). Checks are aliases,
  which NRPE calls by name, so `allow arguments` is written as `false`; a host that already allows arguments keeps
  doing so, and the plan says that it does.
- **`prometheus`.** Adds a web user with the built-in `metrics` role, which may read the metrics and nothing else,
  and stores its password hashed. A web server that was never set up (certificate, port, the admin password) is set
  up with [`nscp web install`](web-interface.md) first.
- **`nsca`, `nrpe`, `checkmk`, `op5`.** The target's settings are written by the same code as `nscp nsca install`,
  `nscp nrpe install`, `nscp mk install` and `nscp op5 install`, which remain the commands with every option of
  their module.

## Modules and checks

The modules are the ones `nscp discovery --suggest` shows: what was found on the host, and the modules every host is
offered. A module the configuration disables explicitly (`CheckDisk = disabled`) is left alone, and so are the
checks that need it; the plan says so. A module the target itself cannot work without (NRPEServer, the Scheduler
of a passive target, CheckSystem and CheckDisk for Checkmk) is enabled even then, and the plan says that too. One
already loaded under another name (`sched = Scheduler`) is not enabled a second time.

The checks come from what is on the host, the way the module suggestions do. The agent reads the services, the
installed software, the volumes and - on Windows - the scheduled tasks, and one table of rules turns what it finds
into checks. `nscp discovery --suggest-checks` lists them without writing anything:

```
$ nscp discovery --suggest-checks
Found on this host:
  service_mssqlserver (recommended): check_service service=MSSQLSERVER
    SQL Server: the service MSSQLSERVER starts automatically and is running.
  disk_c (recommended): check_drivesize drive=C:
    Fixed volume C: (NTFS, 256 GB): free space.
  mssql_backup (recommended): check_mssql_backup
    SQL Server: the service MSSQLSERVER is running.
  task_nightly (recommended): check_tasksched "filter=title = 'Nightly'"
    Scheduled task \Backup\Nightly is enabled: the result of its last run.
  events_sql_server (recommended): check_eventlog file=Application scan-range=-24h "filter=id in (823, 824, 825, 1105, 9002) and source like 'MSSQL'" "critical=count > 0"
    SQL Server (service MSSQLSERVER): I/O errors, a full filegroup or a full transaction log in the Application log (event 823, 824, 825, 1105, 9002).
For every host:
  cpu: check_cpu
    CPU, memory, uptime and services: worth watching on every host.
  ...
```

| Found on the host | Proposed | Preselected |
|-------------------|----------|-------------|
| A service of software the rules recognise - SQL Server and its agent, IIS, Active Directory, DNS and DHCP server, failover cluster, Hyper-V, Exchange, Docker, MySQL or MariaDB, PostgreSQL, nginx, Apache, Redis, MongoDB, RabbitMQ, Elasticsearch, Proxmox VE, SSH, cron - that starts automatically | `check_service` for that service | Yes |
| A volume | `check_drivesize` for that drive | A fixed volume; a removable or remote one is offered |
| Software a [module is suggested](../api/rest/discovery.md#suggested-modules) for | That module's checks | When a service of it runs or starts automatically; software that is only installed is offered |
| A scheduled task (Windows) that is enabled, not hidden and outside `\Microsoft\` | `check_tasksched` for that task's last result | Yes, unless its name says it is a software updater |
| A Windows role with events known to mean trouble: SQL Server, IIS, Active Directory, DNS server, failover cluster | `check_eventlog` for those event ids over the last 24 hours | Yes |

Every proposal names what it was made for. A service started by hand, a disabled task, a systemd timer (nothing tells
the operator's from the distribution's) and software the rules do not
know get nothing: the rules only speak for what they recognise, and they are a table that grows.

**Nothing is preselected because every host could have it.** `check_cpu`, `check_memory`, `check_uptime` and the
other general checks are listed under *For every host* and added only when asked for: by name (`--checks
cpu,memory`), with `--checks all`, or at the prompt. The general `check_drivesize` is not listed when
every volume already got a check of its own; the other general checks always are.

`--modules suggested` also enables the module of a recommended check, so a host with scheduled tasks gets
CheckTaskSched.

A proposed check runs on the command's default thresholds. Run it before relying on it - `nscp test`, then the
command - and adjust the alias or schedule entry it became: a check that is already critical on a healthy host has
the wrong threshold. An event check looks 24 hours back, so it stays critical for a day after the event.

## What the monitoring server needs

The agent cannot configure the monitoring server, but it can print what the server needs for the checks it was
given:

```
$ nscp setup --export --target nrpe
# Nagios service definitions for web01: one per alias, called through check_nrpe.
define service {
    use                     generic-service
    host_name               web01
    service_description     disk_root
    check_command           check_nrpe!disk_root
}
```

| Target                     | Export                                                                                   |
|----------------------------|------------------------------------------------------------------------------------------|
| `nrpe`                     | A Nagios service definition per alias, calling `check_nrpe` with it.                     |
| `nsca`, `nrdp`             | A passive service definition per schedule entry on the target's channel, stale after twice its interval. |
| `icinga2-agent`            | An Icinga 2 `CheckCommand` and `Service` object per command, run on the agent's endpoint. |
| `prometheus`               | A scrape job for `/api/v2/openmetrics` with the scrape user.                             |
| The others                 | Nothing: the module registers its own objects, or the system needs none.                 |

It reads the saved configuration, so it works at any later time and includes entries added by hand: every alias
under `[/settings/check helpers/alias]`, every schedule entry on the target's channel. The definitions are a
starting point - the templates (`generic-service`), the `check_nrpe` and `check_dummy` commands and the host name
are the usual ones and have to match what the server defines.
