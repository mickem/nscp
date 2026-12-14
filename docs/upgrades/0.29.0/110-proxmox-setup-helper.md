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
passing it on a command line, and writes `[/settings/proxmox]` (`url`,
`token id`, `token file`, `ca`, `verify mode = peer`) and enables
`CheckProxmox`. On a node serving the certificate Proxmox VE generated, `url`
is `https://localhost:8006` and `ca` a copy of the cluster CA; on one
serving a custom (e.g. ACME) certificate, `url` names the host the
certificate was issued for and `ca` is the system CA bundle (`--url` and
`--ca` override both). Before it creates anything it checks with
`openssl s_client` that the `url` verifies against that CA, and stops if it
does not. It is
a first-time setup only: it never replaces a token that already exists
(it stops and prints the command that removes it), and undoing it is a few
manual commands listed in the scenario. `--dry-run` prints its plan. It is
installed only where the module is built, and not on Windows or macOS. See the
[security notice](../security/notices.md#checkproxmox-stores-a-proxmox-ve-api-token-and-sends-it-to-the-configured-urls).
