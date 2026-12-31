# IcingaAgent

!!! warning "Experimental"

    This module is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

A native Icinga 2 agent: connects to an Icinga 2 master or satellite over the cluster protocol (JSON-RPC over TLS, port 5665) and runs the checks it schedules, without an icinga2 binary.

`IcingaAgent` makes NSClient++ a native Icinga 2 agent. It connects to an Icinga 2 master or satellite over the Icinga
cluster protocol (JSON-RPC over mutual TLS, port `5665`), the way the PowerShell-only Icinga for Windows does, and runs
the checks the parent schedules on it with `command_endpoint`. There is no `icinga2` binary on the host and no Icinga
configuration to sync: the check definitions live on the master, the checks themselves are NSClient++ queries.

The agent connects out to its parent, so the host needs no inbound firewall opening. It always runs queries only: Icinga
event commands and the master's ad-hoc `execute-command` action are refused.

For a full walkthrough, master side included, see the [Native Icinga 2 Agent](../../scenarios/icinga-agent.md)
scenario.

#### Setting it up

1. On the master, add an `Endpoint` and a `Zone` for the agent (no `host` attribute: the agent connects in) and issue a
   ticket for it:

    ```
    icinga2 pki ticket --cn win-host-01
    ```

2. On the agent, enable the module and point it at the master:

    ```ini
    [/modules]
    IcingaAgent = enabled
    CheckSystem = enabled
    CheckDisk = enabled

    [/settings/Icinga/agent]
    parent host = icinga-master.example.com
    parent endpoint = icinga-master
    endpoint name = win-host-01
    ticket = <the ticket from step 1>
    ```

3. Restart NSClient++. On first start the agent generates a key and a self-signed certificate under `certificate
   directory`, connects, and asks the master to sign it. With a valid ticket the master answers immediately; the agent
   stores the signed certificate and the Icinga CA (`<endpoint name>.crt`, `<endpoint name>.key` and `ca.crt`) and
   reconnects with them. Without a ticket the request waits on the master until `icinga2 ca sign <fingerprint>`.

`parent endpoint` is required, and must be the CN of the master's certificate: a parent presenting any other name is
refused, even one the same CA signed. `endpoint name` must match the agent's `Endpoint` object on the master.

#### Two parents: an HA zone

When the agent's parent zone has two endpoints - two masters, or two satellites - set the other one as the second
parent. The agent then keeps a connection to each at the same time, as the Icinga 2 agent does. That is not optional
redundancy: in an HA zone each parent runs the checks it is responsible for, and a parent the agent is not connected to
fails its share as "not connected".

```ini
[/settings/Icinga/agent]
parent host = icinga-master-1.example.com
parent endpoint = icinga-master-1
second parent host = icinga-master-2.example.com
second parent endpoint = icinga-master-2
endpoint name = win-host-01
ticket = <the ticket>
```

Each parent is verified the same way, against the Icinga CA once the agent holds it, and before that by its own pin:
`parent fingerprint` and `second parent fingerprint`. Each result goes back to the parent that asked for it. A
certificate is stored once, whichever parent signs it. On the first signing both connections reconnect with it; a renewal
reconnects only the connection it came on, and the other keeps running its checks on the certificate it has until it
reconnects or its own parent renews it. While one parent is
unreachable the agent keeps running the other's checks and retries the first about every ten seconds. It logs one error when the parent goes, a warning now and then while it stays down (after 5 minutes, then with a doubling gap up to one an hour) and a line when it is reachable again. Checks run as the
parent that sent them: a permission policy rule for `IcingaAgent` alone covers both, while
`IcingaAgent:icinga-master-1` and `IcingaAgent:icinga-master-2` grant each one separately. An Icinga zone has at most two endpoints, so there is no third parent.

#### Taking over from the Icinga 2 agent

On a host that runs the Icinga 2 agent, `nscp icinga-agent import` does the setup above from that agent's own files:

```
nscp icinga-agent import --dry-run
nscp icinga-agent import
```

It reads the endpoint name from the agent's `constants.conf` and the parent from its `zones.conf`, copies
`<name>.crt`, `<name>.key` and `ca.crt` into the certificate directory, and writes `endpoint name`, `parent endpoint`,
`parent host`, `parent port` and `trust on first use = false` - and, when the agent's parent zone in `zones.conf` is an
HA zone with two endpoints, `second parent endpoint`, `second parent host` and `second parent port` as well. NSClient++ then connects as the endpoint the master
already knows: no ticket, nothing to sign, and the first connection is verified. Stop the Icinga 2 agent before
NSClient++ is restarted, since both cannot be connected under one name; `--stop-icinga` does it as part of the
import.

| Option                                    | Default                                                                  |
|-------------------------------------------|--------------------------------------------------------------------------|
| `--from <directory>`                      | The Icinga 2 data directory: `%ProgramData%\icinga2` on Windows, `/` elsewhere |
| `--certificates`, `--config`              | `<from>/var/lib/icinga2/certs` and `<from>/etc/icinga2`                  |
| `--endpoint-name`                         | `NodeName` in `constants.conf`, else the name of the only key            |
| `--parent-endpoint`, `--parent-host`, `--parent-port` | An endpoint of the agent's parent `Zone` in `zones.conf`; the one other `Endpoint` there when it has no zones |
| `--second-parent-endpoint`, `--second-parent-host`, `--second-parent-port` | The other endpoint of the parent zone, when it has two; left out, with a note, when it has no `host` |
| `--single-parent`                         | Off: when set, only the first parent is configured, even in an HA zone   |
| `--force`                                 | Off: a different key already stored under that name is not replaced      |
| `--stop-icinga`                           | Off: when set, the `icinga2` service is stopped and disabled once the import has succeeded |
| `--dry-run`                               | Off                                                                      |

Nothing is copied unless it would work: the certificate has to be for that endpoint name and that key, and issued by
the CA beside it. The parents are read from the `Zone` objects - the zone the agent's own zone names as `parent` - so
below a satellite the master listed beside it is not taken for a second parent. A parent zone with more than two
endpoints, a `zones.conf` with several endpoints and no zones to tell them apart, and a first parent that connected
to the agent are refused with the option that settles it. The key is written readable by `SYSTEM` and `Administrators` only on Windows, and `0600` on Linux. On Linux, where the import runs as root and the packaged service
as `nsclient`, the imported files are then handed to the service account (the owner of `${data-path}`); when that
fails the command says how to repair it, exits non-zero and leaves the Icinga 2 agent running. The
[migration scenario](../../scenarios/migrating-from-icinga-agent.md) walks through the whole move.

#### How the parent is trusted

Icinga has no public CA: every installation has its own, created on the master. Once the agent holds it (`ca.crt` in
the certificate directory, stored from the master's answer to the certificate request), every connection verifies the
master against it. For the first connection there are three choices:

| How                                                     | First connection                                           |
|---------------------------------------------------------|------------------------------------------------------------|
| Install the master's `ca.crt` up front                  | Verified against the CA, checks run straight away          |
| Set `parent fingerprint` (the master's certificate)     | Verified against the pin, as `node setup --trustedcert`    |
| Neither (the default, `trust on first use = true`)      | Not verified: no checks, but the ticket is sent (see below) |

The CA to install is the master's `/var/lib/icinga2/certs/ca.crt` - the CA certificate, never its key - copied to
`<certificate directory>/ca.crt` by whatever deploys the agent. The fingerprint is what
`openssl x509 -noout -fingerprint -sha256 -in /var/lib/icinga2/certs/<master>.crt` prints on the master. Set
`trust on first use = false` to refuse a first connection that cannot be verified either way.

#### What an unverified first connection gives away

With neither the CA nor a pin, the agent cannot tell the master from anyone else who answers at `parent host` - a
machine on the path, a poisoned DNS record, a wrong address in the configuration. It runs no checks for that peer,
but the certificate exchange itself hands over two things:

- **The ticket.** It is sent in the first message. A ticket is derived from the endpoint name and the master's
  `TicketSalt`: it does not expire and is not used up. Whoever holds it can have the real master sign a certificate
  for this endpoint name, for a key of their own, at any time - and then connect to the master as this agent: report
  check results for the host, and receive the checks meant for it, with whatever the master puts in their arguments.
  The only way to withdraw a ticket is to change `TicketSalt` on the master, which invalidates every ticket it issued.
- **The agent's trust.** The agent stores the CA that peer sends and verifies every later connection against it. A
  peer that answers with its own CA is the agent's parent from then on, and may run every query the permission
  policy grants `IcingaAgent:<parent endpoint>` - every query at all while the policy is off.

Both are avoided by verifying the first connection: install `ca.crt` or set `parent fingerprint`, and set
`trust on first use = false` so a host that was deployed without either refuses to connect rather than falling back.
If the ticket may have gone to the wrong peer, treat it as leaked and change `TicketSalt` on the master; that stops
new certificates being signed with it, but does not revoke one that already was. The agent logs an error each time it
sends the ticket over an unverified connection.

The ticket is a password setting: the settings API and the web UI mask its value.

#### Certificate renewal

The master renews the agent's certificate, as for an Icinga agent. Icinga issues agent certificates for 397 days and
signs a new one - same key, no ticket needed - when the agent asks within 30 days of expiry, or when its CA is newer
than the agent's copy. The agent asks on every connection and, on a connection that stays up, every
`certificate request interval` seconds (default a day, as the Icinga agent does). It checks that the new certificate is
for its own key, stores it and the CA, and reconnects with them; there is nothing to do on either side.

#### Check commands on the master

Checks follow the `ifw-api` convention Icinga 2.14 introduced for Icinga for Windows: import `ifw-api` into the
`CheckCommand` and the master sends the query name (`ifw_api_command`, the command's own name by default) and its
argument definitions (`ifw_api_arguments`) together with the resolved values. The agent expands them the way Icinga
does (`value`, `set_if`, `order`, `skip_key`, `repeat_key`) and passes them to the query as `key=value` tokens, with
any leading dashes removed:

```icinga2
object CheckCommand "check_cpu" {
  import "ifw-api"
  vars.ifw_api_arguments = {
    "warning"  = { value = "$nscp_cpu_warning$" }
    "critical" = { value = "$nscp_cpu_critical$" }
  }
}
```

One generic command runs any query with its arguments written in NSClient++'s own syntax. Icinga reads `$` as a macro,
so `${keyword}` is written `$${keyword}` there:

```icinga2
object CheckCommand "nscp-query" {
  import "ifw-api"
  vars.ifw_api_command = "$nscp_query$"
  vars.ifw_api_arguments = {
    "(arguments)" = { value = "$nscp_arguments$", skip_key = true }
  }
}
```

A `CheckCommand` that does not import `ifw-api` arrives with its name and the macros its own arguments use. The agent
looks the name up among the Icinga commands it knows (next section); one it does not know runs the query of that name
without arguments.

#### Icinga commands under their own names

A host that ran the Icinga 2 agent has services on the Windows commands of the Icinga Template Library. The agent
answers those under their Icinga names, from the variables the service already sets, so the services keep working
unchanged when NSClient++ takes the Icinga agent's place:

| Icinga command                             | Runs                                      | Thresholds from                                                   |
|--------------------------------------------|-------------------------------------------|-------------------------------------------------------------------|
| `disk-windows`                             | `check_drivesize`                         | `disk_win_warn` / `_crit`, in `disk_win_unit`; free, or used with `disk_win_show_used` |
| `memory-windows`                           | `check_memory type=physical`              | `memory_win_warn` / `_crit`, likewise                             |
| `swap-windows`                             | `check_pagefile`, the total               | `swap_win_warn` / `_crit`, likewise                               |
| `load-windows`                             | `check_cpu`                               | `load_win_warn` / `_crit`                                         |
| `procs-windows`                            | `check_process process=*`                 | `procs_win_warn` / `_crit` on the count; `procs_win_user`         |
| `users-windows`                            | `check_users`                             | `users_win_warn` / `_crit`                                        |
| `uptime-windows`                           | `check_uptime`                            | `uptime_win_warn` / `_crit`, in `uptime_win_unit` (`s`, `m`, `h`) |
| `network-windows`                          | `check_network total=only`                | `network_win_warn` / `_crit`, bytes per second, the physical adapters added up |
| `perfmon-windows`                          | `check_pdh counter=...`                   | `perfmon_win_warn` / `_crit`                                      |
| `ping-windows`, `ping4-`, `ping6-windows`  | `check_ping host=...`                     | `ping_win_wrta` / `_wpl`, `ping_win_crta` / `_cpl`                |
| `service-windows`                          | `check_service service=...`               | critical unless running; warning with `service_win_warn`          |
| `update-windows`                           | `check_os_updates`                        | `update_win_warn` / `_crit`; a pending reboot unless `ignore_reboot` |
| `nscp-local`, `nscp-local-*`               | the query in `nscp_query`                 | the command's own `nscp_*` arguments, as they are                 |

The plugins' thresholds are converted into the `-w` / `-c` of the query, with every comparison the way the plugin made
it:

| Icinga threshold | Alerts when the value is | For free space (disk, memory, swap) | Passed as                |
|------------------|--------------------------|-------------------------------------|--------------------------|
| `20`             | above 20                 | 20 or less                          | `~:20` / `@~:20`         |
| `!20`            | 20 or less               | above 20                            | `@~:20` / `~:20`         |
| `[10-20]`        | inside 10 to 20          | outside                             | `@10:20` / `10:20`       |
| `![10-20]`       | outside 10 to 20         | inside                              | `10:20` / `@10:20`       |

A percentage stays one (`20%`); any other number takes the command's unit (`500` with `disk_win_unit = "mb"` is
`500m`). A side the service gives no threshold for is passed as `none`: the plugin did not alert on it, so the
query's own default does not apply either. A use the agent cannot translate - a threshold the plugin would have
refused, a range whose ends are reversed (`[20-10]`, which the plugin never alerts on and the query's `-w` / `-c`
refuse), `service_win_description` - is reported as `UNKNOWN` on the service rather than run as something else.

The result is the query's, not the plugin's: the output text and the performance data labels are NSClient++'s. The
master shows the query that ran as the executed command.

Set `translate commands = false` to turn the built-in translations off. Your own go under `commands`, as
`<Icinga command> = <query> <argument>...`, where an argument may use the macros the master sends:

```ini
[/settings/Icinga/agent/commands]
; an in-house Icinga command, answered by a query
app-queue = check_pdh "counter=\MSMQ Queue($queue$)\Messages in Queue" w=$queue_warn$ c=$queue_crit$
; replace the built-in translation of an ITL command
load-windows = check_cpu time=5m w=$load_win_warn$ c=$load_win_crit$
```

An argument whose macro has no value is left out, and an argument that is one list macro becomes one argument per
element. An alias takes precedence over the built-in translation of the same name, and so does a query another module
already provides under it (an external script or a `CheckHelpers` alias called `disk-windows`): the built-in
translations only answer names the agent would otherwise not know. Values are passed as they are
here: the threshold conversion above applies to the built-in translations only.

Translated or aliased, the query is what the permission policy sees (`CheckDisk.check_drivesize`, not
`disk-windows`), and the thresholds count as arguments from the parent: with `allow arguments = false` only an alias
whose arguments are all its own still runs.

#### Icinga for Windows plugins

A host that ran Icinga for Windows has services on its PowerShell plugins, `Invoke-IcingaCheckCPU` and the like. A
plugin's name is never an NSClient++ query, so the agent answers the ones below with the matching query, built from
the plugin's own parameters, and the services stay as they are:

| Plugin                                  | Runs                         | Parameters understood                                                        |
|-----------------------------------------|------------------------------|------------------------------------------------------------------------------|
| `Invoke-IcingaCheckCPU`                 | `check_cpu`                  | `-Warning`, `-Critical` (load in percent), `-Core`, `-OverallOnly`, `-ThresholdInterval` |
| `Invoke-IcingaCheckMemory`              | `check_memory type=physical` | `-Warning`, `-Critical` on the memory in use, as a size or a percentage      |
| `Invoke-IcingaCheckUsedPartitionSpace`  | `check_drivesize`            | `-Warning`, `-Critical` on the space in use, `-Include`, `-Exclude`, `-RequiredPartition`, `-IgnoreEmptyChecks` |
| `Invoke-IcingaCheckPartitionSpace`      | `check_drivesize`            | the same on the free space; on the space in use with `-CheckUsedSpace`       |
| `Invoke-IcingaCheckUptime`              | `check_uptime`               | `-Warning`, `-Critical`                                                      |
| `Invoke-IcingaCheckService`             | `check_service`              | `-Service`, `-Exclude`, `-Status`, `-FilterStartupType`, `-OverrideNotOk`    |
| `Invoke-IcingaCheckProcessCount`        | `check_process process=*`    | `-Warning`, `-Critical` on the number of processes                           |
| `Invoke-IcingaCheckUsers`               | `check_users`                | `-Warning`, `-Critical` on the number of logged-on sessions, `-Username` with one user |

It works with the `CheckCommand` definitions the plugins ship, which import `PowerShell Base` and take each parameter
from a macro named `Icinga<Plugin>_<Type>_<Parameter>` (`IcingaCheckCPU_Object_Warning`), and with a command that
imports `ifw-api` and lists the parameters in `ifw_api_arguments`. Either way the parameters are found by name.

The plugins' thresholds are ranges in the monitoring plugins format, with units of their own, and are converted to
what the query reads:

| Plugin threshold | Alerts when the value is         | Passed as |
|------------------|----------------------------------|-----------|
| `20`             | above 20                         | `~:20`    |
| `20:`            | below 20                         | `20:`     |
| `~:20`           | above 20                         | `~:20`    |
| `10:20`          | outside 10 to 20                 | `10:20`   |
| `@10:20`         | inside 10 to 20, ends included   | `@10:20`  |

| Plugin unit                                   | Becomes                                             |
|-----------------------------------------------|-----------------------------------------------------|
| `B`, `KB`, `MB`, `GB`, `TB`, `PB` (powers of 1000) | whole bytes: `5GB` is `5000000000b`             |
| `KiB`, `MiB`, `GiB`, `TiB`, `PiB` (powers of 1024) | whole bytes: `5GiB` is `5368709120b`            |
| `%`                                           | stays a percentage                                  |
| `ms`, `s`, `m`, `h`, `d`, `w`, `M`, `y`       | seconds: `20d` is `1728000`; `M` is 30 days         |

Sizes are passed in bytes because the two disagree on the rest: the plugins' `GB` is 1000³ bytes and a query's `g` is
1024³. A threshold on the space or memory in use becomes an expression on `used` (`warning=used > 80%`), since the
`-w` / `-c` of those queries bound what is free. A side without a threshold is passed as `none`.

A size without a unit is a number of bytes, as the current plugins read it: `-Warning 80` on the memory or partition
plugins alerts above 80 bytes, not at 80%. Very old releases of Icinga for Windows took it as a percentage; write `80%`
on a service that still relies on that.

A parameter that has no counterpart is refused by name, and the service goes `UNKNOWN` instead of running as a
check that quietly watches something else: `-SocketFilter` and `-OverallTotalAsSum` on the CPU plugin, the page file
and pages-per-second thresholds of the memory plugin, `-Process` on the process count, more than one `-Username` on the users plugin,
`-OverrideNotFound` on the service plugin, a date as a threshold, a unit that does not fit the value (`5GB` of uptime). `-Verbosity` and
`-NoPerfData` shape the plugin's output and are ignored, as are `-Limit100Percent`, `-DisableProcessList` and
`-MitigateUnknown`.

Some things come out differently, because the query is not the plugin:

- **Output and performance data** are the query's. Graphs start new series under the query's labels.
- **`Invoke-IcingaCheckCPU`** reports every core and the system unless `-OverallOnly` is set, as the plugin does, but
  without `-ThresholdInterval` the query alerts when any of its averages (5 seconds, 1 minute, 5 minutes) is over,
  where the plugin compares the current sample.
- **The partition plugins** look at fixed disks only, so without `-Include` the query is filtered to mounted fixed
  drives. With `-Include` the named drives are checked whatever their type, where the plugin would not find a drive
  that is not a fixed disk.
- **`Invoke-IcingaCheckMemory`** is the physical memory only; the plugin's page file part is `check_pagefile`.
- **`Invoke-IcingaCheckService`** without `-Service` checks the automatic services with the query's own defaults,
  which is what the plugin does there too, though the two do not exclude the same services.
- **`Invoke-IcingaCheckUsers`** counts the sessions somebody is logged on to, at the console or over Remote
  Desktop. The plugin counts every logon session Windows keeps, those of `SYSTEM`, the window manager (`DWM-1`,
  `UMFD-0`) and service accounts among them, so its numbers are higher: a threshold tuned to them needs lowering.
  `-Username` takes the account name as the session has it, without a domain; its case does not matter.

A plugin that is not in the table is passed on as before and answered with `Unknown command`. An entry under
`commands` for the service's Icinga command (`Invoke-IcingaCheckEventlog = check_eventlog ...`) answers it instead,
and takes precedence over the built-in translation, as does a query the agent already has under the plugin's name.
`translate commands = false` turns these translations off together with the ITL's.

#### Which checks the parent may run

The core permission policy decides, as for every other transport: each check runs as the principal
`IcingaAgent:<parent endpoint>`. The module has no allow-list of its own; `allow arguments = false` restricts the parent
to argument-less queries and aliases. Enable the policy and grant the parent what it monitors:

```ini
[/settings/permissions]
enabled = true

[/settings/permissions/policies]
IcingaAgent:icinga-master = CheckSystem.*, CheckDisk.check_drivesize
```

See [Permissions](../../concepts/permissions.md#icingaagent-the-icinga-parent-as-principal).

#### TLS

`tls version` (default `1.2+`) and `allowed ciphers` take the same values as on the other servers and clients. An
invalid value is reported once when the module loads, and the agent does not connect.

#### Not supported yet

Listening for the master (the agent only connects out), check deadlines, and local scheduling while the parent is unreachable: the agent runs what the parent sends while connected and nothing
else, as the new Icinga for Windows does.


## Enable module

To enable this module and allow using the commands you need to add `IcingaAgent = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
IcingaAgent = enabled
```


## Configuration

| Path / Section                                             | Description            |
|------------------------------------------------------------|------------------------|
| [/settings/Icinga/agent](#icinga-agent)                    | Icinga agent           |
| [/settings/Icinga/agent/commands](#icinga-command-aliases) | Icinga command aliases |


### Icinga agent <a id="/settings/Icinga/agent"></a>

Native Icinga 2 agent: connect to an Icinga 2 parent over the cluster protocol and run the checks it schedules.

| Key                                                           | Default Value              | Description                  |
|---------------------------------------------------------------|----------------------------|------------------------------|
| [allow arguments](#allow-arguments)                           | true                       | ALLOW ARGUMENTS              |
| [allowed ciphers](#allowed-ciphers)                           |                            | ALLOWED CIPHERS              |
| [certificate directory](#certificate-directory)               | ${certificate-path}/icinga | CERTIFICATE DIRECTORY        |
| [certificate request interval](#certificate-request-interval) | 86400                      | CERTIFICATE REQUEST INTERVAL |
| [endpoint name](#endpoint-name)                               | runnervm4wwbs              | ENDPOINT NAME                |
| [parent endpoint](#parent-endpoint)                           |                            | PARENT ENDPOINT              |
| [parent fingerprint](#parent-fingerprint)                     |                            | PARENT FINGERPRINT           |
| [parent host](#parent-host)                                   |                            | PARENT HOST                  |
| [parent port](#parent-port)                                   | 5665                       | PARENT PORT                  |
| [second parent endpoint](#second-parent-endpoint)             |                            | SECOND PARENT ENDPOINT       |
| [second parent fingerprint](#second-parent-fingerprint)       |                            | SECOND PARENT FINGERPRINT    |
| [second parent host](#second-parent-host)                     |                            | SECOND PARENT HOST           |
| [second parent port](#second-parent-port)                     | 5665                       | SECOND PARENT PORT           |
| [threads](#worker-threads)                                    | 4                          | WORKER THREADS               |
| [ticket](#ticket)                                             |                            | TICKET                       |
| [tls version](#tls-version)                                   | 1.2+                       | TLS VERSION                  |
| [translate commands](#translate-icinga-commands)              | true                       | TRANSLATE ICINGA COMMANDS    |
| [trust on first use](#trust-on-first-use)                     | true                       | TRUST ON FIRST USE           |


```ini
# Native Icinga 2 agent: connect to an Icinga 2 parent over the cluster protocol and run the checks it schedules.
[/settings/Icinga/agent]
allow arguments=true
certificate directory=${certificate-path}/icinga
certificate request interval=86400
endpoint name=runnervm4wwbs
parent port=5665
second parent port=5665
threads=4
tls version=1.2+
translate commands=true
trust on first use=true
```

#### ALLOW ARGUMENTS <a id="/settings/Icinga/agent/allow arguments"></a>

Whether the parent may pass arguments to the checks it runs. True (the default) because Icinga CheckCommands carry their thresholds as arguments; false runs only argument-less queries and aliases defined on the agent. Which queries the parent may run at all is the permission policy's job (/settings/permissions).


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | allow arguments                                   |
| Default value: | `true`                                            |


**Sample:**

```
[/settings/Icinga/agent]
# ALLOW ARGUMENTS
allow arguments=true
```

#### ALLOWED CIPHERS <a id="/settings/Icinga/agent/allowed ciphers"></a>

OpenSSL cipher list for TLS 1.2 and earlier. Empty (the default) leaves the library's own selection in place. TLS 1.3 suites are not affected by it.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | allowed ciphers                                   |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/Icinga/agent]
# ALLOWED CIPHERS
allowed ciphers=
```

#### CERTIFICATE DIRECTORY <a id="/settings/Icinga/agent/certificate directory"></a>

Where the agent keeps <endpoint name>.crt, <endpoint name>.key and ca.crt. Generated on first start.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | certificate directory                             |
| Default value: | `${certificate-path}/icinga`                      |


**Sample:**

```
[/settings/Icinga/agent]
# CERTIFICATE DIRECTORY
certificate directory=${certificate-path}/icinga
```

#### CERTIFICATE REQUEST INTERVAL <a id="/settings/Icinga/agent/certificate request interval"></a>

Seconds between requests for a renewed certificate on an open connection; one is also sent on every connect. The parent only issues a new certificate within 30 days of the current one expiring (or when its CA is newer than the agent's), so the default, a day like the Icinga agent's, renews in time on a connection that stays up for months. 0 asks only on connect.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | certificate request interval                      |
| Default value: | `86400`                                           |


**Sample:**

```
[/settings/Icinga/agent]
# CERTIFICATE REQUEST INTERVAL
certificate request interval=86400
```

=== "Windows"

    #### ENDPOINT NAME <a id="/settings/Icinga/agent/endpoint name"></a>

    This agent's endpoint name, the CN of its certificate. Must match the Endpoint object on the master. Defaults to the lower-cased host name.


    | Key            | Description                                       |
    |----------------|---------------------------------------------------|
    | Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
    | Key:           | endpoint name                                     |
    | Default value: | `runnervm4wwbs`                                   |


    **Sample:**

    ```
    [/settings/Icinga/agent]
    # ENDPOINT NAME
    endpoint name=runnervm4wwbs
    ```

=== "Linux"

    #### ENDPOINT NAME <a id="/settings/Icinga/agent/endpoint name"></a>

    This agent's endpoint name, the CN of its certificate. Must match the Endpoint object on the master. Defaults to the lower-cased host name.


    | Key            | Description                                       |
    |----------------|---------------------------------------------------|
    | Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
    | Key:           | endpoint name                                     |
    | Default value: | `2e002aa3104a`                                    |


    **Sample:**

    ```
    [/settings/Icinga/agent]
    # ENDPOINT NAME
    endpoint name=2e002aa3104a
    ```

=== "macOS"

    #### ENDPOINT NAME <a id="/settings/Icinga/agent/endpoint name"></a>

    This agent's endpoint name, the CN of its certificate. Must match the Endpoint object on the master. Defaults to the lower-cased host name.


    | Key            | Description                                                           |
    |----------------|-----------------------------------------------------------------------|
    | Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent)                     |
    | Key:           | endpoint name                                                         |
    | Default value: | `sjc22-bm213-45a36c6f-3e28-4eeb-bd14-e76a1b4dcbc7-deed64fb19e2.local` |


    **Sample:**

    ```
    [/settings/Icinga/agent]
    # ENDPOINT NAME
    endpoint name=sjc22-bm213-45a36c6f-3e28-4eeb-bd14-e76a1b4dcbc7-deed64fb19e2.local
    ```

#### PARENT ENDPOINT <a id="/settings/Icinga/agent/parent endpoint"></a>

The parent's endpoint name, the CN of its certificate. Required: a parent presenting any other certificate is refused, even one the Icinga CA signed. It is also the principal checks run as, so the permission policy sees \`IcingaAgent:<parent endpoint>\`.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | parent endpoint                                   |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/Icinga/agent]
# PARENT ENDPOINT
parent endpoint=
```

#### PARENT FINGERPRINT <a id="/settings/Icinga/agent/parent fingerprint"></a>

SHA-256 fingerprint of the parent's certificate, as \`openssl x509 -noout -fingerprint -sha256 -in <cert>\` prints it (colons and the \`SHA256 Fingerprint=\` prefix are optional). Pins the parent on the first connection, before the agent has the Icinga CA - the equivalent of \`icinga2 node setup --trustedcert\`. Once the CA is stored the parent is verified against it instead, so a renewed parent certificate keeps working. Empty (the default): no pin.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | parent fingerprint                                |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/Icinga/agent]
# PARENT FINGERPRINT
parent fingerprint=
```

#### PARENT HOST <a id="/settings/Icinga/agent/parent host"></a>

Address of the Icinga 2 master or satellite to connect to. Empty (the default) leaves the agent disabled.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | parent host                                       |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/Icinga/agent]
# PARENT HOST
parent host=
```

#### PARENT PORT <a id="/settings/Icinga/agent/parent port"></a>

The parent's cluster port.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | parent port                                       |
| Default value: | `5665`                                            |


**Sample:**

```
[/settings/Icinga/agent]
# PARENT PORT
parent port=5665
```

#### SECOND PARENT ENDPOINT <a id="/settings/Icinga/agent/second parent endpoint"></a>

The second parent's endpoint name, the CN of its certificate. Required with \`second parent host\`, for the same reason as \`parent endpoint\`. Checks it schedules run as \`IcingaAgent:<second parent endpoint>\`: a permission policy rule for \`IcingaAgent\` alone covers both parents, one for \`IcingaAgent:<parent endpoint>\` only the first.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | second parent endpoint                            |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/Icinga/agent]
# SECOND PARENT ENDPOINT
second parent endpoint=
```

#### SECOND PARENT FINGERPRINT <a id="/settings/Icinga/agent/second parent fingerprint"></a>

SHA-256 fingerprint of the second parent's certificate, pinning it on the first connection the way \`parent fingerprint\` pins the first parent. Each parent has a certificate of its own, so each has its own pin. Empty (the default): no pin.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | second parent fingerprint                         |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/Icinga/agent]
# SECOND PARENT FINGERPRINT
second parent fingerprint=
```

#### SECOND PARENT HOST <a id="/settings/Icinga/agent/second parent host"></a>

Address of the other endpoint in the parent zone, when that zone has two: two masters, or two satellites. The agent keeps a connection to both parents at the same time, as the Icinga agent does: each of them runs the checks it is responsible for, and a check scheduled by a parent the agent is not connected to fails on that parent. Empty (the default): one parent.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | second parent host                                |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/Icinga/agent]
# SECOND PARENT HOST
second parent host=
```

#### SECOND PARENT PORT <a id="/settings/Icinga/agent/second parent port"></a>

The second parent's cluster port.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | second parent port                                |
| Default value: | `5665`                                            |


**Sample:**

```
[/settings/Icinga/agent]
# SECOND PARENT PORT
second parent port=5665
```

#### WORKER THREADS <a id="/settings/Icinga/agent/threads"></a>

How many checks run at the same time.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | threads                                           |
| Default value: | `4`                                               |


**Sample:**

```
[/settings/Icinga/agent]
# WORKER THREADS
threads=4
```

#### TICKET <a id="/settings/Icinga/agent/ticket"></a>

A ticket from \`icinga2 pki ticket --cn <endpoint name>\` on the master. With it the master signs the agent's certificate right away; without it the request waits for \`icinga2 ca sign\` on the master. Treat it as a password: it does not expire, and whoever holds it can have the master sign a certificate for this endpoint name. The agent sends it to the parent on every connect, so on a first connection that is not verified (no \`ca.crt\`, no \`parent fingerprint\`) it goes to whoever answers at \`parent host\` - and at \`second parent host\`, when there are two parents.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | ticket                                            |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/Icinga/agent]
# TICKET
ticket=
```

#### TLS VERSION <a id="/settings/Icinga/agent/tls version"></a>

Which TLS versions the agent negotiates with its parent, in the same vocabulary as the other servers and clients: an exact version (1.0, 1.1, 1.2, 1.3), a trailing + for that version or later, or \`any\`. The default, 1.2+, is what Icinga 2 accepts out of the box.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | tls version                                       |
| Default value: | `1.2+`                                            |


**Sample:**

```
[/settings/Icinga/agent]
# TLS VERSION
tls version=1.2+
```

#### TRANSLATE ICINGA COMMANDS <a id="/settings/Icinga/agent/translate commands"></a>

Whether the agent answers the Windows check commands of the Icinga Template Library under their Icinga names: \`disk-windows\`, \`load-windows\`, \`memory-windows\`, \`swap-windows\`, \`service-windows\`, \`procs-windows\`, \`uptime-windows\`, \`users-windows\`, \`network-windows\`, \`perfmon-windows\`, \`update-windows\`, \`ping-windows\` and the \`nscp-local\` commands. The master sends such a command with the variables the service set (\`disk_win_warn\`, \`disk_win_path\`, ...); the agent turns them into the matching query and its \`-w\` / \`-c\`, so a host that ran the Icinga 2 agent keeps its services unchanged. True (the default); false runs only \`ifw-api\` commands, the aliases under \`commands\` and queries called by their own name.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | translate commands                                |
| Default value: | `true`                                            |


**Sample:**

```
[/settings/Icinga/agent]
# TRANSLATE ICINGA COMMANDS
translate commands=true
```

#### TRUST ON FIRST USE <a id="/settings/Icinga/agent/trust on first use"></a>

Whether the agent may make its first connection without being able to verify the parent: no \`ca.crt\` in the certificate directory yet and no \`parent fingerprint\`. Only the certificate exchange happens on such a connection, never a check - but the exchange includes the \`ticket\`, and the CA the agent trusts from then on is the one that peer sends. True (the default) is how \`icinga2 node setup\` behaves without \`--trustedcert\`; set it to false to require the CA or the pin up front.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/Icinga/agent](#/settings/Icinga/agent) |
| Key:           | trust on first use                                |
| Default value: | `true`                                            |


**Sample:**

```
[/settings/Icinga/agent]
# TRUST ON FIRST USE
trust on first use=true
```

### Icinga command aliases <a id="/settings/Icinga/agent/commands"></a>

Icinga check commands this agent answers as an NSClient++ query: `<Icinga command> = <query> <argument>...`. An argument may use the macros the master sends with the check, as the command's own arguments do on the master (`disk-windows = check_drivesize drive=$disk_win_path$`): an argument whose macro has no value is left out, and one that is a single list macro becomes one argument per element. An alias here takes precedence over the built-in translation of the same command (see `translate commands`). Commands that import `ifw-api` name their own query and are not looked up here.


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.





