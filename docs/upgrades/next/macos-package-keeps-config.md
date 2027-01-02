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

**Upgrading to this version with the `.pkg` from an earlier one still resets the
file, one last time**: the installer removes files the newer package no longer
carries. Back up `nsclient.ini` first, and put it back afterwards:

```bash
sudo cp -p /usr/local/etc/nsclient/nsclient.ini /usr/local/etc/nsclient/nsclient.ini.backup
# install the new package, then:
sudo cp -p /usr/local/etc/nsclient/nsclient.ini.backup /usr/local/etc/nsclient/nsclient.ini
sudo launchctl kickstart -k system/com.nsclient.nscp
```

Later upgrades keep the file. If you already upgraded a macOS install between
earlier versions, check that `nsclient.ini` still holds your settings.

A first install from the tarball now has to create the file itself:

```bash
sudo cp /usr/local/etc/nsclient/nsclient.ini.default /usr/local/etc/nsclient/nsclient.ini
```
