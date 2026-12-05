#### About `check_proxmox`

`check_proxmox` is the "is the cluster there" check for Proxmox VE: it reads
`GET /api2/json/version` and `GET /api2/json/cluster/status` from the API
configured under `[/settings/proxmox]` and reports the version that answered,
whether the cluster is quorate and how many of its nodes are online.

| Situation                                   | Default result |
|---------------------------------------------|----------------|
| Cluster quorate, every node online          | OK             |
| A node offline (`nodes_offline > 0`)        | WARNING        |
| Cluster lost quorum (`quorate = 0`)         | CRITICAL       |
| A standalone node (no cluster configured)   | OK - it is trivially quorate, `cluster` reads `standalone` |
| API unreachable, token rejected, privilege missing | UNKNOWN, with what to fix |

Losing quorum is critical because a non-quorate cluster stops every write: no
guest can be started or changed. The answer comes from whichever node the
agent reached, so on an isolated node it is that node's view - which is the
problem worth knowing about. `nodes` and `nodes_online` are always emitted as
performance data; `nodes_offline` is emitted while a `warning` or `critical`
expression names it - which the default `warning` does, so replacing that
threshold with one that does not mention it drops `nodes_offline` from the
performance data.

#### Connecting: one-time setup on the Proxmox VE side

The agent authenticates with an API token and needs read access only. On any
node of the cluster, as root:

```
pveum user add nscp@pve --comment "NSClient++ monitoring"
pveum acl modify / --users nscp@pve --roles PVEAuditor
pveum user token add nscp@pve monitoring --privsep 0
```

The last command prints the token id (`nscp@pve!monitoring`, its
`full-tokenid`) and the secret (a UUID, shown only once). With
`--privsep 1` the token gets no permissions of its own until you grant them:
`pveum acl modify / --tokens 'nscp@pve!monitoring' --roles PVEAuditor`.

Then, on the agent:

```ini
[/modules]
CheckProxmox = enabled

[/settings/proxmox]
url = https://pve1.example.com:8006, https://pve2.example.com:8006
token id = nscp@pve!monitoring
token file = /etc/nsclient/pve-token
ca = /etc/nsclient/pve-root-ca.pem
```

`token file` holds the secret only (or put it in `token secret`, which the
agent redacts wherever settings are listed). The node certificates are signed
by the cluster's own CA, which the system trust store does not know: copy it
from any node (`/etc/pve/pve-root-ca.pem`, e.g.
`scp root@pve1:/etc/pve/pve-root-ca.pem /etc/nsclient/`) and point `ca` at it,
or leave `ca` alone if the nodes carry a publicly trusted (ACME) certificate.
Verification stays on (`verify mode = peer`) because the token crosses the
network; use the node names in `url` - a certificate is only valid for the
names and addresses it was issued for.

> These commands and paths follow the Proxmox VE documentation and have not
> yet been run against a real PVE 9 host as part of this module's tests:
> verify them on yours (in particular the role, the privilege separation
> default and the names in the node certificates).

On a PVE node the defaults already point at the node itself
(`url = https://localhost:8006`), and an empty `node` scopes the guest checks
to that node. An agent elsewhere lists every node it can use in `url`: they
are tried in order until one answers, and the next check starts at the node
that answered last, so a node that is down costs one `timeout`, not one per
check. Only a node that cannot be reached, answers 502/503/504, or stops part
way through its answer (nothing for `timeout` seconds, or the connection
closed before the whole body arrived) is skipped; a 401 or 403 is the
cluster's answer and is reported, not retried elsewhere, and so is a complete
answer that is not the JSON expected.

The server and the token are chosen by the operator, once, in the settings.
No command in this module takes a `url=`, `host=` or `token=` argument: a
caller who can run checks over REST (anyone holding `queries.execute`) must
not be able to point the agent - and the token it sends - at a server of their
choosing. `url` must be `https://`; the secret never appears in check output,
error text or the log.

| Situation                         | Result  | Message starts with                                                                   |
|-----------------------------------|---------|----------------------------------------------------------------------------------------|
| No token configured               | UNKNOWN | `No API token configured for Proxmox VE: set `token id` ...`                          |
| Every `url` unreachable           | UNKNOWN | `Failed to connect to ...`, each url with its reason; a certificate failure adds where the cluster CA is |
| Every `url` answers 502, 503 or 504 | UNKNOWN | `The Proxmox VE API at '...' is unavailable: ...` (one url) or `Every Proxmox VE API endpoint (<n> tried) is unavailable: ...` |
| Every `url` stops part way through its answer | UNKNOWN | `The Proxmox VE API at '...' did not answer in full: ...` (one url) or `No Proxmox VE API endpoint (<n> tried) answered in full: ...`, each url with how far it got (`HTTP response read timed out after 10s, 20 of 1000 body bytes received`, `Incomplete HTTP response: the connection closed after ...`) |
| Some unreachable, the rest 502/503/504 or cut short | UNKNOWN | `No Proxmox VE API endpoint (<n> tried) could serve the request: ...` |
| An answer larger than `max response size` | UNKNOWN | `The answer of the Proxmox VE API at '...' to GET <path> is larger than `max response size` under [/settings/proxmox] (<n> MB): raise it, ...` (the next url is not asked) |
| A complete answer that is not JSON | UNKNOWN | `Failed to parse the answer of the Proxmox VE API at '...' to GET <path>: ...` (the next url is not asked) |
| HTTP 401                          | UNKNOWN | `Proxmox VE API at '...' rejected the API token '<id>' ...`, naming the setting holding the secret |
| HTTP 403                          | UNKNOWN | `Proxmox VE API at '...' denied GET <path> (HTTP 403 <reason>): grant ...`            |
