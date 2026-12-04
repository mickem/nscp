---
title: "CheckProxmox stores a Proxmox VE API token and sends it to the configured urls"
fixed_in: next
severity: "Informational (a new module; nothing changes unless it is enabled and given a token)"
modules: [CheckProxmox]
action: none
---
The new, experimental `CheckProxmox` module authenticates to the Proxmox VE
API with an API token configured under `[/settings/proxmox]` (`token id` plus
`token secret` or `token file`) and sends it, as an
`Authorization: PVEAPIToken=...` header, to every url listed in `url` that it
tries. Whoever holds that token can read what the token is allowed to read -
with the recommended PVEAuditor role, the configuration and state of every
node, guest and storage in the cluster - so the module is built to keep it
where the operator put it:

- **The destination is the operator's alone.** No check takes a `url=`,
  `host=` or `token=` argument, so a caller allowed to run checks (over REST,
  `queries.execute`) cannot point the agent, and its token, at a server of
  their choosing. Failover only moves between the urls in the settings.
- **https only, verified by default.** A `url` that is not `https://` is
  refused, and `verify mode` defaults to `peer` (chain and host name), so
  the token is not sent until the server has proven it is the configured
  one. The node certificates of a cluster are signed by its own CA, which
  the system store does not know: set `ca` to a copy of
  `/etc/pve/pve-root-ca.pem` rather than turning verification off.
  `verify mode = none` is honoured, and the agent logs a warning naming the
  urls the token is then sent to unverified.
- **The secret stays out of output.** `token secret` is registered as a
  password, so it is redacted wherever settings are listed; it never appears
  in check output, error messages or the log, and any error text that would
  echo it is redacted before it is reported. A url carrying user
  information (`https://user:pw@host`) is refused rather than sent.
- **Read-only is enough.** Every request is a `GET`; the documentation
  creates the token with the PVEAuditor role, which cannot change anything.

**What to do:** nothing unless you enable the module. When you do, give it a
dedicated, read-only token (PVEAuditor), prefer `token file` with permissions
limited to the agent's account, and keep `verify mode = peer` with `ca`
pointing at the cluster CA.
