---
icon: "🍎"
modules: [packaging]
action: conditional
---
**The macOS package no longer replaces `nsclient.ini` when it is installed over an existing install.**
Installing a newer `.pkg`, or unpacking a newer tarball, used to put the
packaged defaults over `/usr/local/etc/nsclient/nsclient.ini`: passwords,
allowed hosts and enabled modules went back to what the package ships. The
Linux packages were not affected. The package now carries the defaults as
`nsclient.ini.default`; the installer creates `nsclient.ini` from it only when
there is none, and the uninstaller keeps `nsclient.ini` unless `--purge` is
given.

If you upgraded a macOS install between earlier versions, check that
`nsclient.ini` still holds your settings: an upgrade before this one will have
reset it. Upgrading to this version from any earlier one keeps the file.

A first install from the tarball now has to create the file itself:

```bash
sudo cp /usr/local/etc/nsclient/nsclient.ini.default /usr/local/etc/nsclient/nsclient.ini
```
