---
icon: "🧪 🔒"
modules: [CheckProxmox]
action: none
---
**New experimental `CheckProxmox` module.** Nothing to do on an existing
install: the module is not enabled by default. It monitors a Proxmox VE node
or cluster through the PVE REST API with the agent's own HTTPS client and a
read-only API token, from a PVE node itself or from any other Linux or
Windows machine, and brings two checks: `check_proxmox` (API reachable,
version, quorum, nodes online) and `check_proxmox_vms` (one row per VM and
container: state, HA state, lock, CPU, memory, uptime; `vm=` names guests
that must exist and run). The API and the token are configured once under
`[/settings/proxmox]` (`url`, which takes several node urls tried in order,
`token id` plus `token secret` or `token file`, `ca` for the cluster CA, and
`node` to scope the guest check); no check accepts a `url=`, `host=` or
`token=` argument, so a REST caller cannot redirect the token to another
server. Both commands are marked experimental until the keywords and output
have settled against real clusters. Building from source needs Boost 1.77 or
later for this module; with an older Boost it is skipped and the rest of the
agent builds as before. The Windows installer ships the module with the other
check plugins (the "Check Plugins" feature). See the
[security notice](../security/notices.md#checkproxmox-stores-a-proxmox-ve-api-token-and-sends-it-to-the-configured-urls).
