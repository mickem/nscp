# Installing NSClient++

This is a growing process before it was all manual but slowly we are getting a more "automated" installation process so
hopefully this will keep improving in the future as well and some of the steps might go away.

See [Supported platforms](supported-platforms.md) for the Windows and Linux version matrix, including the difference between the standard and legacy Windows editions.


## Table of Contents

- [Introduction](#introduction)
  - [Configuration](#configuration)
  - [Windows Firewall](#windows-firewall)
- [Installing on Linux (.deb / .rpm)](#installing-on-linux-deb-rpm)
  - [Debian / Ubuntu](#debian-ubuntu)
  - [Rocky / RHEL / Fedora-family](#rocky-rhel-fedora-family)
  - [Saving configuration from the web UI](#saving-configuration-from-the-web-ui)
  - [Installing the web UI bundle](#installing-the-web-ui-bundle)
  - [Offline / air-gapped UI install](#offline-air-gapped-ui-install)
- [Installing on macOS (.pkg)](#installing-on-macos-pkg)
  - [What the installer does](#what-the-installer-does-macos)
  - [Managing the service](#managing-the-service-macos)
  - [File locations (macOS)](#file-locations-macos)
  - [Uninstalling](#uninstalling-macos)
  - [What is not in the macOS build yet](#what-is-not-in-the-macos-build-yet)
  - [What works differently on macOS](#what-works-differently-on-macos)
- [Verifying the download](#verifying-the-download)
  - [Step 1: Check that the file came from this project](#step-1-check-that-the-file-came-from-this-project)
  - [Step 2: Get the SBOM for that file](#step-2-get-the-sbom-for-that-file)
  - [Step 3: List the third-party components](#step-3-list-the-third-party-components)
  - [Step 4: Check a component against its upstream project](#step-4-check-a-component-against-its-upstream-project)
  - [Step 5 (optional): Read how the build used them](#step-5-optional-read-how-the-build-used-them)
  - [Checking the files you installed](#checking-the-files-you-installed)
  - [What this proves, and what it does not](#what-this-proves-and-what-it-does-not)
- [Automated installation (Windows MSI)](#automated-installation-windows-msi)
  - [Basic command line](#basic-command-line)
  - [MSI Options](#msi-options)
  - [On-disk layout (LAYOUT)](#on-disk-layout-layout)
  - [Features](#features)
  - [Silent install](#silent-install)
  - [Visual C++ runtime](#visual-c-runtime)
  - [Windows Server Core](#windows-server-core)
  - [Debugging](#debugging)
- [Specifying your monitoring tool](#specifying-your-monitoring-tool)
- [Enrolling with a fleet server](#enrolling-with-a-fleet-server)
  - [Fleet MSI properties](#fleet-msi-properties)
  - [Running the installer with fleet arguments](#running-the-installer-with-fleet-arguments)
  - [Checking the enrollment](#checking-the-enrollment)
  - [What the installer does](#what-the-installer-does)
  - [Enrolling after installation](#enrolling-after-installation)
- [Copy configuration from a HTTP server](#copy-configuration-from-a-http-server)
- [Use configuration from a HTTP server](#use-configuration-from-a-http-server)

## Introduction

NSClient++ comes with an interactive installer (MSI) which is the preferred method of installation.
There is also a command line option for registering (and de-registering) the service but as the Installer is the
preferred way.

More detailed information on how to do silent installs and automated installs in large environments can be found below.
For most people installing NSClient++ is simply running the MSI entering some options and clicking next.
**BUT** this is only where the fun begins. After installing NSClient++ you need to configure it.

### Configuration

NSClient++ support multiple configuration storage backends but here we will assume you are using the ini file which is
the default.

To check where the configuration is stored, you can run the following command:

```
$ nscp settings --show
INI settings: (ini://${shared-path}/nsclient.ini, C:\source\build\x64\dev/nsclient.ini)
```

Now this configuration can include other configuration backends and files so your setup might be more complicated.
For details on the configuration options check the [the reference documentation](../reference/index.md)

### Windows Firewall

1. Windows firewall exception for NRPE and check_nt is installed (optionally) by the installer.
   If you have another firewall then the built-in one you might have to manually add exceptions to all incoming traffic
   if you which to use check_nrpe and/or check_nt.
2. External Firewall (optional)

Firewall configuration should be pretty straight forward:

- If you use NRPEServer (check_nrpe, NRPEListener) you need the NRPE port open (usually 5666) from the Nagios server
  towards the client.
- If you use the NSClientServer (check_nt, NSClientListener) you need the (modified) NSClient port open (usually 12489)
  from the Nagios server towards the client.
- If you use the NSCA Module (passive checks) you need the NSCA port open from the client towards the Nagios server.
  client:* -> Nagios:5667
- Also be aware that ports are configurable so if you override the defaults you obviously need to update the firewall
  rules accordingly.
- There a multitude of other protocol which you can also use with NSClient++ (including, NRPE, NSCA, Syslog, SMTP, etc
  etc) so please review what your firewall setup in conjunction with you NSClient++ design.

| Protocol   | Source | Source port | Destination   | Destination port | Comment                                                        |
|------------|--------|-------------|---------------|------------------|----------------------------------------------------------------|
| NRPE       | Nagios | <all>       | client        | 5666             | The nagios server initiates a call to the client on port 5666  |
| NSClient   | Nagios | <all>       | client        | 12489            | The nagios server initiates a call to the client on port 12489 |
| NSCA       | client | <all>       | Nagios        | 5667             | The client initiates a call to the Nagios server on port 5667  |
| NRPE-proxy | client | <all>       | remote-client | 5666             | The client initiates a call to the remote client on port 5666  |

- **Nagios** is the IP/host of the main monitoring server
- client is the Windows computer where you have installed NSClient++
- remote-client is the "other" client you want to check from NSClient++ (using NSClient++ as a proxy)

All these ports can be changed so be sure to check your nsclient.ini for your ports.

## Installing on Linux (.deb / .rpm)

On Linux NSClient++ ships as a standard `.deb` (Ubuntu / Debian) or `.rpm`
(Rocky / RHEL / AlmaLinux / Fedora) package. See the [package matrix in
README.md](https://github.com/mickem/nscp#which-package-to-download) for the
file to download from the
[releases page](https://github.com/mickem/nscp/releases).

<!-- @formatter:off -->
!!! important
    The Linux packages **do not include the web management UI**. The daemon,
    REST API, NRPE/NSCA listeners and all check modules are bundled in the
    `.deb`/`.rpm` as usual; only the React/Vite frontend lives in a separate
    release artifact (`NSCP-Web-<version>.zip`). Run `sudo nscp web
    install-ui` after installing the package to fetch the matching UI bundle.
    See [Installing the web UI bundle](#installing-the-web-ui-bundle) below.

    This split is driven by Debian/Fedora packaging policy (no `npm install`
    during package builds) and only applies to the Linux packages. The
    Windows MSI keeps bundling the UI inline.
<!-- @formatter:on -->

### Debian / Ubuntu

```bash
# Replace the file name with the one matching your release / arch from
# the README package matrix.
sudo apt install ./NSCP-<version>-ubuntu-24.04-amd64.deb
```

`postinst` enables and starts the `nsclient` systemd service. The first-install
output also reminds you that the UI hasn't been fetched yet:

```
NSClient++: web UI is not installed. Run 'nscp web install-ui' as root to fetch it.
```

Until you run that command, hitting the web port in a browser will show a
small built-in placeholder page that repeats the instruction. The REST API,
NRPE, NSCA and all other listeners work normally without the UI bundle.

### Rocky / RHEL / Fedora-family

```bash
sudo dnf install ./NSCP-<version>-rocky-10-x86_64.rpm
```

Same as above: the service starts immediately, and the UI bundle needs a
separate `sudo nscp web install-ui` step.

### File locations

The official `.deb`/`.rpm` packages install under the standard FHS prefix
`/usr`:

| What                  | Location                       |
|-----------------------|--------------------------------|
| Daemon                | `/usr/sbin/nscp`               |
| Check modules         | `/usr/lib/nsclient/modules`    |
| Private libraries     | `/usr/lib/nsclient`            |
| Scripts / web         | `/usr/lib/nsclient/{scripts,web}` |
| Shipped DH parameters | `/usr/lib/nsclient/security`   |
| Configuration         | `/etc/nsclient`                |
| Certificates          | `/etc/nsclient/security` (server TLS certificate, your own certificates and CA) |
| Fleet identity        | `/var/lib/nsclient/security/agent-state.json` |
| Fleet-managed config  | `/var/lib/nsclient/fleet`      |
| State / cache         | `/var/lib/nsclient`            |
| Logs                  | `/var/log/nsclient`            |
| systemd unit          | `/lib/systemd/system/nsclient.service` |

The split matters: `/usr/lib/nsclient` belongs to the package and is not written
at runtime, while everything the service rewrites lives under `/var`. The
service runs as the unprivileged `nsclient` user, so it cannot write into the
package directory - and `/usr` has to stay mountable read-only. See
[File layout](../concepts/file-layout.md) for the whole picture.

These are derived from the build's install prefix; a package built for a
different prefix (e.g. `/opt/nsclient`) places everything under that prefix and
the daemon resolves its paths accordingly. To point an already-built daemon at
a `boot.ini` in a non-standard location, start it with
`--path-override boot-conf=/path/to/boot.ini`. See
[Choosing an install prefix](https://github.com/mickem/nscp/blob/main/build.md#choosing-an-install-prefix-linux)
in the build guide for building against a custom prefix.

### Saving configuration from the web UI

`/etc/nsclient/nsclient.ini` is installed `root:nsclient 0640`: the service
account reads it and cannot write it. The file holds the agent's credentials
and decides what the agent runs, so by default the only way to change it is to
be root on the host. That is also true of changes made in the web UI or over
the REST API - the agent takes them, and has nowhere to save them.

The agent knows this without trying. `GET /api/v2/settings/status` reports
`"writable": false` with the file and the reason, and the web UI says so before
you change anything. There are two ways to go from there.

**Stage the change, and install it as root.** *Save* in the web UI (the button
reads *Stage for an administrator*) writes the whole configuration, with the
changes in it, to `/var/lib/nsclient/nsclient.ini.pending` - a file only the
service account can read - and tells you so. On the host:

```bash
sudo nscp settings --apply-pending --dry-run   # which keys it changes (names only)
```

```bash
sudo nscp settings --apply-pending
```

```bash
sudo systemctl restart nsclient
```

`--apply-pending` replaces `nsclient.ini` in one step and keeps its owner and
mode. It refuses when `nsclient.ini` was edited after the configuration was
staged, because the staged file is a whole configuration and would undo that
edit; stage again, or add `--force`. Until it has been applied the changes exist
only in the running agent's memory and in the staged file: a restart before
then drops them from the agent, and the staged file stays.

A few things worth knowing about the staged file:

* It is built on `nsclient.ini` as it is on disk when you save, so an edit
  made by hand while the agent was running is kept. Its first line records
  which `nsclient.ini` that was, and `--apply-pending` refuses when the file
  is no longer that one - whatever its modification time says.
* Each save stages the whole configuration anew and replaces what was staged
  before. That includes a configuration staged before the agent was
  restarted and never installed: apply it before saving again, or its
  changes are gone. The web UI says when a staged configuration is waiting.
* *Load* in the web UI, which throws the unsaved changes away, removes what
  was staged from them too.
* A save with nothing to write to `nsclient.ini` stages nothing.
* A key that an included file defines (`fleet.ini`, a file under
  `[/includes]`) is saved in that file when the agent may write it, and the
  answer says so when it may not; it is never in the staged file.
* `sudo nscp settings --discard-pending` removes a staged configuration you
  do not want. A save by the agent that succeeds removes what that agent
  staged; a root `nscp` command that saves leaves the staged file, and
  `--apply-pending` then refuses it as built on an older file.
* Where `nsclient.ini` is a link, `--apply-pending` installs the
  configuration in the file the link points to and leaves the link.
* The same happens for anything that saves through the running agent - a
  module, or a script calling `settings.save()` - not only the web UI.

**Or let the agent save.** If the web UI is how this host is meant to be
managed:

```bash
sudo nscp settings --service-writable on
```

This makes `nsclient.ini` `root:nsclient 0660` and records the choice in
`/etc/nsclient/.service-writable`, which is what makes a package upgrade keep
it. `--service-writable off` undoes both.

<!-- @formatter:off -->
!!! warning
    A writable `nsclient.ini` means that whoever may change settings through
    the agent - a web user with the `settings.put` grant, or anything that
    comes to run as the `nsclient` account - can enable modules and define
    external scripts that the agent runs from then on. That is how the Windows
    install has always worked; on Linux and macOS it is a choice, and the
    packages leave it off.
<!-- @formatter:on -->

The same applies to the macOS package, with `_nsclient` as the account and
`/usr/local/etc/nsclient` as the folder.

### Installing the web UI bundle

Once the package is installed, fetch the matching UI bundle:

```bash
sudo nscp web install-ui
```

This downloads `NSCP-Web-<version>.zip` and its `.sha256` companion from the
project's GitHub release that matches your installed daemon version, verifies
the checksum, and unpacks the bundle into the configured `web-path` (usually
`/usr/lib/nsclient/web`). `sudo` is required because that directory is
root-owned.

Companion commands:

```bash
sudo nscp web install-ui --force       # overwrite an existing install
sudo nscp web ui-status                # show installed version, size, source URL
sudo nscp web uninstall-ui             # remove only the files this command installed
```

After `install-ui` succeeds you can reload the daemon and the UI replaces the
placeholder. If `WEBServer` is already running, an immediate browser refresh
picks up the new files — no restart needed.

### Offline / air-gapped UI install

For hosts without outbound internet access, download `NSCP-Web-<version>.zip`
(and optionally `NSCP-Web-<version>.sha256`) on a machine that has access,
copy them to the target, and point the installer at the local file:

```bash
sudo nscp web install-ui --from /tmp/NSCP-Web-<version>.zip
```

When a sibling `.zip.sha256` (or `<basename>.sha256`) is present next to the
zip, the installer verifies it. Without one, it skips verification and prints
a warning — you opted into trusting a local path.

## Installing on macOS (.pkg)

<!-- @formatter:off -->
!!! warning "macOS support is experimental"
    It ships a smaller set of check modules than the Windows and Linux builds -
    read [What is not in the macOS build
    yet](#what-is-not-in-the-macos-build-yet) before deploying it - and the
    packaging may still change between releases. The same sense of
    "experimental" a young check command carries: it works, but what it looks
    like is not settled yet.
<!-- @formatter:on -->

macOS builds are **Apple silicon (arm64) only** and are distributed as a
standard installer package, `NSCP-<version>-macos-arm64.pkg`, on the
[releases page](https://github.com/mickem/nscp/releases). The package is
self-contained: everything it links against is inside it, so the target Mac
does not need Homebrew or any other prerequisite.

```bash
sudo installer -pkg NSCP-<version>-macos-arm64.pkg -target /
```

Install from the command line, not the Finder. The release builds are **not
signed or notarized** yet, so Gatekeeper refuses a double-click with "cannot be
opened because Apple cannot check it for malicious software". `installer` does
not go through that check, which is also why it is what CI installs with.

To go through the Finder anyway, clear the quarantine flag your browser set on
the download, then open it:

```bash
xattr -d com.apple.quarantine NSCP-<version>-macos-arm64.pkg
```

Or attempt the install once and approve it under **System Settings → Privacy &
Security**, where a blocked package gets an *Open Anyway* button. The older
right-click → *Open* route has been narrowed on recent macOS and may not offer
the bypass at all.

<!-- @formatter:off -->
!!! note
    An Intel Mac will be refused by the installer rather than silently
    installing something that cannot run. Rosetta 2 does not help: the package
    contains arm64 code only.
<!-- @formatter:on -->

A plain `NSCP-<version>-macos-arm64.tar.gz` of the same install tree is published
alongside it, for anyone who would rather unpack than install. It is rolled from
the very tree the `.pkg` installs, so it carries the same bundled libraries and
needs no Homebrew either:

```bash
sudo tar -xzf NSCP-<version>-macos-arm64.tar.gz -C /
```

What it does *not* do is any of the work the installer scripts do: no
`_nsclient` account is created, nothing is chowned, and the launchd job is laid
down but never loaded. You would be doing that by hand. Use the `.pkg` unless
you have a specific reason not to.

### What the installer does {#what-the-installer-does-macos}

1. Stops and unloads any running agent, so the payload does not overwrite a
   binary that is currently mapped.
2. Creates a hidden system account and group, `_nsclient`, with a UID in
   Apple's 200-400 range for third-party daemons. The agent runs as that
   account, not as root.
3. Lays down the program files under `/usr/local` and the launchd job
   description in `/Library/LaunchDaemons`.
4. Hands the writable directories (state, logs) to `_nsclient`, and locks
   `nsclient.ini` down to `root:_nsclient` mode `0640` - it holds the web admin
   password and the NRPE/NSCA credentials in plaintext.
5. Loads and starts the launchd job, which also makes it start at boot.

As on Linux, the web UI is a separate download; the installer prints a reminder.

```bash
sudo /usr/local/sbin/nscp web install-ui
```

### Managing the service {#managing-the-service-macos}

macOS has no `systemctl`. The equivalent commands are:

| What                | Command                                                            |
|---------------------|--------------------------------------------------------------------|
| Status              | `sudo launchctl print system/com.nsclient.nscp`                     |
| Restart             | `sudo launchctl kickstart -k system/com.nsclient.nscp`              |
| Stop (until reboot) | `sudo launchctl kill SIGTERM system/com.nsclient.nscp`              |
| Stop and disable    | `sudo launchctl bootout system/com.nsclient.nscp`                   |
| Start again         | `sudo launchctl bootstrap system /Library/LaunchDaemons/com.nsclient.nscp.plist` |

`launchctl print` reports `state = running` when the agent is up. If the job is
loaded but keeps restarting, the agent is failing at startup: look at
`/usr/local/var/log/nsclient/nsclient.log` first, and at
`/usr/local/var/log/nsclient/launchd.err.log` for anything that happened before
the logger existed (a module that failed to load, a configuration file it could
not read).

### File locations (macOS) {#file-locations-macos}

The prefix is `/usr/local`, because macOS mounts the system volume read-only and
reserves `/usr` for the OS. The layout underneath mirrors the Linux packages:

| What                 | Location                                                |
|----------------------|---------------------------------------------------------|
| Daemon               | `/usr/local/sbin/nscp`                                  |
| Uninstaller          | `/usr/local/sbin/uninstall-nsclient`                    |
| Check modules        | `/usr/local/lib/nsclient/modules`                       |
| Private libraries    | `/usr/local/lib/nsclient`                               |
| Scripts / web        | `/usr/local/lib/nsclient/{scripts,web}`                 |
| Shipped DH parameters | `/usr/local/lib/nsclient/security`                     |
| Configuration        | `/usr/local/etc/nsclient`                               |
| Certificates         | `/usr/local/etc/nsclient/security`                      |
| State / cache        | `/usr/local/var/lib/nsclient`                           |
| Logs                 | `/usr/local/var/log/nsclient`                           |
| launchd job          | `/Library/LaunchDaemons/com.nsclient.nscp.plist`        |

### Uninstalling {#uninstalling-macos}

An installer package has no uninstall verb, so one ships in the payload:

```bash
sudo /usr/local/sbin/uninstall-nsclient            # keep configuration and logs
sudo /usr/local/sbin/uninstall-nsclient --purge    # remove them, and the account
```

### What is not in the macOS build yet

This section lists only what is missing or reduced. A module or check that is
not named here is built and works as it does on Linux; when a gap is closed,
its entry is removed.

**Modules that are not in the package:**

* `PythonScript` and `CheckMySQL` are not built, because the macOS package
  build does not install Boost.Python or the MariaDB connector. They build from
  source if you provide those.
* The bundled `check_nsclient` plugin is not shipped, because
  [mickem/check_nsclient](https://github.com/mickem/check_nsclient) publishes
  Linux and Windows binaries only.

**Checks that have no macOS reader, or a reduced one:**

| Check                                                       | On macOS                                                                                                                                                              |
|-------------------------------------------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `check_temperature`, `check_sensors`, `check_cpu_frequency` | Always UNKNOWN. The sensors and per-core clocks are reachable only through private, version-specific interfaces.                                                      |
| `check_pending_reboot`, `check_hardware`                    | Always UNKNOWN: there is no macOS reader for them yet.                                                                                                                |
| `check_kernel_stats`                                        | Only the `threads` row. `type=ctxt` and `type=processes` are UNKNOWN: Darwin keeps no unprivileged count of context switches or forks.                                |

**Values that are missing from a check that otherwise works.** A value with no
Darwin counterpart is reported as absent - the keyword renders `unknown`,
never satisfies a threshold and emits no performance data - rather than as a
zero that was never measured:

| Check                   | Missing on macOS                                                                                                                                                                                                                             |
|-------------------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `check_process`         | For processes owned by another user, `virtual`, `working_set`, `rss`, `page_faults`, `user`, `kernel` and `time` are `unknown` and `command_line` is empty: macOS gives that information only to the owner and root. `peak_virtual` and `peak_working_set` are always `unknown`. |
| `check_service`         | `rss`, `vms`, `cpu` and `tasks` read 0 for a launchd job the agent may not inspect; `has_metrics` says which.                                                                                                                                |
| `check_cpu_utilization` | `iowait`, `irq`, `softirq`, `steal` and `guest` are 0: Darwin does not account for them.                                                                                                                                                     |
| `check_kernel_memory`   | No slab allocator, so the `slab*` keywords are `unknown`.                                                                                                                                                                                    |
| `check_load`            | `procs_running` is `unknown`.                                                                                                                                                                                                                |
| `check_disk_io`         | `queue_length` is always 0, and there is no busy-time counter: `percent_disk_time` is the time spent on requests, which is why the default thresholds are on latency.                                                                        |

The process counters are the one gap an operator can close. The launchd job
runs the agent as `_nsclient` through the `UserName` and `GroupName` keys in
`/Library/LaunchDaemons/com.nsclient.nscp.plist`; without them it runs as root
and `check_process` sees every process. That also runs every check, external
script and listener as root, and a package upgrade reinstalls the plist, so it
is a deliberate choice rather than a default.

### What works differently on macOS {#what-works-differently-on-macos}

These checks are complete, but read something else than they do on Linux:

| Check                      | On macOS                                                                                                                                                                                                      |
|----------------------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `check_service`            | Checks launchd jobs in the system domain by label (`service=com.apple.logd`). An idle job launchd starts on demand has `start_type` `on-demand` and state `static`; a job counts as failed when it crashed, or when it is meant to be running and exited non-zero. |
| `check_installed_software` | Lists installer receipts (`manager` `pkgutil`), the applications in `/Applications` (`bundle`) and Homebrew formulae and casks (`homebrew`).                                                                    |
| `check_os_updates`         | Reads the list macOS cached at its last background check (`manager` `softwareupdate`); `live=true` asks Apple's server instead, which takes 10 to 60 seconds. `last_checked` is when the cached list was refreshed. |
| `check_kernel_memory`      | `wired` and `compressed` report the Darwin memory states.                                                                                                                                                     |
| `check_load`               | `procs_total` is the thread count.                                                                                                                                                                            |
| `check_memory`             | `cached` counts file-backed and purgeable pages as free. Swap is created on demand, so its total can be 0.                                                                                                    |
| `check_disk_io`, `check_disk_health` | Rows are whole disks (`disk0`), as `iostat` shows them; `check_disk_health` puts a disk's I/O on the volumes that live on it.                                                                       |
| `check_logfile`, `check_csv` | Read log *files*. Most of what macOS itself logs goes to the unified log instead, which only the `log` command reads; and a log the `_nsclient` account cannot read is reported as such.                    |

`CheckSystem` takes its data from sysctl, the Mach host statistics, libproc,
IOKit and `launchctl` instead of procfs.

## Verifying the download

A Windows release comes with enough evidence for you to check where it came
from, and where the third-party code inside it came from, without taking our
word for it. The checks below answer three questions:

1. Was this file built by this project's release workflow, and from which commit?
2. Which third-party components does it contain, and exactly which upstream files were they built from?
3. Do those upstream files match what the upstream projects themselves publish?

You need the [GitHub CLI](https://cli.github.com) (`gh`) for the first two,
plus `jq`, `git`, and `sha256sum` or PowerShell's `Get-FileHash`. The examples
use the x64 MSI; replace the file name with the one you downloaded. Releases
published before the SBOM was introduced have no `.cdx.json` and no
attestations, so only the Authenticode signature applies to them.

Step 1 works for every release asset, including the Linux and macOS packages.
Steps 2 to 4 are for the Windows builds, the only ones with an SBOM: the Linux
packages link the distribution's own libraries, and the macOS package bundles
libraries from Homebrew, which both verify their packages themselves.

### Step 1: Check that the file came from this project

Every release asset carries a [GitHub artifact attestation](https://docs.github.com/actions/security-for-github-actions/using-artifact-attestations):
a statement, signed through Sigstore by the release workflow's own identity,
that names the file's SHA-256 and the commit it was built from.

```
gh attestation verify NSCP-<version>-x64.msi --repo mickem/nscp \
   --signer-workflow mickem/nscp/.github/workflows/release.yml
```

Verification fails for a file this workflow did not produce, and for one that
was changed after it was produced. To see which commit and which workflow run
built it:

```
gh attestation verify NSCP-<version>-x64.msi --repo mickem/nscp --format json \
   --jq '.[].verificationResult.statement.predicate
         | .buildDefinition.resolvedDependencies[0].digest.gitCommit, .runDetails.metadata.invocationId'
```

The MSI and every executable, DLL and Python extension it installs are also
Authenticode-signed, which Windows shows under *Properties > Digital
Signatures*, or `Get-AuthenticodeSignature` in PowerShell. A third-party file
that already carries its publisher's signature, such as the Python runtime,
keeps that signature. Releases up to 0.23.0 signed only the MSI and the
executables.

### Step 2: Get the SBOM for that file

Each Windows release publishes a software bill of materials (SBOM) in
[CycloneDX](https://cyclonedx.org) 1.6 JSON: `NSCP-<version>-<platform>.cdx.json`
on the release page, and the same file as `sbom.cdx.json` inside the zip. The
MSI does not install it.

The SBOM is itself attested against the zip and the MSI of its platform, so
the simplest way to get one you can trust is to take it out of the signed
attestation for the file you have:

```
gh attestation verify NSCP-<version>-x64.msi --repo mickem/nscp \
   --predicate-type https://cyclonedx.org/bom --format json \
   --jq '.[0].verificationResult.statement.predicate' > sbom.cdx.json
```

This fails unless the SBOM was published for exactly this file. The same
command with `NSCP-<version>-x64.zip` gives the same SBOM.

### Step 3: List the third-party components

For every component the build compiled in or bundled, the SBOM records the
version, the upstream URL the build fetched, and either the SHA-256 of the
downloaded file or the git commit of a cloned tag. The build checked each of
these values against the ones recorded in the repository before it used the
file, and the SBOM is written from those recorded values, not from what the
download returned.

```
jq -r '.components[] | select(.purl | startswith("pkg:npm/") | not)
       | [.name, .version, (.hashes[0].content // ([.properties[] | select(.name == "nscp:git-commit").value][0]) // "-"),
          .externalReferences[0].url] | join("  ")' sbom.cdx.json
```

Each component also has an `nscp:verification` property:

| Value           | Meaning                                                                                              |
|-----------------|------------------------------------------------------------------------------------------------------|
| `sha256`        | A downloaded file, checked against the recorded SHA-256.                                            |
| `git-commit`    | A git tag, cloned and checked to resolve to the recorded commit (tags can be moved, commits cannot). |
| `nuget-restore` | A NuGet package, listed with the SHA-512 NuGet recorded when it restored the package.               |
| `npm-integrity` | A web UI package, listed with the SHA-512 pinned in `package-lock.json`.                            |
| `none`          | Not digest-checked by the build. Currently only the embedded Python runtime.                        |

GoogleTest is listed with `"scope": "excluded"`: only the unit tests link it,
so it is not in anything you install.

check_nsclient publishes an SBOM of its own with each release, and the build
nests it under the check_nsclient component: the Rust crates it is built from,
each with its version and SHA-256. The build checks that SBOM against the
release's `SHA256SUMS` before nesting it. To list them:

```
jq -r '.components[] | select(.name == "check_nsclient") | .components[]
       | "\(.name) \(.version) \(.hashes[0].content)"' sbom.cdx.json
```

### Step 4: Check a component against its upstream project

Download the file the SBOM names and hash it yourself. The value must match
the SBOM and, where the upstream project publishes one, the upstream
checksum:

```
curl -sSfLO https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz
sha256sum openssl-3.5.10.tar.gz
curl -sSfL https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz.sha256
```

| Component                                          | Where upstream publishes the checksum                                                                                   |
|----------------------------------------------------|-------------------------------------------------------------------------------------------------------------------------|
| OpenSSL                                            | A `.sha256` file next to the tarball: the URL with `.sha256` appended.                                                  |
| Boost                                              | The release notes page for the version, e.g. [Boost 1.86.0](https://www.boost.org/users/history/version_1_86_0.html).   |
| Lua                                                | The checksum column of [lua.org/ftp](https://www.lua.org/ftp/).                                                        |
| check_nsclient                                     | `SHA256SUMS` on its [release page](https://github.com/mickem/check_nsclient/releases), itself attested (see below).     |
| SQLite                                             | A SHA3-256, not a SHA-256, on the [download page](https://www.sqlite.org/download.html), for the current release only. |
| Protocol Buffers, Crypto++, miniz                  | Nowhere. The SBOM digest then only shows that the file has not changed since the project recorded it.                   |

check_nsclient attests its releases the same way this project does, so its
binary can be traced to its own release workflow:

```
gh attestation verify check_nsclient-<version>-windows-x64.exe --repo mickem/check_nsclient \
   --signer-workflow mickem/check_nsclient/.github/workflows/release.yml
```

For a component cloned from git, ask the upstream repository which commit the
tag points at. The SBOM's `nscp:git-ref` property names the tag, and the
commit must equal `nscp:git-commit`. For an annotated tag it is the line
ending in `^{}`:

```
git ls-remote https://github.com/mariadb-corporation/mariadb-connector-c.git 'refs/tags/v3.4.9*'
```

For a web UI package, `npm view <name>@<version> dist.integrity` prints the
same SHA-512 in base64.

### Step 5 (optional): Read how the build used them

The commit from step 1 lets you read the exact build that produced the file.
At that commit, `.github/dependency-checksums.txt` holds the values the SBOM
lists, the actions under `.github/actions/` download each dependency and check
it against that file before building it, and `build/python/sbom.py` writes the
SBOM from it:

```
https://github.com/mickem/nscp/blob/<commit>/.github/dependency-checksums.txt
```

### Checking the files you installed

The zip holds `SHA256SUMS`, the SHA-256 of every file in it. In the folder you
unpacked the zip into:

```
sha256sum -c SHA256SUMS
```

or in PowerShell:

```powershell
Get-Content SHA256SUMS | ForEach-Object {
  $hash, $file = $_ -split '  ', 2
  if ((Get-FileHash $file -Algorithm SHA256).Hash -ne $hash) { "MISMATCH: $file" }
}
```

An MSI install carries neither file. The MSI and the zip of a release are
packaged from the same signed build, so take `SHA256SUMS` from the zip of the
same version and platform and compare single files against it:

```powershell
(Get-FileHash "C:\Program Files\NSClient++\libcrypto-3-x64.dll").Hash
```

### What this proves, and what it does not

These checks show that the file was built by this project's release workflow
from a named commit, that the SBOM describes that exact file, and that every
upstream file the SBOM names is the one upstream published. They do not show
that the shipped binaries were compiled from those upstream files: the build
is not reproducible, and signing changes the bytes, so compiling the same
sources yourself gives different hashes. That last link rests on the
GitHub-hosted runner having run the workflow as it is written at that commit,
which step 5 lets you read.

## Automated installation (Windows MSI)

The NSClient++ installer for windows is a standard MSI installer which means it can be installed using pretty much all
deployment techniques available on the windows platform.

### Basic command line

To customize the installation you can use the standard MSI options to add/remove features and set properties.
An example of this is shown below.

```commandline
$ msiexec /i NSCP-VERSION-x64.msi ADDLOCAL=ALL REMOVE=PythonScript INSTALLLOCATION=c:\FooBar
```

### MSI Options

A list of all the MSI options can be found below.

Pass each option by the name in the table, as `NAME=value`. The installer log
also shows properties called `KEY_<NAME>` and `DEFAULT_<NAME>`: those are its
own working copies (the value it is about to write, and the value it found in
the existing configuration) and are not options. A `KEY_` value given on the
command line is overwritten before it is used. `CONF_CAN_CHANGE` is internal
in the same way: the installer works it out, and `ALLOW_CONFIGURATION=0` is the
option that stops it from changing the configuration.

The `CONF_*` options switch a module on with `1` (or `enabled`, `true`, `yes`,
`on`) and off with `0` (or `disabled`, `false`, `no`, `off`). Leaving the value
empty (`CONF_WEB=`) is the same as not giving the option, so it does not switch
anything off.

An option is only written when it differs from what the configuration already
holds, so on an upgrade the log reports the others as `IGNORING property not
changed`.

| Keyword             | Description                                                                                                             |
|---------------------|-------------------------------------------------------------------------------------------------------------------------|
| INSTALLLOCATION     | Folder where NSClient++ is installed.                                                                                   |
| ADD_DEFAULTS        | Add default values to the configuration file.                                                                           |
| ALLOWED_HOSTS       | Set allowed hosts value                                                                                                 |
| ALLOW_CONFIGURATION | If set to 1 allows configuration changes. If set to 0 disable all configuration support in the installer                |
| CONFIGURATION_TYPE  | Configuration context to use                                                                                            |
| CONF_CHECKS         | Enable default check plugins                                                                                            |
| CONF_NRPE           | Enable NRPE server                                                                                                      |
| CONF_NSCA           | Enable NSCA Collection /OU probably need scheduler as well)                                                             |
| CONF_NSCLIENT       | Enable NSClient Server (check_nt)                                                                                       |
| CONF_SCHEDULER      | Enable Scheduler (required by NSCA)                                                                                     |
| CONF_WEB            | Enabled WEB Server                                                                                                      |
| NRPEMODE            | NRPE Mode (LEGACY, SECURE for using ceretificates)                                                                      |
| NSCLIENT_PWD        | Password to use for check_nt (and web server). Stored hashed when given here or typed into the dialog; a value already on disk, or one the installer generated itself, is left in clear text |
| CONF_INCLUDES       | Additional files to include in the config syntax: <alias>;<file> For instance CONF_INCLUDES=op5;op5.ini;local;local.ini |
| NSCA_SERVER         | Address of the machine running the nsca daemon to submit passive results to. Setting it enables `NSCAClient`             |
| NSCA_PORT           | Port that daemon listens on (5667 unless it was changed)                                                                |
| NSCA_PASSWORD       | The NSCA shared key, matching `password` in the daemon's `nsca.cfg`. Stored in clear text - NSCA encrypts with it, so a hash is not a key - and never written to the MSI log |
| NSCA_ENCRYPTION     | Cipher, matching the daemon's `decryption_method` (e.g. `aes256`)                                                        |
| NSCA_HOSTNAME       | Host name to submit results as, as Nagios/Icinga knows this host (`auto` uses the computer name)                         |
| OP5_SERVER          | OP5 Server if you want to automatically submit passive checks via Op5 northbound API.                                   |
| OP5_USER            | The username to login with on the OP5_SERVER                                                                            |
| OP5_PASSWORD        | The password to login with on the OP5_SERVER                                                                            |
| OP5_HOSTGROUPS      | Additional hostgroups to add to the host.                                                                               |
| OP5_CONTACTGROUP    | Additional contactgroups to add to the host.                                                                            |
| NO_SERVICE          | Set to 1 to disable installing the service (then you can manually create and activate the service when needed)          |
| SKIP_VCRUNTIME_CHECK | Set to 1 to let the `VCRuntime` feature be deselected on a machine without a suitable Microsoft Visual C++ Redistributable. See [Visual C++ runtime](#visual-c-runtime) |
| TLS_VERSION         | The TLS version to use (1.0, 1.1, 1.2, *1.3*)                                                                           |
| TLS_VERIFY_MODE     | The TLS verify mode to use (none, *peer*, fail_if_no_peer_cert)                                                         |
| TLS_CA              | The CA file to use for TLS connections (defaults to the Windows ROOT store)                                             |
| CERTIFICATE         | PEM file to install as the agent's TLS server certificate - see [Installing your own TLS certificates](#installing-your-own-tls-certificates) |
| CERTIFICATE_KEY     | PEM file with the private key for CERTIFICATE, when the key is not embedded in the certificate file                     |
| CERTIFICATE_CA      | PEM file (bundle) to install as the CA the servers use to verify client certificates                                    |
| CONF_SET            | Set a configuration value in the form of section1;key1;value1;section2;key2;value2...                                   |
| IMPORT_CONFIG       | URL or file path to a configuration file to copy during install and use as the configuration for NSClient++             |
| FLEET_SERVER        | Fleet server url (`https://fleet.example.com`) to enroll this host with during install                                  |
| FLEET_TOKEN         | The one-time bootstrap token from the install command generated by the fleet server (required with FLEET_SERVER)        |
| FLEET_HOSTNAME      | Host name to report to the fleet server (defaults to this machine's host name)                                          |
| FLEET_CA            | CA bundle used to verify the fleet server certificate (defaults to the Windows ROOT store)                              |
| FLEET_VERIFY_MODE   | TLS verify mode for the enrollment call (*certificate*, none). `none` requires FLEET_INSECURE=1                         |
| FLEET_INSECURE      | Set to 1 to allow an unauthenticated enrollment: a plain `http://` FLEET_SERVER, or FLEET_VERIFY_MODE=none              |
| FLEET_BUNDLE_KEY    | Bundle encryption key(s) for sealed bundles, as shown once by the fleet server; several separated by commas             |
| FLEET_REQUIRE_ENCRYPTED_BUNDLES | Set to 1 to refuse every bundle that is not sealed with one of the bundle keys                              |
| LAYOUT              | On-disk layout: `modern` keeps the writable state in `%ProgramData%\NSClient++` restricted to SYSTEM and administrators, `legacy` (default) keeps it in the install folder. Omit it to keep whatever the host already uses. **Experimental** - see below |
| USER_WRITABLE_CONFIG | Set to 1 to give the local `Users` group write access to `nsclient.ini`. **This makes every local user an administrator of the host** - see below. Ignored on a host already on the modern layout (its `boot.ini` says `modern`) and with `ALLOW_CONFIGURATION=0`; do not combine it with a fresh or first-time `LAYOUT=modern` install, where the writable file is still installed and then moved into `%ProgramData%` |

<!-- @formatter:off -->
!!! danger "USER_WRITABLE_CONFIG is a local privilege escalation"
    `nsclient.ini` decides what the agent runs, and the agent runs as `LocalSystem`. A user who can write it can add an
    external script, or point the script path at a folder they own, and have it executed as `SYSTEM` on the next reload
    or restart. Installing with `USER_WRITABLE_CONFIG=1` therefore hands local administrator rights to every account in
    the `Users` group. Do not set it on a machine where any of those accounts is not already trusted as an administrator;
    to let a specific person edit the configuration, grant that one account write access to the file instead.
<!-- @formatter:on -->

### Passive results over NSCA (NSCA_*)

`NSCA_SERVER` and friends configure the *submission* side: this agent sending
passive results to an nsca daemon. Setting `NSCA_SERVER` enables `NSCAClient`
and writes `[/settings/NSCA/client/targets/default]`.

```batch
msiexec /qn /i NSCP-<version>-x64.msi ADDLOCAL=ALL ^
  NSCA_SERVER=nagios.example.com NSCA_PORT=5667 ^
  NSCA_PASSWORD=<the key from the daemon's nsca.cfg> NSCA_ENCRYPTION=aes256 ^
  NSCA_HOSTNAME=<the host name Nagios knows this machine by>
```

The key must match `password` in the daemon's `nsca.cfg` and the cipher its
`decryption_method`, or the daemon silently discards every submission. It is
stored in clear text on purpose: NSCA encrypts the payload with it rather than
verifying it, so a hash there would be a key nobody has. It is deliberately not
the shared `NSCLIENT_PWD`, which the inbound protocols verify callers against
and which is stored hashed.

These properties do not configure the other direction, where this agent
*accepts* NSCA submissions (`NSCAServer`). That listener has its own key, shared
with the hosts submitting here rather than with the daemon above, and it reads
neither this target nor `[/settings/default]` - with encryption on and no key of
its own it refuses to start. Set it after installing:

```batch
nscp nsca install --server --password <the key every submitting host uses>
```

### On-disk layout (LAYOUT)

By default everything lives in the install folder, `C:\Program Files\NSClient++\`,
which any logged-in user can read - including `nsclient.ini` with the web and
NRPE passwords, the server's TLS private key and the fleet identity.
`LAYOUT=modern` moves that writable half to `C:\ProgramData\NSClient++\` and
restricts it to `SYSTEM` and `Administrators`; the program itself stays where it
was installed.

```batch
msiexec /qn /i NSCP-<version>-x64.msi LAYOUT=modern
```

The same command on an upgrade moves the existing installation's configuration,
certificates and fleet identity for you.

Leaving the property out keeps the layout the host already has. An upgrade
therefore never moves an installation that did not ask to move, and never moves
a modern one back to legacy just because the property was not repeated.

An uninstall keeps `nsclient.ini` in `C:\ProgramData\NSClient++\`, as it does
in the install folder on the legacy layout, and removes the certificates and
the fleet identity. Installing again with `LAYOUT=modern` picks that
configuration up, provided the folder and everything in it is still restricted
to `SYSTEM` and `Administrators` - only an administrator can then have changed
it. Delete the folder first for a clean configuration.

The install stops instead, and names the folder in the log, when it already
holds files and either some of them are owned by or open to another account
(any local user could have put them there), or the install folder has a
configuration of its own (a legacy host being switched: the installer will not
choose between the two). Move the one you do not want aside and install again.

`LAYOUT=legacy` against a host that is already on the modern layout is logged
and ignored. The installer only ever moves files *into* the protected folder, so
honouring it would record a layout whose files had not moved. To go back, use
the agent itself, which migrates in both directions and can show you the plan
first:

```batch
nscp settings --migrate-layout legacy --dry-run
```

<!-- @formatter:off -->
!!! warning "Experimental"
    The modern layout is opt-in and marked experimental: upgrades in particular
    have not been tested at scale. Prefer it for **new installs**; for
    **existing installs test the upgrade in your own environment first** -
    configuration management, backups and scripts that reference the old paths
    are what will notice.

    An already-installed host can also be switched later, without reinstalling:
    `nscp settings --migrate-layout modern --dry-run` shows exactly what would
    move.

    See [Securing NSClient++](securing.md#file-layout-windows) for what it fixes
    and [File layout](../concepts/file-layout.md) for what lives where.
<!-- @formatter:on -->

### Features

NSClient++ consists of the following features most which can be disabled when doing silent installations.

| Feature Name      | Title                  | Description                                                                               |
|-------------------|------------------------|-------------------------------------------------------------------------------------------|
| CheckPlugins      | Check Plugins          | Various plugins to check your system. (Includes all check plugins)                        |
| ExtraClientPlugin | Various client plugins | Plugins to connect to various systems such as syslog, graphite and smtp                   |
| FirewallConfig    | Firewall Exception     | A firewall exception to allow NSClient++ to open ports                                    |
| LuaScript         | Lua Scripting          | Allows running INTERNAL scripts written in Lua                                            |
| NRPEPlugins       | NRPE Support           | NRPE Server Plugin. Support for the more versatile NRPE protocol (check_nrpe)             |
| MySQLPlugin       | MySQL Support          | Plugin to check MySQL, MariaDB and Percona servers (includes the MariaDB Connector/C client library) |
| NSCAPlugin        | NSCA plugin            | Plugin to submit passive results to an NSCA server                                        |
| CheckMK           | Check MK support       | Experimental support for check_mk server and clients                                      |
| ElasticPlugin     | Elastic Search support | Support for submitting metrics to elastic                                                 |
| NSCPlugins        | check_nt support       | NSClient Server Plugin. Support for the old NSClient protocol (check_nt)                  |
| NCPAPlugins       | NCPA support           | NCPA Server Plugin. Serves the Nagios NCPA API (check_ncpa.py and the XI NCPA wizard)     |
| IcingaAgentPlugin | Icinga 2 agent         | Native Icinga 2 agent: runs the checks an Icinga 2 master schedules on it (experimental)  |
| PythonScript      | Python Scripting       | Allows running INTERNAL scripts written in Python                                         |
| SampleScripts     | Scripts                | Scripts for checking and testing various aspects of your computer and NSClient++          |
| Shortcuts         | Shortcuts              | Main Service shortcuts                                                                    |
| WEBPlugins        | WEB Server             | NSClient WEB Server. Use this to administrate or check NSClient via a browser or REST API |
| VCRuntime         | Visual C++ runtime     | The Microsoft Visual C++ runtime the agent needs. Deselect it only where the Microsoft redistributable is installed, see [Visual C++ runtime](#visual-c-runtime) |
| OP5Monitoring     | OP5 Monitoring         | Scripts/config for the op5 monitoring system.                                             |

The NSCA-NG client (`NSCANgClient`) is not an installer feature. A few
antivirus engines report its DLL as malware with generic, unconfirmed
detections, so it ships in the Windows zip only and is copied into the
`modules` folder by hand. See
[NSCANgClient](../reference/client/NSCANgClient.md) for the steps.

### Silent install

Now we can put all this together using the normal silent installer which is again part of the standard windows install
toolkit.
So if you already have a framework for managing installs use that instead of this command line.
The gist of it is: `msiexec /quiet /i <MSI FILE> PROPERTY=PropertyValue ...`

For instance Installing NSClient++ into c:\foobar using registry as configuration and not installing the
Python script binaries.

```
msiexec /qn /l* log.txt /i NSCP-0.4.3.50-x64.msi INSTALLLOCATION=c:\FooBar CONFIGURATION_TYPE=registry://HKEY_LOCAL_MACHINE/software/NSClient++ ADDLOCAL=ALL REMOVE=PythonScript
```

### Visual C++ runtime {#visual-c-runtime}

NSClient++ is built with Microsoft Visual C++ and needs its runtime
(`vcruntime140.dll`, `msvcp140.dll` and their siblings) on the machine. What
each package needs, and what it installs, differs:

| Package        | Runtime the agent needs               | Runtime the MSI installs                                              |
|----------------|---------------------------------------|-----------------------------------------------------------------------|
| x64 and Win32  | 14.16 or newer (built with `v141`)    | **14.44.35211.0**, as a merge module                                  |
| ARM64          | 14.44 or newer (built with `v143`)    | None: install the [ARM64 redistributable](https://aka.ms/vs/17/release/vc_redist.arm64.exe) first |
| Legacy (XP)    | None: the runtime is linked in        | None                                                                  |

The version is not chosen by the project: the merge module is the one Visual
Studio 2022 provides on the build machine, so it has moved whenever Visual
Studio was updated there, and it is much newer than the agent needs:

| Releases         | x64 MSI     | Win32 MSI   |
|------------------|-------------|-------------|
| 0.9.8 and later  | 14.44.35211 | 14.44.35211 |
| 0.9.7            | 14.44.35208 | 14.44.35208 |
| 0.6.12 – 0.9.6   | 14.42.34438 | 14.42.34438 |
| 0.6.1.0 – 0.6.11 | 14.42.34433 | 14.42.34433 |
| 0.6.0.1          | 14.38.33130 | 14.38.33130 |
| 0.6.0.0          | 14.36.32532 | 14.38.33130 |

"And later" is up to 0.27.0, the newest release when this was written. To
read the version from any other MSI, extract the package and look at the file
version:

```
msiexec /a NSCP-<version>-x64.msi /qn TARGETDIR=C:\tmp\nscp
Get-ChildItem C:\tmp\nscp -Recurse -Filter vcruntime140.dll | ForEach-Object { $_.VersionInfo.FileVersion }
```

On Linux, `msiinfo export NSCP-<version>-x64.msi File` from `msitools` lists
the same version next to each runtime DLL.

#### Why the installer can touch other applications

Since Visual Studio 2015 there is a single Visual C++ runtime, version 14.x,
shared by every program on the machine: one copy per architecture in
`System32` (and `SysWOW64` for 32-bit programs). A newer runtime runs programs
built for an older one, so the newest version installed wins.

The MSI therefore only replaces the runtime when the machine has an **older**
one than the MSI carries. A machine that already has that version or newer is
left alone, and nothing else on it is affected.

When the runtime does have to be replaced, other running programs have the old
files loaded. Windows Installer's Restart Manager then closes those programs
to replace the files. In an interactive install it asks first; in a silent
install (`/qn`, `/quiet`) there is nobody to ask. On a server where a critical
process uses the Visual C++ runtime, plan for that in one of these ways:

* **Leave the runtime out of the NSClient++ install.** Install the
  [Visual C++ Redistributable](https://aka.ms/vs/17/release/vc_redist.x64.exe)
  yourself (`vc_redist.x86.exe` for the Win32 package), in a maintenance
  window of your own, and then deselect the `VCRuntime` feature. Any version
  from 14.16 up will do on a machine that has no newer runtime yet:

    ```
    msiexec /qn /i NSCP-<version>-x64.msi ADDLOCAL=ALL REMOVE=VCRuntime
    ```

    The installer then never writes to the shared runtime, on this install or
    on a later upgrade that deselects the feature again. The choice is not
    remembered: an upgrade run without `REMOVE=VCRuntime` installs the bundled
    runtime as before.

    The installer refuses this (exit code 1603) unless the machine has a
    redistributable that is version 14.16 or later **and** at least as new as
    the Visual C++ runtime already on it, and says so in the log:

    ```
    The Visual C++ runtime feature (VCRuntime) is deselected, but this computer has no Microsoft Visual C++ Redistributable that is version 14.16 or later and at least as new as its Visual C++ runtime. Install or update the redistributable first, or leave the feature selected.
    ```

    That is deliberate, and each half has a reason:

    * **A redistributable has to be there.** If NSClient++ is the only thing
      that installed the runtime, which is the case on a machine where an
      earlier NSClient++ brought it, Windows removes the runtime as soon as
      NSClient++ stops claiming it, and the agent can no longer start. The
      redistributable keeps its own claim on the files, so with it installed
      they stay.
    * **14.16 or later.** Every redistributable since Visual Studio 2015
      registers itself the same way, but the agent needs 14.16.
    * **At least as new as the runtime on the machine.** An earlier NSClient++
      may already have raised the shared runtime above the redistributable's
      version, see the table above. The redistributable only keeps the files
      it shipped itself, and a newer runtime consists of more files. Letting
      go of NSClient++'s claim would then delete just the extra ones and leave
      a runtime that no longer loads, for every program on the machine. On
      such a machine, bring the redistributable up to the runtime's version
      first. A redistributable of exactly the version on the machine replaces
      nothing and closes nothing, since the files are already that version; it
      only takes over the claim. A newer one is an ordinary runtime update,
      to be done in a maintenance window.

    The log lines starting `Visual C++ runtime in the system folder` and
    `Visual C++ Redistributable for` show what the installer found.

    The check is made when the feature is left out of an install or an
    upgrade, and when it is removed from an installed product. It is not made
    again on a repair (`msiexec /f`) or an unrelated change of a product
    already installed without it. `SKIP_VCRUNTIME_CHECK=1` turns it off, for a
    machine whose runtime is provided some other way.

    The ARM64 and legacy packages accept `REMOVE=VCRuntime` too, so one
    command line works for a whole fleet, but they install no runtime either
    way.
* **Install a runtime at least as new as the bundled one first.** Without
  deselecting anything: once the redistributable on the machine is at least
  the version the MSI carries, the NSClient++ install no longer touches it. A
  runtime installed by the redistributable is also kept up to date by Windows
  Update, which one installed by the MSI is not.
* **Defer the replacement to the next reboot.** Turn the Restart Manager off
  for this install, so no program is closed and the files in use are replaced
  when the machine next restarts:

    ```
    msiexec /qn /i NSCP-<version>-x64.msi MSIRESTARTMANAGERCONTROL=Disable REBOOT=ReallySuppress
    ```

    The agent itself starts straight away, on the runtime that is already
    there. `REBOOT=ReallySuppress` stops the installer from restarting the
    machine on its own; the installation then ends with exit code 3010
    ("restart required") rather than 0, which deployment tools need to accept
    as success.

### Windows Server Core {#windows-server-core}

The MSI installs on Server Core: the Windows Installer service is part of
Core, and the package needs nothing from the desktop shell. Core has no
desktop to click through a wizard on, though, so do not rely on the
interactive installer there. Install silently and pass every choice the
wizard would have asked for as a property.

Run this from an elevated PowerShell prompt. A silent install cannot raise a
UAC prompt, so one started without administrator rights fails instead of
asking.

```powershell
$msiArgs = @(
  '/qn', '/l*v', 'install.log', '/i', 'NSCP-<version>-x64.msi',
  'CONF_CHECKS=1', 'CONF_NRPE=1', 'CONF_WEB=1',
  'ALLOWED_HOSTS=<address of the monitoring server>',
  'NSCLIENT_PWD=<password>',
  'REMOVE=Shortcuts'
)
$p = Start-Process msiexec.exe -ArgumentList $msiArgs -Wait -PassThru
$p.ExitCode
```

`msiexec` returns to the prompt before the install has finished and a silent
install shows nothing, so wait for it as above and read the exit code: 0 is
success, 3010 is success with a restart pending, and 1603 is a failure whose
reason is in `install.log`. Then check that the service is running:

```powershell
Get-Service nscp
```

What differs from an install on a server with a desktop:

* **Configuration goes through properties.** Everything in
  [MSI Options](#msi-options) works; `CONF_SET` sets single keys and
  `IMPORT_CONFIG` brings a prepared `nsclient.ini`. Anything left out can be
  changed afterwards with `nscp settings`, or by editing `nsclient.ini` and
  restarting the service (`net stop nscp`, then `net start nscp`).
* **The web UI is opened from another machine.** Core has no browser. Put the
  machine you browse from in `ALLOWED_HOSTS`, or the agent refuses the
  connection. The `FirewallConfig` feature, which is installed by default,
  adds the Windows Firewall exception.
* **Start menu shortcuts have nowhere to appear.** `REMOVE=Shortcuts` leaves
  them out. Installing them anyway does no harm.
* **The Visual C++ runtime is bundled**, so no redistributable has to be
  installed first. A silent install cannot ask before closing other programs
  that use an older runtime; see [Visual C++ runtime](#visual-c-runtime)
  before installing on a server where that matters.
* **.NET plugins need a runtime you install yourself.** The
  `DotNetPluginSupport` feature needs a .NET runtime (8.0 or later), which
  Server Core does not include. It only matters if you load plugins written
  for .NET.

The Windows zip is the alternative where an MSI cannot be used: unpack it and
register the service with `nscp service --install`. Nothing else is done for
you then, so the configuration, the firewall exception and the Visual C++
runtime are yours to set up.

### Debugging

If you run into any issues or want to report a bug a good first step is to enable logging of the installation process.
This is done by adding `/l* log.txt` to the command line (you can of course change the log file name to whatever you want).

> *BEWARE:* The log file can contain sensitive information such as passwords so be careful when sharing it with others.

## Specifying your monitoring tool

`MONITORING_TOOL` selects the base-line the installer starts from. The options you pass are applied on top of it, so
the base-line only decides what you get for the options you leave out.

| Value     | Base-line                                                                                                                                             |
|-----------|-------------------------------------------------------------------------------------------------------------------------------------------------------|
| `GENERIC` | The default, logged as "Setting base config as Generic": the common checks, the NRPE server (mode `SECURE`) and the web server enabled, `allowed hosts = 127.0.0.1` and a generated password. |
| `OP5`     | The op5 profile, see below.                                                                                                                             |
| `none`    | No base-line: nothing is enabled and nothing is written unless an option asks for it. Any value other than the two above does the same.               |

```
msiexec /i NSCP-<version>.msi MONITORING_TOOL=none CONF_NRPE=1 ALLOWED_HOSTS=10.0.0.1
```

### Silent op5 install

To enable active checks via NRPE from OP5 you can set the `MONITORING_TOOL` option to `OP5`.

```
msiexec /i NSClient++.msi MONITORING_TOOL=OP5
```

### Silent op5 install (Northbound)

To enable passive reports via OP5s Northbound API you can set the `OP5_SERVER`, `OP5_USER` and `OP5_PASSWORD` options.
In this case setting `MONITORING_TOOL` is done automatically when ever `OP5_SERVER` is detected.

```
msiexec /i NSClient++.msi OP5_SERVER=https://op5.com OP5_USER=monitor OP5_PASSWORD=rotinom
```

## Enrolling with a fleet server

<!-- @formatter:off -->
!!! tip "Starting from nothing?"
    [Central management with NSClient Fleet](fleet.md) is the end-to-end walkthrough:
    running the fleet server as a container, getting the agent to trust it, enrolling, and
    what changes on the agent afterwards. This section is the MSI reference.
<!-- @formatter:on -->

If you manage your agents from an NSClient fleet server, the installer can enroll the host while it installs, so the
machine is managed from the moment the service starts. Generate an install command on the fleet server and pass the
server url and the bootstrap token it gives you:

```
msiexec /qn /i NSCP-<version>-x64.msi FLEET_SERVER=https://fleet.example.com FLEET_TOKEN=<bootstrap-token>
```

<!-- @formatter:off -->
!!! warning "Enrolling makes the server an administrator of this host"
    The configuration a fleet server sends is an ordinary include of the settings store, so
    it can enable script execution, define the scripts and rewrite the fleet settings
    themselves: a fleet server can run code as `SYSTEM` on every host enrolled with it. That
    is the same trust any configuration-management system has, and it is why the enrollment
    link has to be a verified one. See
    [What the fleet server can do to a host](fleet.md#what-the-fleet-server-can-do-to-a-host).
<!-- @formatter:on -->

### Fleet MSI properties

`FLEET_SERVER` is what turns enrollment on; everything else refines it.

| Property            | Required                                  | Default                    | What it does                                                                                                            |
|---------------------|-------------------------------------------|----------------------------|-------------------------------------------------------------------------------------------------------------------------|
| `FLEET_SERVER`      | yes                                       | -                          | Url of the fleet server, scheme included (`https://fleet.example.com`). Without it no enrollment is attempted.           |
| `FLEET_TOKEN`       | yes                                       | -                          | The one-time bootstrap token from the install command the fleet server generated. One-time, and valid for an hour.       |
| `FLEET_CA`          | when the server certificate is not publicly trusted | the Windows ROOT store | Path to the issuing CA in PEM form, **on the machine being installed**.                                                  |
| `FLEET_HOSTNAME`    | no                                        | this machine's host name   | The name this host reports to the fleet server.                                                                         |
| `FLEET_VERIFY_MODE` | no                                        | `certificate`              | `none` stops the fleet server being verified at all, and is only accepted together with `FLEET_INSECURE=1`.              |
| `FLEET_INSECURE`    | no                                        | unset                      | `1` opts into an unauthenticated enrollment: a plain `http://` url, `FLEET_VERIFY_MODE=none`, or both.                   |
| `FLEET_BUNDLE_KEY`  | for [encrypted bundles](fleet.md#encrypted-bundles) | unset            | The bundle encryption key (44 base64 characters) the fleet server showed once when it was created; several, comma separated, while rotating. Stored in the enrollment manifest, never sent to the server. On an already enrolled host it may be given on its own, without `FLEET_SERVER`, to replace the stored keys. |
| `FLEET_REQUIRE_ENCRYPTED_BUNDLES` | no                          | unset                      | `1` refuses every bundle that is not sealed with one of the bundle keys, plain ones included. Stored in the enrollment manifest, so the fleet server cannot switch it off; may be given on its own on an enrolled host. |

### Running the installer with fleet arguments

All of these are one command line; `^` is the cmd continuation character, so drop it if you put the command on a single
line. Use the same properties from any deployment tool that can pass MSI properties (Intune, SCCM/MECM, Group Policy,
Ansible, Chocolatey) - they are ordinary public properties.

**The fleet server has a publicly trusted certificate.** Nothing beyond the two properties from the install command:

```batch
msiexec /qn /l*v install.log /i NSCP-<version>-x64.msi ^
  FLEET_SERVER=https://fleet.example.com ^
  FLEET_TOKEN=<bootstrap-token>
```

**The fleet server has a private or self-signed certificate.** This is the common case - a fleet server generates a
self-signed certificate for itself by default - and it is the step people miss. Copy the issuing certificate to the
machine first (it is a public certificate, so it needs no protection in transit) and point `FLEET_CA` at the copy:

```batch
msiexec /qn /l*v install.log /i NSCP-<version>-x64.msi ^
  FLEET_SERVER=https://fleet.example.internal:8443 ^
  FLEET_TOKEN=<bootstrap-token> ^
  FLEET_CA=C:\ProgramData\fleet-ca.pem
```

`FLEET_CA` is a path on the machine being installed, read while the install runs - not a path on the machine that wrote
the command line - so put the file there before `msiexec` starts. Get it wrong and the install fails with a certificate
verification error that says nothing about the token; see
[Give the agents something to trust](fleet.md#step-2-give-the-agents-something-to-trust) for how to get the file out of
the fleet server.

**Enrolling as part of a real install.** The fleet properties combine with the properties that decide *what is
installed and where* as usual:

```batch
msiexec /qn /l*v install.log /i NSCP-<version>-x64.msi ^
  ADDLOCAL=ALL REMOVE=PythonScript ^
  LAYOUT=modern ^
  FLEET_SERVER=https://fleet.example.internal:8443 ^
  FLEET_TOKEN=<bootstrap-token> ^
  FLEET_CA=C:\ProgramData\fleet-ca.pem ^
  FLEET_HOSTNAME=web01.example.internal
```

**A fleet install writes no local configuration.** With `FLEET_SERVER` given, the only thing the installer adds to
`nsclient.ini` is the `[/includes] fleet` line: no modules from the monitoring-tool profile, no `allowed hosts`, no
generated password and no NRPE preset - everything comes from the fleet server. A value set locally would
[win over the fleet-managed one](fleet.md#step-5-send-it-some-configuration) and make the server's setting look
ignored. The configuration properties (`ALLOWED_HOSTS`, `NSCLIENT_PWD`, `CONF_SET`, `CONF_INCLUDES`, `NRPEMODE`,
`CERTIFICATE_KEY`, `NSCA_*`, `OP5_*`) are therefore ignored in fleet mode, with a warning in the install log for each
one passed; set them on the fleet server instead. An interactive install with `FLEET_SERVER` on the command line skips
the monitoring-tool and configuration pages altogether and only asks what to install. The certificate files
from `CERTIFICATE`/`CERTIFICATE_KEY`/`CERTIFICATE_CA` are still installed. Re-enrolling a host that already has a
configuration leaves that configuration as it is.

**From PowerShell.** PowerShell parses the arguments before `msiexec` sees them, so pass them as an array and wait for
the exit code rather than assuming it worked:

```powershell
$token = '<bootstrap-token>'
$msiArgs = @(
  '/qn', '/l*v', 'install.log', '/i', 'NSCP-<version>-x64.msi',
  'FLEET_SERVER=https://fleet.example.internal:8443',
  "FLEET_TOKEN=$token",
  'FLEET_CA=C:\ProgramData\fleet-ca.pem'
)
$p = Start-Process msiexec.exe -ArgumentList $msiArgs -Wait -PassThru
if ($p.ExitCode -ne 0) { throw "NSClient++ install failed with $($p.ExitCode), see install.log" }
```

A value containing spaces is quoted around the **value**, not around the whole pair:
`FLEET_CA="C:\Program Files\fleet-ca.pem"` works, `"FLEET_CA=C:\Program Files\fleet-ca.pem"` is not read as a
property at all.

<!-- @formatter:off -->
!!! warning "The lab shortcut"
    A fleet server you have no trust anchor for can still be enrolled against, but only if you say so explicitly -
    `FLEET_VERIFY_MODE=none` on its own fails the install, as does a `http://` url:

    ```batch
    msiexec /qn /i NSCP-<version>-x64.msi ^
      FLEET_SERVER=https://fleet.example.internal:8443 ^
      FLEET_TOKEN=<bootstrap-token> ^
      FLEET_VERIFY_MODE=none FLEET_INSECURE=1
    ```

    The enrollment response carries the certificate this agent pins from then on *and* the key it trusts for executable
    bundles, so an unverified enrollment hands both to whoever answered - and the pinning then works perfectly, against
    the wrong server. Only on a network you trust.
<!-- @formatter:on -->

### Checking the enrollment

Enrollment failures fail the install, so a non-zero exit code from `msiexec` is the first signal. The reason is in the
log you asked for with `/l*v`:

```batch
findstr /i fleet install.log
```

The bootstrap token is kept out of that log, but the log names the server, where the identity was written and, on a
failure, what went wrong. After a successful install:

- `security\agent-state.json` exists, beside the installation by default or under
  `C:\ProgramData\NSClient++\` with `LAYOUT=modern`.
- `nsclient.ini` has gained `fleet = ${fleet-folder}/fleet.ini` under `[/includes]`.
- the host leaves *awaiting enrollment* on the fleet server once the service has started and completed its first sync.

### What the installer does

During the install NSClient++ generates a key pair, sends a certificate request together with the token to
`FLEET_SERVER`, and stores the certificate material it gets back as `agent-state.json` in the `security` folder. It also
adds an include for the fleet-managed configuration (`[/includes] fleet = ${fleet-folder}/fleet.ini`). The service picks
all of this up on the next start and begins syncing its configuration from the fleet server; there is no module to
enable.

Both land wherever the host's [layout](#on-disk-layout-layout) puts them - beside the installation by default, or under
`C:\ProgramData\NSClient++\` with `LAYOUT=modern`. The include is written as the `${fleet-folder}` token rather than a
resolved path, so it follows the layout rather than pinning it.

A few things worth knowing:

- **Enrollment is required to succeed.** If the fleet server cannot be reached, or rejects the token, the install fails
  with an error explaining what went wrong rather than leaving you with an agent that never joined the fleet. Bootstrap
  tokens are one-time and are burned on first use, so a rejected token means generating a new install command. A
  certificate verification failure happens before the token is sent, so that token survives: fix `FLEET_CA` and run the
  same command again.
- **The installer has to be allowed to write the configuration.** Enrollment is what adds the include that makes the
  host read what the fleet server sends it, so combining `FLEET_SERVER` with `ALLOW_CONFIGURATION=0` - or installing
  onto a configuration the installer cannot update - fails the install rather than enrolling a host that then ignores
  everything the fleet server tells it. The install log names the reason the configuration was held to be unchangeable.
- **An already enrolled host keeps its identity.** If `agent-state.json` already exists (an upgrade, a repair, or a
  re-install over an existing installation) the enrollment is skipped and the existing identity is kept. Delete the file
  to enroll again.
- **Uninstalling discards the enrollment.** `agent-state.json` holds this host's private key and client certificate, so
  uninstalling removes it along with the other key material. The identity does not survive an uninstall/reinstall cycle,
  and because bootstrap tokens are one-time you need a fresh install command from the fleet server to enroll again -
  keep the host's registration on the server in mind before uninstalling to reinstall. Upgrading in place is unaffected.
- **The fleet server is verified.** The enrollment response supplies the certificate the agent pins for every later call
  and the key it trusts for executable bundles, so the connection is verified against the Windows ROOT store by default.
  Use `FLEET_CA=<file>` if the fleet server uses a private CA. `FLEET_INSECURE=1` (with a `http://` url and/or
  `FLEET_VERIFY_MODE=none`) opts out of that, which is only reasonable on a trusted network or for testing.
- **Keep the token out of your logs.** The token is hidden from the MSI log, but treat the deployment script that
  carries it as a secret; the token is a credential that exchanges for this host's client certificate.

### Enrolling after installation

The same enrollment can be done after installation with the command line, and is how a
Linux host enrolls since there is no MSI there:

```
nscp enroll --server https://fleet.example.com --token <bootstrap-token>
```

Add `--ca <file>` when the fleet server does not have a publicly trusted certificate -
which includes the self-signed one it generates for itself by default. See
[Give the agents something to trust](fleet.md#step-2-give-the-agents-something-to-trust).

## Installing your own TLS certificates

The MSI itself ships no certificates: when a TLS-enabled server (NRPE, WEB, ...) starts and finds nothing at its default
certificate path, the service generates a per-host self-signed certificate there. That gets you encryption out of the
box, but a self-signed certificate is exactly what a monitoring server cannot verify - so a silent install can hand the
installer CA-signed material instead:

```
msiexec /qn /i NSCP-<version>-x64.msi CERTIFICATE=c:\certs\myhost.pem CERTIFICATE_KEY=c:\certs\myhost.key CERTIFICATE_CA=c:\certs\my-ca.pem
```

The files are copied into the `security` folder under the default names every server module reads
(`certificate.pem`, `certificate_key.pem` and `ca.pem`), wherever the host's [layout](#on-disk-layout-layout) puts that
folder. Because the files exist, the service never generates its self-signed fallback, and no per-module certificate
configuration is needed.

- `CERTIFICATE` is the server certificate (chain) in PEM format. If the private key is embedded in the same file - the
  NSClient++ convention, and what the generated certificate looks like - it is all you need to pass.
- `CERTIFICATE_KEY` is the private key when you keep it in a separate file. The modules default to reading the key from
  the certificate file, so the installer also points the NRPE and WEB servers at it
  (`certificate key = ${certificate-path}/certificate_key.pem`); for other servers (NSCA, check_mk, check_nt) add the
  same `certificate key` setting to their section by hand. Passing `CERTIFICATE_KEY` therefore requires the installer to
  be allowed to write the configuration (do not combine it with `ALLOW_CONFIGURATION=0`).
- `CERTIFICATE_CA` is the CA (bundle) the servers verify *client* certificates against - what
  `NRPEMODE=SECURE`'s `verify mode = peer-cert` checks the connecting monitoring server against. It is independent of
  the other two: passing only `CERTIFICATE_CA` keeps the generated server certificate but pins who may connect.

A few things worth knowing:

- **A wrong command line fails the install.** A missing file, a certificate and key swapped, or a certificate with no
  key anywhere (neither embedded nor via `CERTIFICATE_KEY`) fails before anything is copied, rather than installing an
  agent that silently serves the self-signed fallback - or nothing at all.
- **The properties are one-shot.** They name files on the installing machine at install time; the installer copies
  them and does not remember where they came from. Re-run the installer with the properties (or replace the files in
  the `security` folder) to rotate the material - passing them again on an upgrade replaces the installed copies.
- **Uninstalling removes the copies.** The installed `certificate.pem`, `certificate_key.pem` and `ca.pem` are cleaned
  up with the rest of the key material; the files you pointed the properties at are yours and are left alone.
- **They configure the servers, not the installer.** These certificates are what the agent *serves*. They are unrelated
  to `TLS_CA`/`FLEET_CA`, which tell the installer what to trust when *it* connects out (to a settings or fleet
  server).

To do the same after installation, use `nscp nrpe install --certificate ... --certificate-key ...` and
`nscp web install --certificate ... --certificate-key ...` - see [Securing NSClient++](securing.md).

## Copy configuration from a HTTP server

Staring with version 0.10.5 it is possible to download a configuration file from a HTTP server and use that as
the configuration for NSClient++.

```
msiexec /i NSClient++.msi IMPORT_CONFIG=https://myserver.com/nsclient.ini
```
This will then copy the config file from the server and use that as the configuration file.
This is useful if you do not have a good way to manage Windows Machines.

## Use configuration from a HTTP server

A simple way to manage NSClient++ configuration is to use the HTTP configuration backend.
This way you can manage the configuration from a central server and all your clients will automatically pick up
the configuration from there.
Any changes you make to the configuration file on the server will automatically be picked up by the clients.

```
msiexec /i NSClient++.msi CONFIGURATION_TYPE=https://myserver.com/nsclient.ini
```

Use `https://`. A plain `http://` source is refused, because the download is the agent's whole configuration and
nothing authenticates the server: the agent logs `Refusing to fetch settings` and runs without it. A silent install
that names such a source in `CONFIGURATION_TYPE` or `IMPORT_CONFIG` fails like one whose source cannot be fetched, with
`a plain http:// source is refused` in the log. Two cases do not fail: an upgrade of a host whose `boot.ini` already
lists that url, which carries on with the configuration the host has cached, and a host whose `boot.ini` has
`allow plaintext = true` under `[tls]`, where the file is fetched. The interactive installer stops on its
configuration page for the same sources, see [When the configuration cannot be loaded](#when-the-configuration-cannot-be-loaded).

### Verifying the settings server

Over `https` the installer verifies the server certificate before it uses what
it downloaded - that file becomes the whole configuration of the agent,
including its external script definitions, so whoever can answer for the
settings host would otherwise own the machine.

The certificate is checked against the Windows ROOT certificate store, which the
installer exports to a temporary bundle for the duration of the install (the
service maintains its own copy at `${ca-path}`, but that file does not exist yet
while the installer is running). Nothing needs to be configured for a settings
server whose certificate was issued by a public CA, or by an internal CA that
has been rolled out to the machine's trust store.

For a private CA that is *not* in the Windows store, point `TLS_CA` at the
issuing CA instead:

```
msiexec /i NSClient++.msi CONFIGURATION_TYPE=https://myserver.com/nsclient.ini TLS_CA=c:\certs\my-ca.pem
```

`TLS_CA` is used verbatim and replaces the exported store, so it also works for
pinning a single issuer. It is written to `boot.ini`, so the service keeps using
it for later fetches.

As a last resort verification can be turned off with `TLS_VERIFY_MODE=none`,
which makes the download trust whatever answers. Do this only on a network you
control; it is the one setting that turns a compromised or spoofed settings
server into remote code execution on every agent that boots against it.

### When the configuration cannot be loaded

A silent install that names a configuration with `CONFIGURATION_TYPE` or
`IMPORT_CONFIG` and cannot load it fails, with exit code 1603 and before any
file is copied. That covers a source that reports an error while loading (a
download that fails, a certificate that does not verify), a plain `http://`
source, which the agent refuses to fetch, and an `IMPORT_CONFIG` file that does
not exist. The reason is in the log (`/l*v
install.log`), on a line starting with `The configuration given on the command
line`, for instance:

```
The configuration given on the command line (https://myserver.com/nsclient.ini) could not be loaded: Failed to download ...: certificate verify failed
```

`certificate verify failed` means the machine does not trust the CA that
issued the settings server's certificate: add that CA to the Windows ROOT
store or pass `TLS_CA`, as described above. The message names the source
without its query string or user name, since those can hold a credential.

The interactive installer applies the same rule when `CONFIGURATION_TYPE` or
`IMPORT_CONFIG` is on its command line. It shows the reason on a page titled
*NSClient++ Configuration* with **Next** disabled: cancel, correct the problem
or the command line, and start it again. It does not offer another
configuration to pick instead, because one given on the command line takes
precedence over the choice made in the wizard.

The configuration is loaded a second time while the files are being installed,
by the `LocalSystem` account the service runs as. If it loaded for you but not
for that account - the CA is in your own certificate store and not the
machine's, or the proxy is configured per user - the install fails there, is
rolled back, and the log line says `could not be loaded by the LocalSystem
account`.

An upgrade that names the configuration the host already uses does not fail
on errors in it: they are logged and the configuration is left alone, so a
deployment can repeat the same command line while the settings server is down.
The same goes for errors from the host's *previous* configuration when you name
a new local file that does not exist yet, which is how a host is moved off a
settings server that is gone.

Up to and including 0.29.0 such an install succeeded with a default local configuration and
none of the other options applied, so check hosts that were installed that way:
their `boot.ini` points at `ini://${shared-path}/nsclient.ini` and not at the
settings server.
