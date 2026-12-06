---
icon: "🔧 🔒"
modules: [CheckProxmox]
action: none
---
**New `nscp-proxmox-setup` helper for Proxmox VE nodes.** Nothing to do on an
existing install. The Linux packages now ship `/usr/sbin/nscp-proxmox-setup`,
which, run as root on a Proxmox VE node, does the manual setup of the
[Proxmox VE scenario](../scenarios/proxmox.md) in one step: it creates (or
reuses) the user `nscp@pve` with the read-only PVEAuditor role on `/`,
creates an API token for it (by default one per node,
`monitoring-<short host name>`), stores the secret in
`/etc/nsclient/pve-token` (`root:nsclient`, `0640`) without printing it or
passing it on a command line, copies the cluster CA, and writes
`[/settings/proxmox]` (`url = https://localhost:8006`, `token id`,
`token file`, `ca`, `verify mode = peer`) and enables `CheckProxmox`. It is
a first-time setup only: it never replaces a token that already exists
(it stops and prints the command that removes it), and undoing it is a few
manual commands listed in the scenario. `--dry-run` prints its plan. It is
installed only where the module is built, and not on Windows or macOS. See the
[security notice](../security/notices.md#checkproxmox-stores-a-proxmox-ve-api-token-and-sends-it-to-the-configured-urls).
