# Nagios NCPA (check_ncpa.py and the Nagios XI Wizard)

**Goal:** Let Nagios Core or Nagios XI poll NSClient++ exactly as it polls a Nagios Cross-Platform Agent (NCPA): with the stock `check_ncpa.py` plugin, the service definitions you already have, and the Nagios XI NCPA wizard, changing nothing on the Nagios side but the host address and the token.

<!-- @formatter:off -->
!!! warning "Experimental"
    The `NCPAServer` module is experimental: it works, but its options and output may still change. The `plugins/`
    node has been there since 0.26.0; the built-in nodes described here come with the releases after 0.29.0.

!!! tip
    Pick this scenario when the Nagios side already speaks NCPA, or when you want Nagios XI's wizard to set a host
    up for you. If you are starting from nothing on Nagios Core, [NRPE](nrpe.md) is the more common choice; both can
    run side by side, since they are separate listeners.
<!-- @formatter:on -->

---

## How NCPA Works

NCPA is **active, pull-style** HTTP: the monitoring server sends an HTTPS request to the agent on port `5693`, naming a *node* in a tree (`cpu/percent`, `memory/virtual`, `disk/logical/|`), and the agent answers with JSON. With thresholds on the request the agent judges the value itself and returns a Nagios status line.

```mermaid
flowchart LR
    M[Nagios Core / XI] -->|check_ncpa.py<br/>HTTPS/5693, token| A[NSClient++<br/>NCPAServer]
    A -->|runs its own check| C[check_cpu, check_memory,<br/>check_drivesize, ...]
    C --> A
    A -->|"{returncode, stdout}"| M
```

NSClient++ serves that API from what it already has. Each NCPA node is answered by one of the agent's own checks, and the request's `-w` and `-c` are handed to that check:

| NCPA node                | Answered by                                   |
|--------------------------|-----------------------------------------------|
| `cpu`                    | `check_cpu`                                   |
| `memory/virtual`, `memory/swap` | `check_memory`, `check_pagefile`, `check_swap_io` |
| `disk/logical/<mount>`   | `check_drivesize`, and for `opts` and the name limits `CheckDisk`'s `storage.volumes` facts |
| `disk/physical/<device>` | `check_disk_io` (Linux and macOS)             |
| `interface/<name>`       | `check_network`                               |
| `services`               | `check_service`                               |
| `processes`              | `check_process`                               |
| `system`                 | `check_uptime` and the system module's `os` facts |
| `user`                   | `check_users`                                 |
| `plugins/<name>`         | any NSClient++ check, alias or external script |

All but the last are what a standard NCPA host is monitored with. `plugins/` is the way to everything else NSClient++ can check.

---

## Quick Setup with `nscp ncpa install`

One command enables the server and the modules its nodes are answered by, switches on the facts the `system` node shows, stores the token and sets who may connect. Run it on the monitored host, in an elevated prompt on Windows (or with `sudo` on Linux), then restart NSClient++:

```commandline
$ nscp ncpa install --token s3cr3t-ncpa-token --allowed-hosts 127.0.0.1,10.0.0.5
Enabled NCPAServer.
Enabled CheckSystem, CheckDisk and CheckSecurity, and the 'os' facts under /settings/system/unix/facts: the NCPA cpu, memory, disk, interface, services, processes, system and user nodes are answered from them.
Token set (stored hashed).
Allowed hosts: 127.0.0.1,10.0.0.5
Restart NSClient++ for the change to take effect.
```

Replace `10.0.0.5` with the address of your Nagios server and the token with a long random string of your own. On Windows, restart with `net stop nscp && net start nscp`; on Linux, `sudo systemctl restart nsclient`.

### Options

| Option | What it does |
|---|---|
| `--token <token>` | The NCPA token, what `check_ncpa.py` passes as `-t` and NCPA calls `community_string`. Stored hashed. Left as it is when not given; until one is set every request is refused. |
| `--allowed-hosts <list>` | Which hosts may connect: a comma separated list of addresses, host names or networks (`10.0.0.0/24`). Written to `[/settings/default]`, as `nscp web install` does, so it also applies to the other servers that inherit it. Left as it is when not given. |
| `--port <port>` | The TCP port to listen on. Left as it is when not given: `5693`, which is what Nagios expects. |
| `--default-units <prefix>` | The unit prefix a byte value is scaled to when the request names none: `k`, `Ki`, `M`, `Mi`, `G`, `Gi`, `T` or `Ti`. Left as it is when not given: `Gi`, which is what a stock NCPA agent ships with. |
| `--web-user <name>` | Also add a REST API user whose password is the NCPA token, and enable `WEBServer`. See [A REST API User That Logs In with the Token](#a-rest-api-user-that-logs-in-with-the-token). Uses `--token`, or the token already set. |
| `--web-allow-changes` | With `--web-user`: the user may also pass arguments to checks, load, unload, enable and disable modules, save the settings and run discovery. |
| `--help` | List the options. |

`install` starts from what is already configured, so a later run only changes what you pass, and running it again is safe. It does not open the firewall: allow TCP `5693` from the Nagios server.

### What it writes

```ini
[/modules]
NCPAServer = enabled
CheckSystem = enabled
CheckDisk = enabled
CheckSecurity = enabled

[/settings/default]
allowed hosts = 127.0.0.1,10.0.0.5

[/settings/NCPA/server]
token = pbkdf2-sha256$100000$ed8f976c...$3a8ee9db...

; /settings/system/windows/facts on Windows
[/settings/system/unix/facts]
os = true

[/settings/disk/facts]
storage.volumes = true
```

The token is stored as a hash, so it cannot be read back out of the configuration. The agent checks the clear text `check_ncpa.py` sends against it.

On macOS `/` is the read-only system volume, whose used share stays low however full the disk is: check the volume
the user's files are on, `'disk/logical/|System|Volumes|Data'`, to catch a full Mac.

### Rotating the token

A second token is accepted beside the first, so the Nagios side can be moved over without a window where checks fail:

```commandline
$ nscp ncpa token --set second-token --backup
The backup token under /settings/NCPA/server has been updated (stored hashed).
Reload the NCPA server or restart NSClient++ for the change to take effect.
```

Switch the service definitions to the new token, then make it the main one with `nscp ncpa token --set second-token`.
A [REST API user that logs in with the token](#a-rest-api-user-that-logs-in-with-the-token) follows that last command
by itself: every web user whose stored password is the token being replaced gets the new one, and the command names
them, so the old token stops opening the REST API as well. `nscp ncpa install --token <token>` does the same. A web
user has one password, so it follows the main token only. `--web-user <name>` makes a user follow the token when its
password is something else, for example after the two were changed apart by hand. It takes only a user that
`install --web-user` added, one whose role carries its own name and that either has a token as its password already or
whose role has exactly the [grants install writes](#a-rest-api-user-that-logs-in-with-the-token): never `admin`, a
built-in name or a user you made by hand, whose account the token would otherwise open.

### A REST API User That Logs In with the Token

A monitoring server that polls the agent over NCPA already holds its token. Nagios XI, for one, writes it into every
service the NCPA wizard creates. A tool on that server that also wants the agent's [REST API](../api/rest/index.md),
to show the agent's modules, settings and log or to run a check by hand, can then log in with the same token. That
saves you creating, storing and rotating a second secret per agent.

```commandline
$ nscp ncpa install --token s3cr3t-ncpa-token --allowed-hosts 127.0.0.1,10.0.0.5 --web-user nagiosxi
...
Token set (stored hashed).
Allowed hosts: 127.0.0.1,10.0.0.5
Enabled WEBServer, with a user 'nagiosxi' that logs in with the NCPA token. Its role 'nagiosxi' reads the agent's state and runs checks without arguments. Allow TCP 8443 (the WEBServer port) from the monitoring server too.
WEBServer was not enabled before, so its built-in administrator is kept out ('disable admin user = true' under /settings/WEB/server). To use it, give it a password with `nscp web password --set <password> --only-web` first, then set that to false.
Restart NSClient++ for the change to take effect.
```

A `WEBServer` that starts for the first time adds an administrator, `admin`, with the password from `/settings/default`.
When `WEBServer` was off, `--web-user` therefore sets `disable admin user = true`, so that account does not come along
with the one you asked for. Web users that were already configured do come back with `WEBServer`: the command names each
one that has a password, with its role. It leaves an agent that already runs `WEBServer` alone. If `WEBServer` was off
but an `admin` user is already configured, or `disable admin user` is set to `false`, nothing is changed and the command
warns that `admin` can log in. To use `admin` later, first give it a password with `nscp web password --set <password>
--only-web`, then set `disable admin user` to `false`: the other way round, a restart in between lets it log in with the
password from `/settings/default`. Without `--only-web` the command also changes the password in `/settings/default`,
which `check_nt` uses. Neither that command nor `nscp web install` enables `admin` again: both say that it is still
disabled.

An agent that loads `WEBServer` only under an alias (`web = WEBServer` under `[/modules]`) is refused, because that
instance reads its users from `/settings/WEB/web/users`: add the user and its role there by hand, or load the module as
`WEBServer = enabled`.

On an agent whose token is already set, `nscp ncpa install --web-user nagiosxi` adds the user and leaves the token
as it is. The REST API listens on port `8443` and shares `allowed hosts` and the certificate with the NCPA listener,
so open the port to the same servers. The user logs in with HTTP Basic authentication: the user name, and the token
as the password.

The role decides what the token unlocks. There are two levels:

| | Grants | What the token can do |
|---|---|---|
| Default | `public`, `login.get`, `info.get`, `info.get.version`, `modules.list`, `modules.get`, `settings.get`, `logs.list`, `queries.list`, `queries.get`, `queries.execute.noargs`, `aliases.list` | Read the agent's version, modules, settings (secrets masked) and log, and run checks without arguments, as over NCPA. |
| `--web-allow-changes` | The above, plus `queries.execute`, `modules`, `modules.load`, `modules.unload`, `modules.enable`, `modules.disable`, `settings.save`, `discovery.run` | Also pass arguments to checks, load, unload, enable and disable modules, save the settings so a module change outlasts a restart, and run the [discovery](../api/rest/discovery.md) probes that suggest modules. |

Neither level holds `settings.put` (which writes any key, users and roles included, and so makes its holder an
administrator) or `settings.delete`, and neither may reload the agent. `settings.save` writes the settings out as a
whole, so the changes level also saves what somebody else changed in memory and had not saved yet. `discovery.run` is
an administrator's grant, which only the built-in `full` role holds otherwise; that is why it comes with the changes
level only. Re-run the install with or without `--web-allow-changes` to change the level.

The name is the user's and its role's alone. The install refuses a name WEBServer uses itself (`admin`, `anonymous`
and the built-in roles `legacy`, `full`, `client`, `monitoring`, `restricted` and `metrics`), a web user that already
exists with another role or with a password that is not the NCPA token, and a role that already exists without such
a user, so it never replaces a password or grants it did not write. `--token` cannot be empty.

#### Setting it up by hand

The command writes nothing you could not write yourself. To set it up with the `web` commands, for example on an agent
you manage with a configuration tool, give the user the token as its password and a role of its own:

```commandline
$ nscp web add-role --role nagiosxi --grant public,login.get,info.get,info.get.version,modules.list,modules.get,settings.get,logs.list,queries.list,queries.get,queries.execute.noargs,aliases.list
$ nscp web add-user --user nagiosxi --role nagiosxi --password s3cr3t-ncpa-token
$ nscp settings --path /settings/WEB/server --key "disable admin user" --set true
$ nscp settings --path /modules --key WEBServer --set enabled
```

Leave the `disable admin user` line out if you use the web UI's `admin` account.

Append `,queries.execute,modules,modules.load,modules.unload,modules.enable,modules.disable,settings.save,discovery.run` to the
grants for the changes level. `add-user` stores the password hashed. Either way the result in `nsclient.ini` is:

```ini
[/modules]
WEBServer = enabled

; written only when WEBServer was not enabled before
[/settings/WEB/server]
disable admin user = true

[/settings/WEB/server/roles]
nagiosxi = public,login.get,info.get,info.get.version,modules.list,modules.get,settings.get,logs.list,queries.list,queries.get,queries.execute.noargs,aliases.list

[/settings/WEB/server/users/nagiosxi]
password = pbkdf2-sha256$100000$ed8f976c...$3a8ee9db...
role = nagiosxi
```

`install` writes the very hash it stored for the token, so `password` and `token` hold the same value. A file written
by hand may also hold the token in clear text in both places, though the hash is better. That equality is how a
rotation finds the user, so when the two hold different values (two hashes of the same token, say) name the user with
`nscp ncpa token --set <token> --web-user <name>`, and when you rotate the token by hand, change the user's password
with it.

---

## Step 1: Verify the Listener

From the Nagios server, ask the agent the question the XI wizard asks first. `-k` is there because the agent's generated certificate is self-signed:

```commandline
$ curl -k "https://agent.example.com:5693/testconnect/?token=s3cr3t-ncpa-token"
{"value":"Success."}
```

A wrong token answers `{"error":"Bad token."}`. No answer at all means the port is closed or the Nagios server is not in `allowed hosts`; see [Troubleshooting](#troubleshooting).

Then list the tree with the plugin. `check_ncpa.py` ships with NCPA and with Nagios XI; on Nagios Core, copy it from the [NCPA repository](https://github.com/NagiosEnterprises/ncpa/tree/master/client) into your plugin directory.

```commandline
$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M disk/logical -l
```

That prints one entry per mounted file system. A mount point is written NCPA's way, with every `/` (or `\`) as `|`: `|` is `/`, `|var|lib` is `/var/lib` and `C:|` is `C:\`.

---

## Step 2: The Standard Checks

These are the checks the Nagios XI wizard generates and most NCPA service definitions use. The output shown is what an NSClient++ agent on Linux answers to `check_ncpa.py` 3.1.2.

**CPU.** `aggregate=avg` makes the per-core list one value:

```commandline
$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M cpu/percent -w 20 -c 40 -q 'aggregate=avg'
OK: Percent was 1.00 % | 'percent'=1.00%;20;40;
```

**Memory and swap:**

```commandline
$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M memory/virtual -w 80 -c 90
OK: Memory usage was 2.90 % (Available: 15.26 GiB, Total: 15.71 GiB, Free: 15.26 GiB, Used: 0.45 GiB) | 'available'=15.26GiB;;; 'total'=15.71GiB;;; 'percent'=2.90%;80;90; 'free'=15.26GiB;;; 'used'=0.45GiB;;;

$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M memory/swap/percent -w 50 -c 80
OK: Percent was 0.00 % | 'percent'=0.00%;50;80;
```

**Disk.** Quote the node so the shell leaves the `|` alone:

```commandline
$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M 'disk/logical/|' -w 70 -c 90
OK: Used disk space was 4.80 % (Used: 12.19 GiB, Free: 56.55 GiB, Total: 251.97 GiB) | 'used'=12.19GiB;;; 'free'=56.55GiB;;; 'total'=251.97GiB;;;
```

On Windows the node is `'disk/logical/C:|'`.

**Network bandwidth.** `-d` asks for a rate and `-u M` for megabytes. Without `-d` the value is everything since boot, as in NCPA:

```commandline
$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M interface/eth0/bytes_sent -d -u M -w 10 -c 100
OK: Bytes_sent was 0.01 MB/s | 'bytes_sent'=0.01;10;100;
```

On Windows an interface is named by its connection (`Ethernet`), as NCPA names it, not by the adapter.

**Services.** CRITICAL unless the service is in the state named:

```commandline
$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M services -q 'service=ssh,status=running'
OK: ssh is running
```

A service that does not exist answers `UNKNOWN: No services found for service names: ssh`.

**Processes.** A count, of everything or of the processes selected by name, path, user, command line, CPU or memory use, with the processes listed below the line. `-c 1:` is CRITICAL below one, and `short_output=1` leaves the list out:

```commandline
$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M processes -q 'short_output=1' -u M -w 150 -c 250
OK: Process count was 89 
Short output enabled, skipping process details.

Total Memory: 2.31 % (VMS 44201.92 MB, RSS 388.35 MB)
Total CPU: 24.81 %
 |  'process_count'=89;150;250; 'cpu'=24.81%;;; 'memory'=2.31%;;; 'memory_vms'=44201.92MB;;; 'memory_rss'=388.35MB;;;

$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M processes -q 'name=nscp' -c 1:
OK: Process count for processes named nscp was 1 
Processes Matched
PID: Name: Username: Exe: Memory: CPU
-----------------------------------
21586: nscp: root: 0.59 % (VMS 1.25 GiB, RSS 0.09 GiB): 0.25 %

Total Memory: 0.59 % (VMS 1.25 GiB, RSS 0.09 GiB)
Total CPU: 0.25 %
 |  'process_count'=1;;1:; 'cpu'=0.25%;;; 'memory'=0.59%;;; 'memory_vms'=1.25GiB;;; 'memory_rss'=0.09GiB;;;
```

The filters are NCPA's: `-q 'username=www-data,mem_rss=500' -u M` counts the processes of `www-data` that hold 500 MB or more. The CPU use is measured over one second, which the check waits for on Linux and macOS. On Windows it is read from the collector, which `nscp ncpa install` switches on (`process cpu = true` under `/settings/system/windows`).

**Uptime and users:**

```commandline
$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M system/uptime
OK: Uptime was 8 minutes 15 seconds | 'uptime'=495.00s;;;

$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M user/count -w 5 -c 10
OK: Count was 0 users | 'count'=0;5;10;
```

`-w` and `-c` take Nagios ranges (`80`, `10:`, `@10:20`). The exit code follows the status line, so a value over `-w` exits 1 and Nagios shows WARNING.

---

## Step 3: Run NSClient++ Checks through `plugins/`

Everything else NSClient++ can check is behind the `plugins/` node: every check, alias and external script, by name.

```commandline
$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M plugins/check_cpu
OK: CPU load is ok.|'total 5s'=1%;80;90 'total 1m'=0%;80;90 'total 5m'=0%;80;90
```

The answer is the check's own output, unchanged. `check_ncpa.py -M plugins -l` lists the names.

Arguments are refused by default, as on the NRPE server, so a caller can run the checks the agent defines but cannot shape what they do:

```commandline
$ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M plugins/check_cpu -a 'warning=load>80'
UNKNOWN: Arguments are not allowed (set 'allow arguments = true' under /settings/NCPA/server).
```

There are two ways on from there:

- **Define an alias** on the agent with the arguments fixed, and poll the alias. This is the safer one.

    ```ini
    [/modules]
    CheckHelpers = enabled

    [/settings/external scripts/alias]
    alias_cpu_strict = check_cpu "warning=load > 60" "critical=load > 80"
    ```

    ```commandline
    $ check_ncpa.py -H agent.example.com -t s3cr3t-ncpa-token -M plugins/alias_cpu_strict
    ```

- **Allow arguments** with `allow arguments = true` under `[/settings/NCPA/server]`. Every holder of the token can then run every exposed check with arguments of its choosing, so narrow what is exposed with `plugins` (a comma separated list of names, or `scripts` for external scripts only).

The `-w`, `-c` and `-u` options of `check_ncpa.py` do not apply to `plugins/`: thresholds belong in the check's own arguments.

---

## Step 4: Nagios Core Configuration

The definitions are the ones the NCPA documentation gives, and existing ones keep working: only the host address and the token change.

```
define command {
    command_name    check_ncpa
    command_line    $USER1$/check_ncpa.py -H $HOSTADDRESS$ $ARG1$
}

define host {
    use             generic-host
    host_name       agent01
    address         agent.example.com
}

define service {
    use                   generic-service
    host_name             agent01
    service_description   CPU Usage
    check_command         check_ncpa!-t 's3cr3t-ncpa-token' -P 5693 -M cpu/percent -w 20 -c 40 -q 'aggregate=avg'
}

define service {
    use                   generic-service
    host_name             agent01
    service_description   Memory Usage
    check_command         check_ncpa!-t 's3cr3t-ncpa-token' -P 5693 -M memory/virtual -w 80 -c 90
}

define service {
    use                   generic-service
    host_name             agent01
    service_description   Disk Usage on /
    check_command         check_ncpa!-t 's3cr3t-ncpa-token' -P 5693 -M 'disk/logical/|' -w 70 -c 90
}

define service {
    use                   generic-service
    host_name             agent01
    service_description   SSH Service
    check_command         check_ncpa!-t 's3cr3t-ncpa-token' -P 5693 -M services -q 'service=ssh,status=running'
}
```

Keep the token out of world-readable files: put it in `resource.cfg` as a `$USERn$` macro and write `-t '$USER10$'`.

---

## Step 5: The Nagios XI Wizard

In Nagios XI, run **Configure → Configuration Wizards → NCPA** and give it the agent's address, port `5693` and the token. The wizard works in two steps, and NSClient++ answers both:

1. It tests the connection with `/testconnect/`, the request from [Step 1](#step-1-verify-the-listener).
2. It reads the `cpu`, `memory`, `disk`, `interface`, `services` and `processes` nodes to offer you the disks, interfaces, services and processes found on the host, and writes the checks from [Step 2](#step-2-the-standard-checks) for the ones you tick.

If the wizard stops at the first step, work through [Troubleshooting](#troubleshooting) with the `curl` command from Step 1, run from the XI server.

To manage the agent from XI beyond the wizard's one-time setup, add a
[REST API user that logs in with the token](#a-rest-api-user-that-logs-in-with-the-token): XI already holds the token,
so a tool on the XI server can reach the agent's REST API without another secret.

---

## Replacing an NCPA Agent on a Host

Because the port, the token and the node names are the same, a host can be moved from NCPA to NSClient++ without touching Nagios:

1. Stop and disable the NCPA service on the host, so port `5693` is free.
2. Run `nscp ncpa install` with the token from NCPA's `ncpa.cfg` (`community_string` under `[api]`) and the Nagios server in `--allowed-hosts`.
3. Restart NSClient++ and run a few of the host's existing checks by hand.

Check these before relying on it, since they are where the answers differ from a real agent:

| What | Difference |
|---|---|
| `windowscounters/`, `logs/`, `disk/mount`, and `disk/physical` on Windows | Not served. Use `plugins/` with `check_pdh`, `check_eventlog` or `check_disk_io`. |
| `cpu/user`, `cpu/system`, `cpu/idle` | Percentages here; NCPA reports the seconds of CPU time since boot, labelled `ms`. `cpu/percent` means the same in both. |
| Process checks | Names are matched with case. The CPU use is the last second's, and on Windows it needs `process cpu = true` under `/settings/system/windows`, which `nscp ncpa install` sets. |
| Custom plugins in NCPA's `plugins/` directory | Register them as [external scripts](external-scripts.md); they are then served under the same `plugins/<name>`. |

The [NCPAServer reference](../reference/client/NCPAServer.md#differences-from-a-real-ncpa-agent) has the full list.

---

## Securing the Endpoint

- **The token is the only credential**, and it travels in the URL. With `--web-user` it also opens the REST API, to
  the [level you chose](#a-rest-api-user-that-logs-in-with-the-token): whoever can read the token on the monitoring
  server (in Nagios XI, anyone who may edit the configuration) can do what that role allows. Use a long random one, keep TLS on, and rotate it with the backup token. Ten wrong tokens in a row from one address block that address for a minute.
- **`allowed hosts` decides who may connect at all.** A host outside the list is disconnected before the TLS handshake. List the Nagios servers and nothing else.
- **A token holder can read host details** through the built-in nodes: the host name and OS, the names of logged-on users, the services, and the process list with command lines. The `plugins` setting does not restrict those nodes. See the [security notice](../security/notices.md#ncpa-server-the-built-in-nodes-report-host-details-to-token-holders).
- **TLS.** The listener uses the WEB server's certificate and generates a self-signed one when none exists. `check_ncpa.py` only verifies it when run with `-s`; install a certificate from your own CA and add `-s` to have Nagios check who it is talking to.
- **Leave `allow arguments` off** unless you need it, and narrow `plugins` when you turn it on.
- Set `expose version = false` to answer `system/agent_version` with `hidden`.

---

## Troubleshooting

### `UNKNOWN: An error occurred connecting to API. (Connection error: ... Connection refused)`

Nothing is listening on the port. Check that NSClient++ was restarted after `install`, and look in the log for the listener's line (`NCPA: listening on 0.0.0.0:5693`). If the log says the server is `refusing to start` over its certificate, fix the certificate: the server will not send the token in clear text.

### The connection is closed at once, or times out

The Nagios server is not in `allowed hosts`, or a firewall drops TCP `5693`. The agent logs each refused address. `--allowed-hosts` replaces the list, so pass every address again.

### `CRITICAL: Incorrect credentials given.`

The token is wrong, or none is set. The agent's log says which: `NCPA: rejected request from 10.0.0.5: wrong token.` Set it again with `nscp ncpa token --set <token>` and restart. After ten failures in a row the address is blocked for a minute, so wait before retrying.

### `UNKNOWN: The node (...) requested does not exist.`

Either the node is not one NSClient++ serves (see the table under [Replacing an NCPA Agent](#replacing-an-ncpa-agent-on-a-host)), or the module that answers it is not loaded. `check_ncpa.py -M <node> -l` on the parent shows what is there. In the first seconds after a start a node can also be missing while its check's collector warms up.

### `system` shows only `node`, `uptime`, `time` and `agent_version`

The `os` facts are off. `nscp ncpa install` switches them on; by hand, set `os = true` under `[/settings/system/windows/facts]` or `[/settings/system/unix/facts]`. The NCPA server page of the web UI reports this and a missing module, and has a button for the facts.

### `UNKNOWN: Arguments are not allowed`

A `plugins/` request carried arguments. Define an alias or allow arguments, as in [Step 3](#step-3-run-nsclient-checks-through-plugins).

---

## Next Steps

- [NCPAServer reference](../reference/client/NCPAServer.md): every setting, every node, and how thresholds are translated
- [External Scripts](external-scripts.md): add your own scripts and serve them under `plugins/`
- [Active Monitoring with NRPE](nrpe.md): the other way to poll NSClient++ from Nagios Core
- [Windows Server Health](windows-server-health.md) and [Linux Server Health](linux-server-health.md): the native checks behind the NCPA nodes, with their own thresholds
