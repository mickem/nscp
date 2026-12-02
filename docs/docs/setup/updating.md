# Updating NSClient++ from NSClient++

NSClient++ can look up the newest release and, on Windows, install it over
itself. There are two ways to use it:

* **By hand:** `nscp update` shows what is available and `nscp update --install`
  installs it.
* **Automatically:** with `automatic = true` under `[/settings/update]` the
  running service does the same thing by itself, inside a maintenance window
  if you give it one. This is off by default.

Both do the same work: ask the release server for a release, download the MSI
for the build that is running, check it, and hand it to the Windows Installer.
The installer stops the service, replaces it and starts it again - exactly what
running `msiexec /i NSCP-<version>-<arch>.msi /qn /norestart` does, and the
configuration is kept the same way.

!!! note "Windows and MSI installs only"
    Installing works on Windows, for a copy of NSClient++ that was installed by
    the MSI. On Linux and macOS `nscp update` reports the newest release and
    leaves installing it to the package manager. A copy unpacked from the zip
    or installed by Scoop has no MSI product to upgrade and is refused. A copy
    installed by Chocolatey or winget *is* an MSI install and can be updated
    this way, but the package manager is not told: it keeps listing the version
    it installed until its own next upgrade.

Hosts managed by a fleet server are not treated differently yet: this works the
same whether a host is enrolled or not.

## Checking for a release

`nscp update` on its own changes nothing and downloads nothing but the release
metadata:

```
$ nscp update
Running:   0.4.0 (amd64)
Newest:    0.28.0  https://github.com/mickem/nscp/releases/tag/0.28.0
Update available: 0.28.0 is newer than the running 0.4.0.
This platform has no installer to run: install 0.28.0 with the package manager.
```

That is a Linux build. On Windows the same command also names the installer
for the running build (`NSCP-<version>-x64.msi`, `-Win32`, `-ARM64` or
`-Win32-legacy-xp`), its size and the SHA-256 the release publishes for it.

| Option | What it does |
|--------|--------------|
| `--check` | Report only. The default when `--install` is not given. |
| `--install` | Download, check and start the installer. Needs an elevated prompt. |
| `--release <tag>` | Look up or install that release instead of the newest, e.g. `--release 0.28.0`. |
| `--experimental` | Consider pre-releases when looking for the newest release. |
| `--force` | Install even when the release is the running version (a reinstall) or an older one (a downgrade). |
| `--url <url>` | Ask this release server instead of the configured one. |

To monitor whether an update is available, use the
[`check_nscp_update`](../reference/check/CheckNSCP.md#check_nscp_update) check;
it does not install anything.

## Installing a release

From an elevated prompt:

```
nscp update --install
```

The command returns as soon as the installer is running; it does not wait for
it, because the installer replaces `nscp.exe` and cannot do that while the
command is still running. It prints where the installer writes its log. The
service is down for as long as the installer takes.

How the install went is reported by whichever NSClient++ starts next, in its
log:

* `NSClient++ was updated from 0.28.0 to 0.29.0` when the new version came up.
* `The update to 0.29.0 started ... did not install: still running 0.28.0.
  Installer log: ...` when the Windows Installer rolled back or never got as
  far as stopping the service. The log it names is the `msiexec /l*v` log.

To reinstall the running version, or go back to an older one:

```
nscp update --install --release 0.28.0 --force
```

## Automatic updates

```ini
[/settings/update]
automatic = true
window = 02:00-04:00
```

With this the service asks for the newest release once a day and, when it is
newer than the running version and the local time is inside the window,
installs it. It never reinstalls and never downgrades. The settings are read
when the service starts.

| Key | Default | Meaning |
|-----|---------|---------|
| `automatic` | `false` | Let the service install newer releases by itself. |
| `channel` | `stable` | `stable`, or `experimental` to take pre-releases too. |
| `window` | *(empty)* | When an install may start, as `HH:MM-HH:MM` in local time. A window that ends before it starts runs past midnight (`23:00-01:00`). Empty is any time. A value that cannot be read turns automatic updates off rather than meaning "any time". |
| `check interval` | `24h` | How often the service asks for the newest release. At least `1h`. |
| `retry interval` | `7d` | How long a release whose install did not take is left alone before it is tried again. A newer release is tried at once. |
| `url` | `https://api.github.com/repos/mickem/nscp/releases` | The release server: the GitHub releases API or a mirror that answers the same way. |
| `tls version` | `tlsv1.2+` | Minimum TLS version for the lookup and the download. |
| `verify mode` | `peer` | How the server certificate is verified. |
| `ca` | `${ca-path}` | The CA bundle the server certificate is verified against. |
| `timeout` | `60s` | How long a single read or write may take. |
| `require signature` | `true` | Only install an MSI signed by the publisher of the running `nscp.exe`. |
| `folder` | `${cache-folder}/update` | Where the installer, its log and the record of the last attempt are kept. |

Each install stops the service, so a release that fails to install is not
retried on every check: the service logs that the install did not take and
waits `retry interval` before trying that release again.

The service waits a few minutes after it starts before its first check, and
looks at the window every ten minutes, so pick a window of half an hour or
more.

A proxy is taken from `boot.ini`, the same `[proxy]` section the settings
loader uses:

```ini
[proxy]
url = http://proxy.example.com:3128
no_proxy = localhost,.internal
```

## What is checked before the installer runs

Every one of these has to hold, and the first that does not stops the update
before the installer is started:

1. **The release server is reached over HTTPS** and its certificate verifies.
   A plain `http://` url is refused unless `boot.ini` has
   `[tls] allow plaintext = true`, and an HTTPS address that redirects to plain
   HTTP is refused always.
2. **An MSI-installed NSClient++ is there to upgrade**, and the process may
   install software (the service account, or an elevated prompt).
3. **The download matches the SHA-256 the release publishes** for that file. A
   release that publishes no digest for the installer is not installed.
4. **The MSI carries a valid Authenticode signature from the same publisher as
   the running `nscp.exe`.** The certificate chain is validated against the
   machine's trust store; certificate revocation is not checked, because
   monitored servers often cannot reach the CA's revocation service.
5. **The download folder is restricted to SYSTEM and Administrators** before
   the installer is written into it, so that nothing can replace the file
   between the check and the install.

`require signature = false` turns off the fourth check and nothing else. It is
there for builds of your own, which are not signed and so have no publisher to
compare with; the digest is then the only thing that says the file is the one
the release server described.

## Using a mirror

Point `url` at something that answers like the GitHub releases API: a JSON
release object (or a list of them) with `tag_name`, `prerelease`, and `assets`
that each have `name`, `browser_download_url`, `size` and
`digest` (`sha256:<hex>`). A url ending in `/releases` is extended the way the
API expects (`/releases/latest`, `/releases/tags/<tag>`); any other url is
asked as given. The installer is downloaded from the `browser_download_url`
and still has to match the digest and carry the publisher's signature.
