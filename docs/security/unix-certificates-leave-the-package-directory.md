---
title: "Unix: TLS certificates and keys leave the package directory"
fixed_in: 0.29.0
severity: "Hardening"
modules: [packaging, NRPEServer, NSCAServer, NSClientServer, CheckMKServer, NCPAServer, WEBServer]
action: none
---
On Linux and macOS the default `${certificate-path}` was the package
directory's `security` folder (`/usr/lib/nsclient/security`). The server's TLS
private key, and a generated CA key, were written there:

- The package manager does not know those files, so removing or purging the
  package left a private key behind.
- The folder is world-traversable, so the key was protected by its own mode
  alone.
- A read-only `/usr` could not take the key at all, which left the listener
  without a certificate.

The default is now `/etc/nsclient/security`, `root:nsclient 0750`: root writes
it, the service account reads it, other local accounts cannot enter it. The
install scripts move existing files there on upgrade, and `dpkg --purge`
removes the folder. No remote exposure changes; this is about where a key
rests on disk.

**What to do:** nothing on a default packaged install. See the
[upgrade note](../setup/upgrading.md) if you set `shared-path` in `boot.ini`,
install without a package, or write the certificate from your own tooling.
