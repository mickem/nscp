---
icon: "✨ 🔒"
modules: [WEBServer, core, packaging]
action: none
---
**An overlay lets the agent save its configuration on Linux and macOS without
writing `nsclient.ini`.** `sudo nscp settings --service-writable overlay` adds
`[/overlay] file = ${storage-path}/nsclient.overlay.ini` to `nsclient.ini`;
after a restart, a *Save* in the web UI or over the REST API is written to
`/var/lib/nsclient/nsclient.overlay.ini`, a file only the service account can
read, and `nsclient.ini` stays exactly as the package or your configuration
management left it. The agent reads both: where both set a key the overlay
wins, and a key removed through the agent is recorded in the overlay as
removed. `sudo nscp settings --path ... --key ... --set ...` still writes
`nsclient.ini` and takes that key back from the overlay, `nscp settings
--validate` lists the overlay as a source of its own, and `--service-writable
off` moves what the overlay holds into `nsclient.ini` and removes it. It is
opt-in, and an overlay can hold anything `nsclient.ini` can: back it up with
`nsclient.ini`, and read the
[security notice](../security/notices.md#letting-the-service-account-save-its-configuration-is-an-explicit-choice-on-unix)
before turning it on. Windows is unaffected. See
[Saving configuration from the web UI](installing.md#saving-configuration-from-the-web-ui).
