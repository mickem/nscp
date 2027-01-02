# Updating the agent (`nscp update`)

NSClient++ can update itself: `nscp update` finds the latest release, verifies
it, and installs the package built for the host it runs on. It is a command,
not something the service does in the background - run it by hand, or have the
operating system's scheduler run it periodically.

It installs on Windows and macOS. On Linux it finds, downloads and verifies
the package, and leaves installing it to the package manager - see
[Linux](#linux).

<!-- @formatter:off -->
!!! warning "Experimental"
    Self-update is new. Its options and output may still change, and it is off
    unless you run the command or schedule it yourself.
<!-- @formatter:on -->

For what changes between versions, and what to check before moving to a new
one, see [Upgrading](upgrading.md).

## Quick start

```
nscp update --check           # is there a newer release? needs no privileges
nscp update --download-only   # download and verify the package, install nothing
nscp update                   # Windows: from an elevated prompt
sudo nscp update              # macOS: download, verify, install
```

`nscp update` exits 0 when the host is already up to date or the update was
installed, and 1 on any failure - so a scheduler that reports failed jobs tells
you when an update did not go through. Windows is the exception for the last
step: there the command exits 0 once the installer has been started, and a
failure inside the installer is only in its log and in the version the agent
reports afterwards (see [What it does](#what-it-does)).

## What it does

1. **Finds the release.** It asks the GitHub releases API for the newest stable
   release (`--prerelease` also considers pre-releases, `--to 0.31.0` names a
   version). If that is not newer than the running agent it stops.
2. **Verifies the release manifest.** Every release carries
   `NSCP-<version>-manifest.json`, listing the SHA-256 and size of each
   package, and a signature over it made with the project's release key. The
   agent carries the public half of that key and refuses a manifest it did not
   sign.
3. **Chooses the package** for this host: the MSI for the Windows architecture,
   the `.deb` or `.rpm` for the distribution release, the `.pkg` on macOS.
4. **Downloads and verifies the package** against the manifest: the size must
   match and so must the SHA-256, computed while the bytes arrive.
5. **Installs it** with the platform's own installer, which also restarts the
   service. On Linux it stops before this step: `--download-only` leaves the
   verified package for the package manager.

    | Platform | Installer |
    |----------|-----------|
    | Windows | `msiexec /i <package> /qn /norestart` |
    | macOS | `installer -pkg <package> -target /` |

6. **Checks the result.** On macOS it asks the installed binary for
   its version and fails if that is not the new one. On Windows the installer
   is started and left to finish on its own - it has to replace the very
   `nscp.exe` that started it - so the command reports where the installer log
   is, and `nscp --version` a minute later tells whether it worked.

The configuration is kept, as on any package upgrade: the installers leave
`nsclient.ini` and the files next to it alone. On Windows the update is
installed into the folder the agent is already in, so an agent installed
somewhere other than `C:\Program Files\NSClient++` stays there.

Two choices made when the agent was installed on Windows are not kept, because
the installer applies its defaults on every upgrade, by hand or through
`nscp update`:

- **Features left out come back.** An install without, say, Python scripting
  has it again after the update.
- **The service is set to start automatically, and is started.** A service
  that was stopped and set to manual start is running afterwards. The account
  it runs as is kept.

Where either matters, do not schedule the update on that host: update it by
hand with the installer and the options you installed it with.

### What it trusts

Only the release key. The server the release is listed on, the server the
package comes from and the connection to both are treated as untrusted, which
is why a mirror works (`--url`) and why a tampered package, a swapped manifest
or a redirect to another host are all refused rather than installed.

An older release is never installed on its own, whatever the server offers: a
server that answers with an old release only makes the agent say it is up to
date. Going back is something you ask for, with `--to <version>
--allow-downgrade`. That works on macOS. The Windows installer does
not install an older version over a newer one, so on Windows `nscp update`
refuses to: uninstall the agent and install the older version, which
`--download-only` fetches and verifies for you.

The key is built into the agent, not read from `nsclient.ini`. The service
account may be allowed to write the configuration, and the update runs as root
or SYSTEM: a key or a download location taken from the configuration would let
the service account choose what gets installed. For the same reason the
options live on the command line of the scheduled job.

### Where it will not update

- **A host no package is built for.** Packages are linked against one
  distribution release; `nscp update` refuses a host it has no package for
  rather than install a neighbouring one. `--asset` overrides the choice for a
  derivative you know to be compatible, e.g.
  `--asset ubuntu-24.04-amd64.deb`.
- **Linux.** `nscp update` without `--check` or `--download-only` is refused
  there: installing a package is the package manager's.
- **An agent the installer did not put in place.** On Windows the command
  must be run from the `nscp.exe` the installer put in place: an unpacked
  copy is refused, whether or not an installed agent is also on the host.
- **A build without the command.** A distribution that updates the agent from
  its own repository can build it without `nscp update`
  (`-DNSCP_SELF_UPDATE=OFF`); such an agent does not have the command.
- **A release without a signed manifest.** That is every release older than
  this feature; install those by hand.
- **Installs managed by something else.** If winget, Chocolatey, Scoop, a
  package repository or a configuration management tool installs the agent,
  keep updating it there. `nscp update` installs the MSI or package directly,
  and that tool's records then no longer match what is on disk. A Scoop
  install in particular is an unpacked archive, not an MSI.

## Running it on a schedule

### Linux

On Linux `nscp update` does not install. A package repository together with
the distribution's own unattended upgrades is the way to keep software current
there, and a package installed behind the package manager's back is one it can
no longer account for.

What the command does on Linux is find and fetch: `--check` reports whether a
newer release exists, and `--download-only` downloads the package for the
distribution release and verifies it against the signed manifest, which a
download in a browser does not do. Install the file it names with the package
manager:

```
nscp update --download-only --dir /tmp/nscp
sudo apt-get install /tmp/nscp/NSCP-<version>-<distribution>-<arch>.deb   # Debian, Ubuntu
sudo dnf install /tmp/nscp/NSCP-<version>-<distribution>-<arch>.rpm       # Rocky, RHEL
```

### Windows (Task Scheduler)

Create a task that runs as SYSTEM. Weekly, on a night of your choosing:

```
schtasks /create /tn "NSClient++ update" /ru SYSTEM /rl HIGHEST ^
    /sc weekly /d SUN /st 03:00 ^
    /tr "\"C:\Program Files\NSClient++\nscp.exe\" update"
```

The installer's verbose log is written next to the downloaded package, in a
folder under the temporary directory of the account that ran the update
(`C:\Windows\Temp\nscp-update-…` for SYSTEM). The package and its log are left
there after the update; remove old ones when you tidy that directory.

### macOS (launchd)

Run it from a LaunchDaemon, which runs as root. Save this as
`/Library/LaunchDaemons/com.nsclient.nscp.update.plist`, adjust the path to
where `nscp` is installed, and load it with `sudo launchctl bootstrap system
/Library/LaunchDaemons/com.nsclient.nscp.update.plist`:

```xml
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Label</key><string>com.nsclient.nscp.update</string>
  <key>ProgramArguments</key>
  <array>
    <string>/usr/local/sbin/nscp</string>
    <string>update</string>
  </array>
  <key>StartCalendarInterval</key>
  <dict><key>Weekday</key><integer>0</integer><key>Hour</key><integer>3</integer></dict>
</dict>
</plist>
```

## Options

| Option | Meaning |
|--------|---------|
| `--check` | Only report whether a newer release exists. Needs no privileges, installs nothing. |
| `--download-only` | Download the package and verify it against the signed manifest, but do not install it. |
| `--dir <path>` | Download the package here and leave it. Default: a temporary directory - one only administrators can enter when the package is to be installed. |
| `--to <version>` | Update to this version instead of the latest. |
| `--allow-downgrade` | With `--to`: install a version older than the running one. Not on Windows, where the installer refuses it. |
| `--prerelease` | Also consider pre-releases. |
| `--asset <suffix>` | The package to take, as the part of its file name after `NSCP-<version>-`. |
| `--url <url>` | Where releases are listed: a GitHub-style releases API url. Default `https://api.github.com/repos/mickem/nscp/releases`. |
| `--public-key <file>` | PEM file with the Ed25519 public key release manifests must be signed by, instead of the key built into the agent. Repeatable. |
| `--ca`, `--tls-version`, `--verify` | TLS settings for the download. Default: verify against the platform CA bundle, TLS 1.2 or later. On Windows that bundle is a copy of the Windows root store; if the server's certificate does not verify against it, `nscp update` has Windows contact the server, which makes it fetch a root certificate it had not needed before, copies the store again and tries once more. |
| `--timeout <seconds>` | How long a single read or write to the server may take. Default 60. |

## Using a mirror

A host without access to GitHub can update from a server of your own. Serve,
over http or https:

- a JSON document shaped like the GitHub release listing - `tag_name`, and an
  `assets` array of `name` and `browser_download_url` - at
  `<url>/latest` (and at `<url>/tags/<version>` if you use `--to`), where
  `<url>` ends in `/releases`; any other `--url` is fetched exactly as given;
- the release's `NSCP-<version>-manifest.json`, its `.sig`, and the packages,
  unchanged, at the urls the listing names.

The manifest and signature are the ones from the project's release: the mirror
does not need, and must not have, the signing key.

## How it relates to `check_nscp_update`

[`check_nscp_update`](../reference/check/CheckNSCP.md#check_nscp_update) is a
check: it tells your monitoring that a host is behind. `nscp update` is what
brings it up to date. They are independent - the check needs no privileges and
changes nothing.
