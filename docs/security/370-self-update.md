---
title: "Self update: `nscp update` and optional automatic updates on Windows"
fixed_in: next
severity: "Informational"
modules: [core]
action: none
---
NSClient++ can now download a release of itself and run its installer: by hand
with `nscp update --install`, or from the running service when
`[/settings/update] automatic = true`. On Windows the service runs as
LocalSystem, so this is a path on which a file from the network is executed
with full privileges. It is off by default, and this is what stands between
the network and the installer:

- **Nothing remote can start it.** There is no check command and no REST
  endpoint for it. An install starts from an elevated prompt on the host, or
  from the service's own timer once the operator has turned `automatic` on in
  the configuration.
- **The release metadata is fetched over verified HTTPS.** A plain `http://`
  release url is refused unless `boot.ini` carries `[tls] allow plaintext =
  true`, redirects are followed only to urls that would have been accepted in
  the first place, and HTTPS is never allowed to redirect to HTTP.
- **The installer has to match the published SHA-256.** The digest comes from
  the release metadata; a release that publishes none is not installed, and a
  download of the wrong size or digest is discarded before anything is written.
- **The installer has to be signed by the publisher of the running
  `nscp.exe`.** The MSI's Authenticode signature is validated against the
  machine's trust store and the signing certificate's subject is compared with
  that of the running executable, so a validly signed installer from anyone
  else is refused. Certificate revocation is not checked: a monitored server
  often cannot reach the CA's revocation service, and failing closed there
  would stop such hosts from ever updating.
- **The download folder is restricted to SYSTEM and Administrators** before the
  installer is written, and a folder that is a junction or a link is refused,
  so an unprivileged local account cannot swap the file between the check and
  the install.
- **Only newer releases are installed automatically.** A reinstall or a
  downgrade takes `--force` at an elevated prompt.

`require signature = false` removes the signature check for unsigned builds of
one's own; the digest from the release metadata is then the only check, and
whoever controls the release url controls what is installed.

The request to the release server carries the running version and
architecture in its `User-Agent` (`NSClient++/0.29.0 (x64) self-update`) and
nothing else about the host. Nothing is requested unless `nscp update` is run
or `automatic` is on.

**What to do:** nothing; the feature is off unless you turn it on. If you do
turn `automatic` on, leave `require signature` on, keep the release `url` on
HTTPS, and treat write access to `[/settings/update]` like the ability to
install software on the host. See
[Updating from NSClient++](../setup/updating.md).
