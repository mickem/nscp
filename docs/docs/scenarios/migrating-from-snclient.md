# Migrating from SNClient

**Goal:** Replace SNClient on a host with NSClient++ - one host at a time, keeping the monitoring server, the
services and their check commands - by letting NSClient++ answer on the same ports with the same check names.

SNClient was written to take the place of NSClient++, so most of the way back is already there: the checks have the
same names, `filter=`, `warning=` and `critical=` read the same, and the sections of the ini file match. What does
not carry over is listed first, so you can decide before you start. For a feature-by-feature view of the two agents,
see [NSClient++ compared with SNClient](../comparisons/snclient.md).

---

## What changes, and what does not

| On the host                                   | After the migration                                                           |
|-----------------------------------------------|-------------------------------------------------------------------------------|
| Checks over REST (`check_snclient`, `check_nsc_web`) | Same plugin, same port `8443`. One option is added to the command, see [step 3](#step-3-checks-over-rest). |
| Checks over NRPE                              | Same port `5666`, same `check_nrpe` commands.                                 |
| Check names and arguments                     | The same, with the exceptions in [step 6](#step-6-checks-that-differ).        |
| Aliases, external scripts, wrapped scripts    | Copied section by section, see [step 5](#step-5-carry-the-configuration-over). |
| `node_exporter` / `windows_exporter` on `/node/metrics` | Not in the package. Installed as a service, the exporter is served on another path of the same port, see [step 7](#step-7-prometheus). |
| Managed exporters, the `exporter_exporter` proxy | Served the same way, but NSClient++ does not start or restart them: each runs as a service of its own. |
| Automatic updates                             | Not included. Updates come through your package tooling.                      |
| `$ENV{NAME}` in the ini file                  | Not read. The value is written in the file, or kept in the credential store.  |
| The hashed password (`SHA256:...`)            | Cannot be copied: NSClient++ hashes differently, so you need the password itself. |
| The admin endpoints (`/api/v1/admin/...`)     | Replaced by the NSClient++ [REST API](../api/rest/index.md) and web interface. |

---

## Step 1: Write down what SNClient does on this host

Everything is in `snclient.ini` and the files it includes, `snclient_local*.ini` by default, in `/etc/snclient` or
`C:\Program Files\snclient`. A later file wins over an earlier one, so read them in order. Note:

- **Which listeners are on** under `[/modules]`: `WEBServer`, `NRPEServer`, and the Prometheus ones.
- **Who may connect**: `allowed hosts` under `[/settings/default]`, and any listener section that sets its own.
- **The password.** If the file holds a `SHA256:` hash, get the password from the monitoring server's command
  definition.
- **The certificate**: `certificate`, `certificate key` and, when callers present a certificate, `client
  certificates` or `ca`.
- **Whether callers may pass arguments**: `allow arguments` under `[/settings/WEB/server]`, `[/settings/NRPE/server]`
  and `[/settings/external scripts]`.
- **What is defined on the host**: `[/settings/external scripts/alias]`, `.../scripts`, `.../wrapped scripts` and
  any `[/settings/check/multi/<name>]` section.
- **Where configuration comes from**: an `[/includes]` entry with an `https://` URL.

Then list the commands the monitoring server actually sends to this host. That list is what has to work at the end.

---

## Step 2: Install NSClient++

Both agents listen on `8443` and `5666`, so they cannot both serve those ports at once. Install NSClient++
([Installing](../setup/installing.md)) and stop SNClient before NSClient++ is started on them:

=== "Linux"

    ```bash
    sudo systemctl stop snclient
    ```

=== "Windows"

    ```commandline
    net stop snclient
    ```

Leave SNClient installed until the last step. Starting it again, with NSClient++ stopped, is the way back.

To try NSClient++ while SNClient still answers the monitoring server, give it other ports for now: `--port 8444`
on `nscp web install` and `--port 5667` on `nscp nrpe install` below, and run the commands from step 1 against
those.

---

## Step 3: Checks over REST

Enable the web server with the addresses that were in `allowed hosts` and the certificate SNClient served, so a
monitoring server that verifies the certificate sees no change. Without `--certificate` a self-signed one is
generated.

```commandline
nscp web install --allowed-hosts 10.0.0.0/24 --certificate server.crt --certificate-key server.key --disable-admin
nscp web add-user monitoring --role monitoring --password "<the password>"
```

The `monitoring` role runs checks, with arguments, and reads metrics; it cannot change the agent. Use `--role
restricted` when SNClient had `allow arguments = false` on its web server: that role runs the checks and aliases
the host defines and refuses arguments.

`check_snclient` and `check_nsc_web` call the deprecated `/query/<command>` route unless told otherwise. Tell them to
use the versioned API and to log in as the new user:

```
define command {
    command_name  check_snclient
    command_line  $USER1$/check_snclient -k -a 1 -l monitoring -p '<the password>' -u 'https://$HOSTADDRESS$:8443' $ARG1$
}
```

`-a 1` works against SNClient as well, so the command can be changed before the first host is migrated.

<!-- @formatter:off -->
!!! warning "If the command cannot be changed"
    Without `-a 1` the plugin sends the password in a `password:` header to `/query/<command>`. NSClient++ answers
    that only for a user whose role grants the `legacy` permission or everything, such as `admin`. So the unchanged
    command works when you leave out `--disable-admin` and give `nscp web install` the password with `--password` -
    and the monitoring server then holds a credential that can reconfigure the agent. See the `legacy` role under
    [Securing NSClient++](../setup/securing.md#adding-a-dedicated-user).
<!-- @formatter:on -->

---

## Step 4: Checks over NRPE

Skip this step if `NRPEServer` was not enabled in SNClient.

```commandline
nscp nrpe install --allowed-hosts 10.0.0.5 --verify=none --arguments=safe
```

- `--verify=none` encrypts without asking the caller for a certificate, which is what SNClient does unless `client
  certificates` (or `ca`) is set. If it is set, use `--verify=peer-cert --ca <the CA file>` with `--certificate` and
  `--certificate-key` instead.
- `--arguments=safe` accepts arguments from `check_nrpe` and refuses the characters a shell acts on. Leave the
  option out when SNClient had `allow arguments = false` under `[/settings/NRPE/server]`.

[Active Monitoring with NRPE](nrpe.md) covers the certificates in full.

---

## Step 5: Carry the configuration over

`nsclient.ini` is in `/etc/nsclient` on Linux and in the install folder on Windows. Sections with the same name
hold the same thing:

| In `snclient.ini`                               | In `nsclient.ini`                                                           |
|-------------------------------------------------|-----------------------------------------------------------------------------|
| `[/modules]` `CheckExternalScripts`, `CheckSystem`, `CheckDisk`, `CheckWMI`, `CheckLogFile` | The same keys. `CheckSystem` is the Windows module, `CheckSystemUnix` the one elsewhere. |
| `[/modules]` `CheckAlias`, `CheckMulti`, `CheckDriveIO`, `CheckSwapIO`, `CheckBuiltinPlugins` | No such modules: aliases come with `CheckExternalScripts`, `check_multi` with `CheckHelpers`, disk and swap I/O with `CheckDisk` and the system module, network checks with `CheckNet`. |
| `[/modules]` `CheckEventLog`, `CheckTaskSched`  | Modules of their own in NSClient++; enable them if those checks are used.   |
| `[/settings/default]` `allowed hosts`, `password` | Set by the install commands in steps 3 and 4.                             |
| `[/settings/external scripts/alias]`            | Copy as is.                                                                 |
| `[/settings/external scripts/scripts]`          | Copy as is, with the script files, into the NSClient++ `scripts` folder.    |
| `[/settings/external scripts/wrapped scripts]`, `.../wrappings` | Copy the wrapped scripts. NSClient++ has its own wrappings for `bat`, `vbs` and `ps1`; copy a wrapping only if you changed it. |
| `[/settings/external scripts]` `allow arguments`, `timeout` | The same keys.                                                  |
| `[/settings/check/multi/<name>]`                | No such section. Make it an alias, see below.                               |
| `[/includes]` with files                        | The same section. Note the difference in which file wins, below.            |
| `[/includes]` with an `https://` URL            | [Remote settings](../concepts/settings.md), or [NSClient Fleet](../setup/fleet.md) for many hosts. |
| `[/settings/updates]`, the exporter sections, `[/settings/process memory]` | Nothing to copy.                                 |

Three things read differently:

- **Which value wins.** SNClient reads files top to bottom and the last value wins. In NSClient++ the first value
  found wins, and the file that includes wins over the file it includes. Put local overrides in `nsclient.ini`
  itself and the shared defaults in the included file.
- **`+=`** to append to a value is not understood. Write the whole list on one line.
- **A `check_multi` section** becomes an alias, with each command as one quoted `command=` argument:

    ```ini
    ; snclient.ini
    [/settings/check/multi/health]
    command[cpu] = check_cpu "warn=load > 80"
    command[mem] = check_memory "warn=used > 90%"

    ; nsclient.ini
    [/settings/external scripts/alias]
    check_health = check_multi "command=check_cpu \"warn=load > 80\"" "command=check_memory \"warn=used > 90%\""
    ```

    and the service calls `check_health` where it called `check_multi config=health`.

Restart NSClient++ after editing the file.

---

## Step 6: Checks that differ

Run every command from step 1 against NSClient++ before the host is switched - `nscp test` on the host takes the
same command line the monitoring server sends ([Test mode](../concepts/test-mode.md)). Most answer as before. These
do not:

| In SNClient                                   | In NSClient++                                                                 |
|-----------------------------------------------|-------------------------------------------------------------------------------|
| `check_drive_io`                              | `check_disk_io`                                                               |
| `check_snclient_version`                      | `check_nscp_version`                                                          |
| `check_snclient`, `check_nsc_web` run on the host | `check_remote_nscp`                                                       |
| `check_dummy`                                 | `check_ok`, `check_warning`, `check_critical`                                 |
| `check_index`                                 | None. `nscp test` and the web interface list the queries.                     |
| `check_mailq`, `check_omd`                    | None. Keep them as [external scripts](external-scripts.md).                   |
| `check_http`, `check_tcp`, `check_dns`, `check_ssh` | Queries of the same name, but they take `key=value` arguments and filters rather than the monitoring-plugins options (`-H`, `-p`, `-C`). Rewrite the arguments from the [CheckNet reference](../reference/check/CheckNet.md). |
| `check_multi config=<name>`                   | An alias, see step 5.                                                         |
| `check_temperature`, `check_os_updates`, `check_connections`, `check_kernel_stats` | The same names. Compare the keywords you use in thresholds and output with the [reference](../reference/index.md). |

Where a command does answer, compare three things with what SNClient returned, because they decide whether
thresholds and graphs carry on:

- **Performance data**: the labels and the units. SNClient reports byte values in bytes; a graph that continues
  under the same label in another unit is wrong without saying so.
- **Keywords** used in `warning=`, `critical=`, `filter=` and the syntax options. A keyword SNClient added is
  refused by name, so this shows as UNKNOWN on the first run.
- **The empty case**: what a check answers when the filter matches nothing, with and without `empty-state=`.

---

## Step 7: Prometheus

NSClient++ does not carry `node_exporter` or `windows_exporter`, and does not start exporters. It has two things
in their place, and a scraper can use either or both:

- **Keep the exporter, and the dashboards.** Install the exporter from its own project as a service, listening on
  loopback (`--web.listen-address=127.0.0.1:9100` for `node_exporter`, `127.0.0.1:9182` for `windows_exporter`).
  The `PrometheusExporters` module, which is still marked experimental, then serves it on the agent's port, behind
  its TLS, allowed hosts and login - as SNClient did, on another path:

    ```commandline
    nscp exporters add --preset node
    nscp web add-user prometheus --role metrics --password "<strong password>"
    ```

    ```yaml
    - job_name: node
      metrics_path: /api/v2/exporters/node/metrics    # was /node/metrics
      scheme: https
      basic_auth:
        username: prometheus
        password: <strong password>
      static_configs:
        - targets: ['<ip>:8443']
    ```

    The metric names are the exporter's, so dashboards and alert rules carry on. An exporter SNClient managed or
    proxied is added by name: `nscp exporters add --name postgres --url http://127.0.0.1:9187/metrics`. Nothing
    restarts an exporter that stops; `check_exporter` reports one that does not answer. See
    [Fronting Prometheus Exporters](prometheus-exporters.md).

- **Scrape NSClient++ itself.** It publishes what its own collectors measure on `/api/v2/openmetrics`, under its
  own metric names, so dashboards written for the exporters have to be rewritten for it. The same user reads it:

    ```yaml
    - job_name: nsclient
      metrics_path: /api/v2/openmetrics
      scheme: https
      basic_auth:
        username: prometheus
        password: <strong password>
      static_configs:
        - targets: ['<ip>:8443']
    ```

[Prometheus](prometheus.md) describes the metrics and the labels.

---

## Step 8: Switch over and remove SNClient

1. Stop SNClient, start NSClient++ on `8443` and `5666` (run the install commands again without `--port` if you
   tried it on other ports).
2. Reschedule the host's services and watch one full round of results.
3. When they have been right for as long as you need to trust them, remove SNClient:

=== "Debian / Ubuntu"

    ```bash
    sudo apt remove snclient
    ```

=== "RHEL / Rocky / Alma"

    ```bash
    sudo dnf remove snclient
    ```

=== "Windows"

    Remove *SNClient* under *Installed apps*, or run its `.msi` again and choose to uninstall. The firewall rules
    it added go with `snclient.exe uninstall firewall`, before the uninstall.

=== "macOS"

    ```bash
    sudo /usr/local/bin/snclient_uninstall.sh
    ```

**Going back** before step 3 is stopping NSClient++ and starting SNClient: nothing on the monitoring server was
changed but `-a 1` and the login, which SNClient accepts too - as long as its password is the one in the command.

---

## Troubleshooting

| Symptom                                                        | Cause and fix                                                                                   |
|----------------------------------------------------------------|-------------------------------------------------------------------------------------------------|
| `HTTP 403 Forbidden` on every check                            | The address is not in `allowed hosts`, the password is wrong, or the command still calls `/query/` as a user without the `legacy` permission: add `-a 1 -l monitoring`. |
| `403 Arguments are not allowed for this user`                  | The user has the `restricted` role and the service passes arguments. Make the check an alias, or use the `monitoring` role. |
| The connectivity check is OK but every command is UNKNOWN      | Called without a command the plugin only fetches `/`, which needs no login. Test with a command. |
| A command is not found                                         | Its module is not enabled. `CheckHelpers`, `CheckNet`, `CheckEventLog` and `CheckTaskSched` are separate modules in NSClient++. |
| NSClient++ does not start, "address already in use"            | SNClient still holds the port. Stop it, or use other ports for the trial.                        |
| `check_nrpe` fails in the TLS handshake                        | The NRPE server asks for a client certificate the caller does not send. Install with `--verify=none`, or give `check_nrpe` a certificate. |
| A setting from an included file is ignored                     | The including file sets it too, and wins. See step 5.                                            |
| Thresholds fire differently                                    | A keyword or a unit differs. Compare the command's output on both agents, see step 6.            |

---

## Next steps

- [NSClient++ compared with SNClient](../comparisons/snclient.md) - what each agent does, side by side.
- [Securing NSClient++](../setup/securing.md) - users, roles and the permission policy.
- [Windows Server Health](windows-server-health.md) and [Linux Server Health](linux-server-health.md) - a baseline
  of checks, if the migration is also a clean-up.
- [Web interface](../setup/web-interface.md) - see what the agent measures and try a check from a browser.
