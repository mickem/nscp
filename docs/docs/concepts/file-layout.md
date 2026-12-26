# File layout

Where NSClient++ keeps its files, and which account owns them. This matters most
on Linux, where the agent runs as an unprivileged service account and cannot
write into its own installation directory.

The paths below are the defaults; every one of them is a
[path variable](settings.md#paths) that can be redirected from `boot.ini`.

## Linux

A packaged install (DEB/RPM) splits into three trees: the package itself, the
configuration, and the writable state.

```
/usr/lib/nsclient/            root:root     ${shared-path} - the package, never written after installation
├── modules/                                ${module-path}
├── web/                                    ${web-path}
├── scripts/                                ${scripts}
└── security/
    └── nrpe_dh_*.pem                       shipped DH parameters, ${nrpe-dh}

/etc/nsclient/                root:nsclient 0750  configuration
├── nsclient.ini                            your configuration, plus the fleet include
├── boot.ini                                optional; [paths] overrides live here
└── security/             root:nsclient 0750  ${certificate-path} - written by root, read by the service
    ├── certificate.pem   nsclient  0600    server TLS certificate (WEB, NRPE, NSCA, NSClient), generated at install
    └── ca.pem                              CA that client certificates are verified against, when you use mutual TLS

/var/lib/nsclient/            nsclient      ${data-path} - writable state
├── security/
│   └── agent-state.json      0600          fleet identity: keys, certificates, server urls
├── fleet/                                  ${fleet-folder} - owned by the fleet sync
│   ├── fleet.ini                           rendered fleet configuration (included by nsclient.ini)
│   ├── applied-state.json                  what is currently applied
│   ├── cache/                              downloaded bundles
│   └── scripts/                            scripts staged from bundles (`script root = fleet`)
└── nsclient.sqlite3                        ${storage-path} - agent storage (log file bookmarks, ...), with -wal/-shm beside it

/var/log/nsclient/            nsclient      ${log-path}
└── nsclient.log                            written by `--log-backend file`; the packaged systemd unit logs to the journal
```

The service runs as `nsclient` (see `User=` in the systemd unit), while
`nscp enroll` is normally run with `sudo`. Enrollment therefore hands the files
it writes to the account that owns `${data-path}`, so the service can read its
own identity.

`nsclient.sqlite3` is the store where modules and scripts keep state between
runs. It is created by the first write, and the `-wal` and `-shm` files beside
it belong to it: back up all three together, or the database alone with the
agent stopped. See [Stored state](storage.md).

### Certificates

`${certificate-path}` is `/etc/nsclient/security`. Certificates and keys are
yours, like the ssh host keys: root puts them there — the package's install
script, `nscp nrpe install`, `nscp web install`, or you with your own — and the
service only reads them. That is why the folder is with the configuration and
not under `/var/lib/nsclient`, which the service account can write.

Earlier versions kept it in `/usr/lib/nsclient/security`, inside the package. An
upgrade moves what is there to `/etc/nsclient/security`; see
[Upgrading](../setup/upgrading.md). The shipped DH parameters are package
content and stay where they are, which is what [`${nrpe-dh}`](#nrpe-dh) is
for.

Two different CAs appear in the configuration, and only one of them is in this
folder:

| | Default | Used for |
|---|---|---|
| `ca` of a listener (NRPE, NSCA, NSClient, check_mk) | `${certificate-path}/ca.pem` | Verifying the certificate an **incoming** client presents: mutual TLS, `verify mode = peer-cert`. Yours to provide; nothing reads it while `verify mode` has no `peer`. |
| `${ca-path}` | the distribution's CA bundle, e.g. `/etc/ssl/certs/ca-certificates.crt` | Verifying the server an **outgoing** connection reaches (`check_http`, the NSCP and check_mk clients, a remote configuration). Belongs to the operating system and is not moved or written by NSClient++. |

#### Expiry and renewal

The certificate NSClient++ generates for itself is self-signed and valid for
ten years. Versions up to 0.29 made it valid for one year; a certificate one of
them generated keeps its date until it is replaced (see below). A listener
whose certificate expires within 30 days logs a warning when it starts, with
the command that renews it. To be told in time rather than at the next restart,
monitor the file like any other certificate:

```
check_certificate file=/etc/nsclient/security/certificate.pem
```

which warns 30 days and goes critical 10 days before expiry.

Renewing replaces the certificate, and a client that verifies it
(`verify mode = peer-cert`, with the agent's certificate as its `ca`) trusts
exactly the old one: copy the new certificate to every such client when you
renew. A client with the default `verify mode = none` needs nothing.

`nscp nrpe make-cert --renew-within <days>`, run as root, generates the
certificate when it is missing, replaces it when it expires within that many
days, and otherwise leaves it alone. It replaces only a certificate
NSClient++ generated (self-signed, `CN=generated-certificate`, the key in the
same file) - a certificate you installed is kept whatever its date - and it
exits 2 when it wrote a certificate, which the service then has to be restarted
to serve. `--days` sets the validity of what it writes. To replace a one-year
certificate from an earlier version with a ten-year one:

```
sudo nscp nrpe make-cert --renew-within 365
sudo systemctl restart nsclient
```

The packages also install a systemd timer that runs that renewal once a day,
with a 60-day window, and restarts the service when it renewed. It is
**not enabled**, because renewing on its own breaks the clients that pin the
certificate; enable it where none do, or where the certificate is distributed
along with the configuration:

```
sudo systemctl enable --now nsclient-cert-renew.timer
```

For a shorter cycle than ten years, override the command with a drop-in
(`sudo systemctl edit nsclient-cert-renew.service`), keeping the window
shorter than the validity - `make-cert` refuses one that is not:

```
[Service]
ExecStart=
ExecStart=/bin/sh -c '/usr/sbin/nscp nrpe make-cert --days 365 --renew-within 60; rc=$$?; if [ "$$rc" -eq 2 ]; then systemctl try-restart nsclient.service; exit $$?; fi; exit "$$rc"'
```

<!-- @formatter:off -->
!!! note "Why writable state is not in the install directory"
    `/usr` has to be mountable read-only, and the package directory is owned by
    root while the service is not. An agent that wrote its identity there
    enrolled successfully and then never appeared in the fleet, because the sync
    could not read the file back. Anything the agent writes therefore lives under
    `/var/lib/nsclient` or `/var/log/nsclient`, which the package creates and
    hands to the service account.
<!-- @formatter:on -->

## Windows

Windows has two layouts. **Legacy** is the default and keeps everything beside
the executable; **modern** moves the writable state to `%ProgramData%` and locks
it down. Pick one per installation in `boot.ini`:

```ini
[layout]
mode = modern
```

<!-- @formatter:off -->
!!! warning "Modern is experimental — but more secure"
    **What it fixes.** On the legacy layout everything lives in
    `C:\Program Files\NSClient++\`, which any logged-in user can read — including
    `nsclient.ini` (web and NRPE passwords, and any credentials your checks use),
    the server's TLS private key, the fleet identity's private key, and the log.
    The modern layout moves those to `%ProgramData%\NSClient++\` restricted to
    `SYSTEM` and `Administrators`, and stops the agent needing write access to
    its own install directory.

    **Why experimental.** The layout is sound and the migration is tested, but
    upgrades have not been exercised at scale. Prefer it for **new installs**;
    for **existing installs, test the upgrade in your own environment first** —
    configuration management, backups and scripts that reference the old paths
    are what will notice. Nothing moves unless you ask: an upgrade without the
    property keeps the layout the host already has.

    See [Securing NSClient++](../setup/securing.md#file-layout-windows).
<!-- @formatter:on -->

`legacy` (or leaving the section out entirely) keeps the existing behaviour, so
an upgrade changes nothing until you ask it to. An unrecognised mode is treated
as `legacy` and logged as a warning — a typo never half-moves an installation.

### Switching an existing installation

Editing `boot.ini` by hand changes where the agent *looks*, not where the files
*are*. Use the migration command instead — it moves the files, then records the
choice:

```shell
nscp settings --migrate-layout modern --dry-run    # show the plan, change nothing
net stop nscp
nscp settings --migrate-layout modern              # do it
net start nscp
```

Stop the service first: the agent's database cannot be moved while it is open.
If it is, the command says so and moves nothing. The same goes when the database
cannot be copied, or when the `storage` folder at the destination holds files
already: move aside the one you do not want to keep, and try again. An empty
folder there is used, with the access you gave it.

Run it from an elevated prompt: it writes to the install directory and to a
folder that ends up restricted to SYSTEM and administrators. It is safe to
re-run — a file already at the destination is left alone, so an interrupted
migration can simply be repeated.

What moves, and what does not:

| | |
|---|---|
| `nsclient.ini`, `security\*`, `fleet\`, `storage\`, `cache\`, `log\`, `crash-dumps\` | moved — per-machine state |
| `nrpe_dh_*.pem` | stays — shipped with the package; NRPE finds them through [`${nrpe-dh}`](#nrpe-dh) |
| `windows-ca.pem` | dropped — re-exported from the Windows ROOT store at every start, and a stale trust bundle is worse than none |
| `boot.ini`, `modules\`, `web\`, `scripts\`, the executables | stay — program content. `boot.ini` is what points at the shared folder, so it cannot live inside it; `web\` is [deliberately not writable by the service](#the-web-root-stays-with-the-program) |

Anything else you put under `security\` — your own CA bundle, an extra
certificate — moves with the rest, because stranding a trust anchor breaks TLS
quietly.

`--migrate-layout legacy` moves everything back the same way.

### Choosing the layout at install time

The MSI takes a `LAYOUT` property, on a fresh install and on an upgrade alike:

```shell
msiexec /i NSCP-x64.msi LAYOUT=modern /qn
```

On an upgrade it moves the existing installation's files for you, the same way
the command above does. Leaving the property out keeps whatever the host
already uses — so an upgrade never moves an installation that did not ask to
move, and never moves a modern one back to legacy.

The property is one-way: the installer only moves files *into* the protected
folder, so `LAYOUT=legacy` against a host that is already modern is logged and
ignored rather than recording a layout whose files had not moved. Use
`nscp settings --migrate-layout legacy` for that direction.

<!-- @formatter:off -->
!!! note "Experimental, and opt-in"
    The modern layout has no UI yet: the MSI property and
    `nscp settings --migrate-layout` are the two ways to select it. Recommended
    for new installs; for upgrades, try it on a representative host before
    rolling it out - see [Securing NSClient++](../setup/securing.md#should-you-use-it).
<!-- @formatter:on -->

### Legacy (default)

The service runs as LocalSystem, which can read and write the whole install
directory, so the layout stays together under the installation folder.

```
C:\Program Files\NSClient++\        ${shared-path} = ${exe-path}
├── nscp.exe
├── boot.ini                        [paths] overrides live here
├── nsclient.ini                    your configuration, plus the fleet include
├── nsclient.log                    the default log file sits here, not under log\
├── modules\                        ${module-path}
├── scripts\                        ${scripts}
├── web\                            ${web-path}
├── log\                            ${log-path} (the folder token; set `file name` to use it)
├── cache\                          ${cache-folder}
├── crash-dumps\                    ${crash-folder}
├── storage\                        ${storage-path} - SYSTEM + Administrators only
│   └── nsclient.sqlite3            agent storage, with -wal/-shm beside it
├── security\                       ${certificate-path}
│   ├── agent-state.json            fleet identity: keys, certificates, server urls
│   ├── certificate.pem             server TLS certificate
│   └── nrpe_dh_*.pem
└── fleet\                          ${fleet-folder} - owned by the fleet sync
    ├── fleet.ini
    ├── applied-state.json
    ├── cache\
    └── scripts\
```

### Modern (opt-in)

Only `${shared-path}` moves; everything is defined relative to it, so the whole
writable half follows and the read-only half stays with the program.

```
C:\Program Files\NSClient++\        ${exe-path} - the program, plus boot.ini
├── nscp.exe
├── boot.ini                        [layout] and [paths] live here
├── modules\                        ${module-path}
├── scripts\                        ${scripts}
├── security\
│   └── nrpe_dh_*.pem               shipped DH parameters, ${nrpe-dh}
└── web\                            ${web-path}

C:\ProgramData\NSClient++\          ${shared-path} - SYSTEM + Administrators only
├── nsclient.ini                    your configuration
├── security\                       ${certificate-path}
│   ├── agent-state.json            fleet identity
│   ├── certificate.pem             server TLS certificate
│   └── windows-ca.pem              ${ca-path}, re-exported at every start
├── fleet\                          ${fleet-folder}
├── storage\                        ${storage-path}
│   └── nsclient.sqlite3            agent storage, with -wal/-shm beside it
├── log\                            ${log-path}
├── cache\                          ${cache-folder}
└── crash-dumps\                    ${crash-folder}
```

The agent creates that folder with an explicit DACL granting **SYSTEM** and
**Administrators** full control, and breaks inheritance so `%ProgramData%`'s
default `Users: Read & Execute` does not apply. Without that, moving the
configuration (which holds passwords) and the fleet private key out of Program
Files would make them readable by every account on the machine — a downgrade,
not a fix.

A service that runs under an account of its own is not let in automatically. The
command that creates the folder prints the `icacls` command to run, and an entry
you add for that account stays. See [User account](../setup/securing.md#user-account).

That has a consequence worth knowing: **an ordinary user cannot read the
configuration on the modern layout**, so administrative commands need an
elevated prompt. Running checks does not — the CLI logs to the console and
needs no access to the machine's files.

`check_nrpe` and `check_nscp` read the same `[layout]` setting from the
`boot.ini` next to them, so they resolve `${certificate-path}` to the same place
the service does.

### Stored state

`storage\` holds the agent's store, `nsclient.sqlite3`, where modules and
scripts keep state between runs (log and event log bookmarks, disk trends, web
sessions). It follows the layout, and `nscp settings --migrate-layout` moves
the folder as a whole, the database with its `-wal` and `-shm` files. The agent
restricts it to SYSTEM and Administrators in **both** layouts, so in the legacy
one it is closed although the install folder around it is readable by every
user. A service that runs under an account of its own needs access to it in both
layouts. See [Stored state](storage.md#permissions-and-ownership).

Versions before the SQLite store kept this state in `nsclient.db`, in
LocalSystem's profile folder on both layouts. The service brings it over the
first time it starts; see
[Upgrading from `nsclient.db`](storage.md#upgrading-from-nsclientdb).

### The web root stays with the program

`${web-path}` does **not** follow the layout. It resolves to `${exe-path}\web`
on Windows and to the package directory on unix — both places the running
service cannot write to.

That is deliberate, and it is a security property rather than an oversight. The
web UI is program content: on Windows it ships in the MSI and is never
downloaded, and on unix `nscp web install` fetches it as root. Nothing about
serving those pages requires the service account to be able to change them, and
a web root the service *can* write to turns any compromise of the service into
browser-executed code delivered from your own agent.

The practical consequence is that installing or updating the web UI needs an
elevated prompt (Windows) or `sudo` (unix), the same as any other change to the
installed program.

### `${nrpe-dh}`

The NRPE Diffie-Hellman parameters are the one piece of `security\` that does
not move: they are shipped with the package, replaced on upgrade, and owned by
the installer. That leaves them in Program Files while `${certificate-path}`
points at `%ProgramData%`, so they get a token of their own.

`${nrpe-dh}` is a lookup rather than a fixed path. It answers with
`${modern-nrpe-dh}` (`${certificate-path}`) when that folder actually contains
`nrpe_dh_*.pem`, and otherwise with `${legacy-nrpe-dh}`
(`${exe-path}\security`), where the installer put them. Practical effect: the
shipped parameters are found on either layout, and dropping your own
`nrpe_dh_2048.pem` in beside the rest of the writable state overrides them.
Both candidates are ordinary path tokens, so `boot.ini`'s `[paths]` section and
`--path-override` can name either — or `nrpe-dh` itself, which skips the lookup.

On unix there is no split: the parameters are installed into the package
directory that `${certificate-path}` already names, and both candidates resolve
there.

## Logging

The **service** keeps its log: in `${log-path}/nsclient.log`, or — on Linux,
started by systemd — in the journal. Every other invocation — `nscp client`,
`nscp test`, `check_nrpe` — logs to the console and writes no file, so running
a command never needs write access to the install directory or to any
machine-wide folder.

Ask for a file explicitly if you want one:

```shell
nscp client --query check_ok --log-backend threaded-file
```

### The journal (Linux with systemd)

systemd stores what a unit writes to stdout in the journal, so a log file next
to it would hold every line twice. The packaged unit therefore starts the
service with `--log-backend journal`: no log file, and each console line
carries the level the journal files it at:

| NSClient++ level | Journal priority |
|------------------|------------------|
| `critical`       | `crit` (2)       |
| `error`          | `err` (3)        |
| `warning`        | `warning` (4)    |
| `info`           | `info` (6)       |
| `debug`, `trace` | `debug` (7)      |

```shell
journalctl -u nsclient -p warning --since today
journalctl -u nsclient -f
```

Each message is one journal entry: the source file and line of an error follow
it in parentheses, and line breaks inside a message are written as ` | `.
`level` under `[/settings/log]` still decides what is logged at all; `file
name` and `date format` in the same section, and `max size` under
`[/settings/log/file]`, configure the log file and do nothing while there is
none.

To log to `/var/log/nsclient/nsclient.log` instead — to feed a log shipper that
reads files, say — name the backend in a drop-in (`systemctl edit nsclient`)
and turn the journal copy off:

```ini
[Service]
ExecStart=
ExecStart=/usr/sbin/nscp service --log-backend threaded-file --run
StandardOutput=null
```

`journal` is a backend like `file` and `console`, chosen on the command line
and nowhere else: a service started without it (an init script, a container
entry point, launchd on macOS, a Windows service, a unit of your own) logs to
the file as before.

<!-- @formatter:off -->
!!! note "Changed in 0.16.2"
    On Windows every invocation used to write to a log file beside the
    executable, which an ordinary user could not open — the command worked but
    logging silently degraded. The file backend is now the service's, and the
    default log file moved from `${exe-path}/nsclient.log` into `${log-path}`.
<!-- @formatter:on -->

## Fleet-managed configuration

On both platforms the fleet server's configuration arrives as a separate file
that your configuration includes:

```ini
[/includes]
fleet = ${fleet-folder}/fleet.ini
```

`nscp enroll` writes that include, and so does the MSI when installed with
`FLEET_SERVER`/`FLEET_TOKEN`. The entry is stored unexpanded, so redirecting
`fleet-folder` moves the sync's whole working directory - rendered
configuration, staged scripts and bundle cache - in one step.

Everything under `${fleet-folder}` belongs to the sync and is rewritten on every
change; do not edit those files by hand.

### Local settings win

A setting lookup reads your configuration first and only falls back to an
included file when the key is not set. **Anything configured locally therefore
overrides the fleet-managed value for that key**, and only that key - everything
you have not set locally still comes from the fleet server.

That is a legitimate way to run a host: pin the few settings this machine needs
and manage the rest centrally. It is only a problem when it is a surprise, so
`nscp enroll` points it out if the host already has configuration of its own:

```text
NOTE: this host already has local configuration, and local settings take precedence
      over the fleet-managed ones. ...
```

To hand a setting back to fleet management, remove it from `nsclient.ini` and
let the include supply it again.

Each agent also reports *whether* it has local configuration to the fleet server,
as a `local_config_present` flag on its state report, so the server can show which
hosts are only partly centrally managed. The flag says nothing about **what** is
configured locally - no local configuration is ever uploaded.
