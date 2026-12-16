---
title: "CheckProxmox stores a Proxmox VE API token and sends it to the configured urls"
fixed_in: 0.29.0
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
- **Facts and discovery use the same settings.** The `proxmox` fact sets
  and the `proxmox.vms` / `proxmox.storages` discovery probes take no
  arguments: they reach the configured urls with the configured token and
  scope, and report failures with the same redacted messages as the checks.
  Running a probe needs the `discovery.run` privilege, and it shows its
  caller the guest names, VMIDs, nodes and storage the token can see.
- **Facts leave the host when a fleet server is configured.** The fact sets
  are off by default. Switched on under `[/settings/proxmox/facts]`, they
  put the Proxmox VE version, the cluster name and node names, and an
  inventory of the guests on the nodes in scope (names, VMIDs, nodes,
  allocated vCPUs, memory and disk, tags, pools, template and HA flags) in
  the host's facts document, which `/api/v2/facts` serves to callers with
  `facts.get` and the agent sends to the fleet server when one is
  configured. The token, the urls and the guests' state are never in it.

- **The metrics carry guest names.** With `metrics = true` under
  `[/settings/proxmox]` (off by default), the module walks the API in the
  background with the configured settings for as long as the agent runs,
  and publishes, to the web server's `/api/v2/metrics` and
  `/api/v2/openmetrics` and to any metrics client such as Graphite, the
  cluster name, the node names, the storage names and, for each guest on the nodes in scope, its VMID,
  name and node as label values, with its state and usage. Whoever may read
  the metrics (`metrics.list`, `openmetrics.list`, or the bundled `metrics`
  role a Prometheus scrape uses) sees that inventory. The token, the urls and tags or pools are never
  in them.
- **The setup helper creates the credential and writes it to disk.** The
  Linux packages ship `/usr/sbin/nscp-proxmox-setup`, which an operator runs
  as root on a Proxmox VE node. It creates a PVE user with the PVEAuditor
  role on `/` and an API token without privilege separation - the same
  grants the manual steps give, nothing wider; a user that already exists is
  reused with whatever other permissions it has. The secret is read from
  `pveum`'s output through a pipe, written with the shell's built-in
  `printf` to a temporary file created `0600` beside the target, then made
  `root:nsclient` `0640` and renamed to `/etc/nsclient/pve-token`. It is
  never printed, never an argument of any program (`ps` does not show it),
  and never in `nsclient.ini`, which only names the file. It only creates a
  token: one that already exists is never replaced or removed, and a new
  one whose secret could not be stored is removed again. It is not
  reachable from a check or over REST: it is installed in `/usr/sbin`, not
  in the scripts folder.

**What to do:** nothing unless you enable the module. When you do, give it a
dedicated, read-only token (PVEAuditor), prefer `token file` with permissions
limited to the agent's account, and keep `verify mode = peer` with `ca`
pointing at the CA that signed the node certificates (the cluster CA, or the
system CA bundle for a publicly trusted one; an empty `ca` trusts nothing).
Turn on the `proxmox` fact sets only where the guest inventory may go to the
fleet server.
