---
icon: "📦 🔒"
modules: [packaging, NRPEServer, NSCAServer, NSClientServer, CheckMKServer, NCPAServer, WEBServer, NRPEClient, IcingaAgent]
action: conditional
---
**Linux and macOS: certificates move from the package directory to `/etc/nsclient/security`.**
The default `${certificate-path}` was `${shared-path}/security`, which is
`/usr/lib/nsclient/security` on a packaged install: inside the package, where
a generated private key is unknown to the package manager, survives a purge,
and cannot be written at all when `/usr` is read-only. It is now
`${etc}/nsclient/security` (`/etc/nsclient/security`; `/usr/local/etc/nsclient/security`
on macOS), owned by root and readable by the service account. Windows is not
affected. See the
[security notice](../security/notices.md#unix-tls-certificates-and-keys-leave-the-package-directory).

The DEB, RPM and macOS install scripts move what is in the old folder to the
new one when you upgrade: the certificate, its key, a `ca.pem` and anything
else you put there. On a default install there is nothing to do. What the
scripts leave alone, and say so when they do:

| Left where it is | Why | What to do |
|---|---|---|
| `nrpe_dh_*.pem` | Shipped by the package. `${nrpe-dh}` finds them in either folder. | Nothing. |
| A file `nsclient.ini` names by its full path | The setting still finds it. | Nothing, or move the file and change the setting. |
| Everything, when `boot.ini` sets `certificate-path` or `shared-path` | The host is not on the default. | See below if it is `shared-path` you set. |
| A file that is already in the new folder | The one in the new folder is used. | Remove the stray one. |

Check these if they apply to you:

- **`shared-path` set in `boot.ini`.** The certificates used to follow it to
  `<shared-path>/security` and no longer do. Add
  `certificate-path = <shared-path>/security` under `[paths]` to keep them
  there, or move them to `/etc/nsclient/security`.
- **An install that is not from a package** (a source build, a container
  image). Nothing moves the files for you: move them, or set
  `certificate-path` in `boot.ini`.
- **Scripts and configuration management** that write
  `/usr/lib/nsclient/security/certificate.pem` have to write the new path.
- **`dpkg --purge`** now removes `/etc/nsclient/security` with the rest of the
  configuration. Keep a copy of a certificate you want to reuse.

Only the CA that client certificates are verified against, `ca.pem` in this
folder, moves. The CA bundle that outgoing connections verify a server against
is `${ca-path}`, the distribution's own file, and stays where it is.
