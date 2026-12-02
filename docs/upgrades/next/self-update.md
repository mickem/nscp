---
icon: "🔒 🔧"
modules: [core]
action: none
---
**New command `nscp update`, and optional automatic updates on Windows.**
`nscp update` looks up the newest release of NSClient++ and shows whether it is
newer than the running one; on every platform, without changing anything. On
Windows, for a copy installed by the MSI, `nscp update --install` (from an
elevated prompt) downloads the MSI for the running architecture, checks it
against the SHA-256 the release publishes and against the publisher's
Authenticode signature, and hands it to the Windows Installer, which stops the
service, replaces it and starts it again. `--release <tag>` picks a release,
`--force` allows a reinstall or a downgrade. Nothing to do on an existing
install: the service installs nothing by itself unless you set
`automatic = true` under the new `[/settings/update]` section, optionally with
a maintenance `window = 02:00-04:00`. Linux and macOS keep using the package
manager. See [Updating from NSClient++](updating.md) and the
[security notice](../security/notices.md#self-update-nscp-update-and-optional-automatic-updates-on-windows).
