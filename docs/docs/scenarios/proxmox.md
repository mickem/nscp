# Proxmox VE Monitoring

**Goal:** Monitor a Proxmox VE node or cluster from NSClient++ - does the API
answer, is the cluster quorate, are the nodes online and not out of memory or
disk, is the storage filling up, are the guests you care about running - using
the `CheckProxmox` module, which reads the Proxmox VE REST API over HTTPS with
a read-only API token and needs nothing installed on the hypervisor unless you
want it there.

!!! note "Experimental"
    `CheckProxmox` is new and marked experimental: the checks work, but
    option names, keywords and output may still change while they are being
    used against real clusters. Pin thresholds you rely on in your service
    definitions and read the release notes when upgrading.

    Every output on this page was captured from the agent running against
    the fake Proxmox VE API of the integration suite: a three-node test
    cluster called `prod` with PVE 9-shaped answers, served on
    `https://127.0.0.1:41813`. Against a real cluster only the address, the
    names and the numbers differ.

---

## Two ways to run it

The module only ever talks to the API, so where the agent runs is up to you:

* **From an agent you already have.** Any NSClient++ on Linux or Windows that
  can reach port 8006 of the nodes can watch the whole cluster. Nothing is
  installed on the hypervisor, which makes this the way to try the module out.
  List several nodes in `url` and the agent fails over between them.
* **On each Proxmox VE node.** Install the Debian 13 amd64 package
  (`NSCP-<version>-debian-trixie-amd64.deb`, see the
  [package matrix](https://github.com/mickem/nscp#which-package-to-download))
  on every node. Each agent talks to its own node's API on `localhost` and,
  by default, checks only its own node's guests, so an alert lands on the host
  that has the problem. The same agent then watches the node's own CPU,
  memory, disks and services with the usual modules (see
  [Linux Server Health](linux-server-health.md)).

```
sudo apt install ./NSCP-<version>-debian-trixie-amd64.deb
```

Both need the module enabled:

```ini
[/modules]
CheckProxmox = enabled
NRPEServer   = enabled   ; or WEBServer, whichever your monitoring server uses
```

Or from the command line:

```
nscp settings --activate-module CheckProxmox
```

---

## Quick path on a node: `nscp-proxmox-setup`

On a Proxmox VE node with the Linux package installed, the first-time setup
of steps 1 and 2 below can be done in one go. As root:

```
nscp-proxmox-setup --dry-run   # print what it would do, change nothing
nscp-proxmox-setup
systemctl restart nsclient
nscp client --module CheckProxmox --boot --query check_proxmox
```

The helper (`/usr/sbin/nscp-proxmox-setup`, shipped with the `.deb` and
`.rpm` packages) runs the commands of steps 1 and 2 and grants nothing
beyond them: the user `nscp@pve` with PVEAuditor on `/`, a new `--privsep 0`
token, the secret in `/etc/nsclient/pve-token` (`root:nsclient`, `0640`), a
CA to verify the API with, and `[/settings/proxmox]` with that `url`, `ca`
and `verify mode = peer`. The secret is never printed and never passed on a
command line.

Which `url` and `ca` depends on the certificate the node's pveproxy serves:

| Node certificate                                                    | `url`                                    | `ca`                                                                 |
|---------------------------------------------------------------------|------------------------------------------|----------------------------------------------------------------------|
| The one Proxmox VE generated (no `/etc/pve/local/pveproxy-ssl.pem`) | `https://localhost:8006`                 | a copy of the cluster CA, `/etc/nsclient/pve-root-ca.pem`            |
| A custom one, e.g. ACME (`/etc/pve/local/pveproxy-ssl.pem` exists)  | `https://<name on the certificate>:8006` | the system CA bundle, `/etc/ssl/certs/ca-certificates.crt`, in place |

For a custom certificate the name is a DNS name it carries (one starting
with the node's short host name first), else its subject CN; a wildcard
names no host, so with only wildcards the helper stops and asks for `--url`.
Either way, before it creates anything, it checks that the `url` verifies
against that CA, as the agent will:

```
openssl s_client -connect <host>:<port> -CAfile <ca> -verify_hostname <host> -verify_return_error </dev/null
```

(`-verify_ip` for an address). When it does not, the helper stops, changes
nothing, and prints the subject and issuer of the certificate served, so
the token is not created for an agent that cannot connect. `--dry-run` runs
the same check.

| Option              | Default                        | What it does                                                                                                                                                         |
|---------------------|--------------------------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `--user USER@REALM` | `nscp@pve`                     | The PVE user to create, or to reuse with its other permissions as they are.                                                                                          |
| `--token NAME`      | `monitoring-<short host name>` | The token to create. One that already exists stops the run.                                                                                                          |
| `--url URL`         | as in the table above          | The API the agent calls, in either certificate case; its host must be a name the certificate carries. One https url.                                                 |
| `--ca FILE`         | as in the table above          | The CA bundle to verify with, written as `ca` and used in place, not copied: the `nsclient` account must be able to read it. For a certificate from a private CA. |
| `--node NODES`      | left as it is                  | Sets `node`.                                                                                                                                                         |
| `--dry-run`         |                                | Prints what it would do and runs the certificate check; changes nothing.                                                                                             |

The token is named `monitoring-<short host name>` by default, one per node:
tokens are cluster-wide, and a name shared between nodes can only hold one
secret.

It only ever creates a token. Proxmox VE shows a secret once, so when the
token already exists the helper stops before changing anything and prints
the command that removes it. To take the setup away again, as root:

```
pveum user token remove nscp@pve monitoring-<short host name>
rm -f /etc/nsclient/pve-token /etc/nsclient/pve-root-ca.pem
nscp settings --path /modules --key CheckProxmox --set disabled
systemctl restart nsclient
```

!!! note
    The helper's test suite runs it against stand-in `pveum`, `pvesh` and
    `openssl` commands. An earlier version has been run on a real Proxmox
    VE 9.3.1 node: reusing the user, the ACL, creating the token and
    storing its secret, and the settings worked there. That node served a
    custom certificate, which that version did not handle (it wrote
    `localhost` and the cluster CA); the certificate handling described
    above - either case, and the check before the token is created - has
    not been run on a real node yet. Use `--dry-run` first: it shows the
    `url` and `ca` it would write and runs the certificate check.

---

## Step 1 - A read-only API token and the cluster CA

The agent authenticates with an API token and only ever sends `GET`s. On any
node of the cluster, as root:

```
pveum user add nscp@pve --comment "NSClient++ monitoring"
pveum acl modify / --users nscp@pve --roles PVEAuditor
pveum user token add nscp@pve monitoring --privsep 0
```

The last command prints the token id (`nscp@pve!monitoring`, its
`full-tokenid`) and the secret, a UUID shown only once. With `--privsep 1`
the token has no permissions of its own until you grant them:
`pveum acl modify / --tokens 'nscp@pve!monitoring' --roles PVEAuditor`.

The node certificates are signed by the cluster's own CA, which the system
trust store does not know. Copy it to the agent (on a node, copy it locally):

```
scp root@pve1:/etc/pve/pve-root-ca.pem /etc/nsclient/
```

Leave `ca` out only if the nodes carry a publicly trusted (ACME)
certificate: left out, it is the system CA bundle
(`/etc/ssl/certs/ca-certificates.crt` on Debian and Proxmox VE). Do not set
it empty - an empty `ca` trusts nothing, and every connection fails
verification.

Keep the secret in a file only the agent can read. The packaged service runs
as the `nsclient` user:

```
printf '%s' '<the secret>' > /etc/nsclient/pve-token
chown root:nsclient /etc/nsclient/pve-token
chmod 640 /etc/nsclient/pve-token
```

`token file` is read on every call, so replacing the file when the secret is
rotated needs no reload; surrounding whitespace is ignored. `token secret`
holds it inline instead (it is registered as a password and redacted
wherever settings are listed).

---

## Step 2 - Point the agent at the API

### From an agent elsewhere

```ini
[/settings/proxmox]
url = https://pve1.example.com:8006, https://pve2.example.com:8006, https://pve3.example.com:8006
token id = nscp@pve!monitoring
token file = /etc/nsclient/pve-token
ca = /etc/nsclient/pve-root-ca.pem
```

Every node serves the whole cluster's API, so the urls are tried in order
until one answers, and the next check starts at the node that answered last:
a node that is down costs one `timeout` (default 10 seconds per network step),
not one per check. Only a node that cannot be reached, answers 502, 503 or
504, or stops part way through an answer (silent for `timeout` seconds, or
the connection dropped before the whole body arrived) is skipped; a 401 or
403 is the cluster's answer and is reported, not retried on the next node. Use the node names the certificates were issued
for, not addresses they do not carry. `url` must be `https://`; the port
defaults to 8006.

With `node` empty, an agent that is not on a node of the cluster looks at
every node's guests and storage.

### On each node

```ini
[/settings/proxmox]
token id = nscp@pve!monitoring
token file = /etc/nsclient/pve-token
ca = /etc/nsclient/pve-root-ca.pem
```

`url` defaults to `https://localhost:8006`, and an empty `node` resolves to
this host when its short host name is one of the cluster's nodes, so the
node, storage and guest checks cover the node the agent runs on.

### Choosing the nodes: `node`

| `node`          | Nodes the node, storage and guest checks look at |
|-----------------|--------------------------------------------------|
| empty (default) | This host when the agent runs on a node of the cluster, otherwise every node |
| `*`             | Every node                                       |
| `pve1, pve2`    | Those nodes; a name the cluster does not know is UNKNOWN |

`check_proxmox` always reports on the whole cluster: quorum and nodes online
are the cluster's, whichever node the agent sits on.
The server, the token and the scope are chosen here, by the operator: no
command takes a `url=`, `host=` or `token=` argument, so a caller who may run
checks over REST cannot point the agent, and its token, somewhere else:

```
check_proxmox url=https://evil.example.com
Invalid command line: unrecognised option 'url=https://evil.example.com'
```

---

## Step 3 - The checks

The commands below are typed as in `nscp test`; the outputs were captured
with `nscp client --module CheckProxmox --boot --query <command>`, which
prints an UNKNOWN without the status word in front.

### Is the cluster there: `check_proxmox`

```
check_proxmox
OK: Proxmox VE 9.0.3 at https://127.0.0.1:41813: cluster prod quorate, 3/3 nodes online|'prod nodes'=3 'prod nodes offline'=0;0 'prod nodes online'=3
```

A node that is offline is a warning, a cluster without quorum is critical
(no guest can be started or changed until it is back):

```
check_proxmox
WARNING: Proxmox VE 9.0.3 at https://127.0.0.1:41813: cluster prod quorate, 2/3 nodes online|'prod nodes'=3 'prod nodes offline'=1;0 'prod nodes online'=2
```

```
check_proxmox
CRITICAL: Proxmox VE 9.0.3 at https://127.0.0.1:41813: cluster prod NOT quorate, 2/3 nodes online|'prod nodes'=3 'prod nodes offline'=1;0 'prod nodes online'=2
```

### Nodes: `check_proxmox_nodes`

One row per node. The defaults warn at more than 90% memory or 80% root file
system, and are critical for an offline node or a root file system over 90%:

```
check_proxmox_nodes
WARNING: pve2: online, memory 92.1875%, root fs 30%|'pve1 cpu'=4.12% 'pve1 disk'=12000000000B 'pve1 disk pct'=12%;80;90 'pve1 memory'=21474836480B 'pve1 memory pct'=31.25%;90 'pve2 cpu'=35.18% 'pve2 disk'=30000000000B 'pve2 disk pct'=30%;80;90 'pve2 memory'=63350767616B 'pve2 memory pct'=92.1875%;90 'pve3 cpu'=1% 'pve3 disk'=10000000000B 'pve3 disk pct'=10%;80;90 'pve3 memory'=8589934592B 'pve3 memory pct'=12.5%;90
```

### Storage: `check_proxmox_storage`

One row per storage: a node-local storage once per node (`pve2/local`), a
shared one (Ceph, NFS, ...) once however many nodes see it. The defaults warn
at more than 80% used or a storage that is not available, and are critical
over 90%:

```
check_proxmox_storage
WARNING: pve2/local: available, 85% used|'ceph-vm used'=4000000000000B 'ceph-vm used pct'=40%;80;90 'pve1/local used'=20000000000B 'pve1/local used pct'=20%;80;90 'pve2/local used'=85000000000B 'pve2/local used pct'=85%;80;90 'pve3/local used'=20000000000B 'pve3/local used pct'=20%;80;90
```

With `node = pve1, pve2` the storage of `pve3` drops out and the shared
storage stays:

```
check_proxmox_storage
WARNING: pve2/local: available, 85% used|'ceph-vm used'=4000000000000B 'ceph-vm used pct'=40%;80;90 'pve1/local used'=20000000000B 'pve1/local used pct'=20%;80;90 'pve2/local used'=85000000000B 'pve2/local used pct'=85%;80;90
```

### Guests: `check_proxmox_vms`

One row per VM and container on the nodes in scope; templates are left out.
The defaults only flag what is wrong whatever you intended: a guest whose
node is offline (`unknown`) or that the HA manager is fencing or recovering
is a warning, a guest the HA manager gave up on (`error`) is critical. **A
stopped guest is not an alert** - plenty are stopped on purpose - unless you
name it in `vm=` (next section). In the test cluster `legacy` sits on an
offline node and `mail` is a stopped container managed by HA, which HA
reports as `error`:

```
check_proxmox_vms
CRITICAL: mail: stopped, legacy: unknown|'web01 cpu'=25.12% 'web01 memory'=4294967296B 'db01 cpu'=0% 'db01 memory'=0B 'files cpu'=3.12% 'files memory'=1073741824B 'dns cpu'=0.20999% 'dns memory'=104857600B 'mail cpu'=0% 'mail memory'=0B
```

`db01` is stopped too and not reported. `legacy` has no performance data:
its node is offline, so nothing was measured, and a stopped guest's real 0 is
not faked for it. A lock (a nightly backup locks every
guest) is not flagged either; `warning=lock != ''` adds it. The
[reference](../reference/check/CheckProxmox.md) lists the defaults, every
keyword and the reasoning behind them.

With `node = pve2` the agent checks only that node's guests:

```
check_proxmox_vms
CRITICAL: mail: stopped|'dns cpu'=0.20999% 'dns memory'=104857600B 'mail cpu'=0% 'mail memory'=0B
```

---

## Guests that must run: `vm=`

`vm=` names a guest, by name or VMID, that must exist and run. It is
repeatable, only the named guests take part, and they are looked up across
the whole cluster whatever `node` says, so a guest that was migrated is still
found:

```
check_proxmox_vms vm=web01 vm=dns
OK: All 2 guest(s) are ok|'web01 cpu'=25.12% 'web01 memory'=4294967296B 'dns cpu'=0.20999% 'dns memory'=104857600B
```

A named guest that is not running is critical, and so is a name the API does
not return:

```
check_proxmox_vms vm=web01 vm=ghost vm=db01
CRITICAL: db01: stopped, ghost: missing|'web01 cpu'=25.12% 'web01 memory'=4294967296B 'db01 cpu'=0% 'db01 memory'=0B
```

A guest the token may not see is not returned by the API at all, so it shows
up as `missing`: grant the role on `/` as in step 1.

A `filter` of your own applies to the named guests too. A named guest that
it drops cannot be reported on, so the check is UNKNOWN rather than green:

```
check_proxmox_vms vm=dns "filter=node = 'pve1'"
The filter excludes a guest named in vm= (dns), so the check cannot report on it: widen `filter` or drop the name from vm=
```

Keep `required = 1` in the filter to let the named guests through:

```
check_proxmox_vms vm=dns "filter=node = 'pve1' or required = 1"
OK: All 1 guest(s) are ok|'dns cpu'=0.20999% 'dns memory'=104857600B
```

---

## Inventory: fact sets

The module also produces three [fact sets](../concepts/facts.md#proxmox-proxmoxvms-and-proxmoxcontainers),
off until you turn them on:

```ini
[/settings/proxmox/facts]
proxmox            = true   ; version, release, cluster name, nodes in scope
proxmox.vms        = true   ; one record per QEMU VM on the nodes in scope
proxmox.containers = true   ; one record per LXC container
```

They are inventory, not monitoring: sizes, tags, pool and the HA flag, never
state, load or uptime. A record's `id` is the name `check_proxmox_vms` uses,
so a fact and a check line up. Templates are included. An excerpt of the
`proxmox` set from `/api/v2/facts` (the containers, the node list and four of
the five VMs left out):

```
  "cluster": "prod",
  "clustered": true,
  "release": "9.0",
  "version": "9.0.3",
  "vms": [
    {
      "disk_bytes": 34359738368,
      "ha_managed": true,
      "id": "web01",
      "memory_bytes": 8589934592,
      "name": "web01",
      "node": "pve1",
      "pool": "production",
      "smbios_uuid": "3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7d",
      "tags": [
        "prod",
        "web"
      ],
      "template": false,
      "vcpus": 4,
      "vmid": 100
    },
```

With a fleet server configured the sets are sent to it like every other
enabled set, guest names, tags and SMBIOS UUIDs included. See
[Host Facts](../concepts/facts.md) for when facts are collected and how to
read them.

### Which agent is which VM: `smbios_uuid`

When NSClient++ also runs inside the guests, `smbios_uuid` is what joins the
two: the VM record carries the `uuid` of the VM's `smbios1` setting, and the
agent in the guest reports the same string as `hardware.smbios_uuid` (turn on
`hardware` under `[/settings/system/unix/facts]` or
`[/settings/system/windows/facts]` there; on Linux the agent must run as root
to read it). Both are lower case; join on the string.

The UUID is only in each VM's configuration, so it costs one
`GET /nodes/{node}/qemu/{vmid}/config` per VM - the PVEAuditor role already
allows it (`VM.Audit`). The module reads at most 32 of them a facts round and
each VM once a day, so the first rounds on a large cluster fill the key in
gradually; a manual refresh reads them again. **Containers have no key**: an
LXC container sees the node's SMBIOS, not one of its own, so neither
`proxmox.containers` nor the agent inside a container reports one. Two VMs
that share a UUID (a backup restored as a new VMID without *unique*) get none,
and the set says which under `errors`. The details are in
[Joining a guest to its virtual machine](../concepts/facts.md#joining-a-guest-to-its-virtual-machine).

To compare the two sides by hand for one VM:

```
# on the node
qm config 104 | grep smbios1
# in a Linux guest (as root)
cat /sys/class/dmi/id/product_uuid
# in a Windows guest
(Get-CimInstance Win32_ComputerSystemProduct).UUID
```

---

## Discovery

On a Proxmox VE node, `nscp discovery --suggest` recognises the node by its
`pveproxy`, `pvedaemon` or `pve-cluster` service, or the `pve-manager`
package, and suggests `CheckProxmox` with its four checks; `nscp discovery
--enable-suggested` enables it. The token and the CA still have to be set up
as above, by hand or with `nscp-proxmox-setup`.

Once the module is configured it answers two probes, `proxmox.vms` and
`proxmox.storages`, with what the token sees on the nodes in scope. The ids
are what the checks call `vm` and the storage rows, ready to paste into
`vm=` or a filter:

```
nscp discovery --run proxmox.vms
Probe: proxmox.vms (CheckProxmox)
Records: 7
  - web01
      vmid: 100
      type: qemu
      node: pve1
      status: running
      template: false
  - db01
      vmid: 101
      type: qemu
      node: pve1
      status: stopped
      template: false
```

(the excerpt shows two of the seven records)

```
nscp discovery --run proxmox.storages
Probe: proxmox.storages (CheckProxmox)
Records: 4
  - ceph-vm
      storage: ceph-vm
      type: rbd
      content: images,rootdir
      shared: true
      node: pve1,pve2,pve3
      status: available
  - pve1/local
      storage: local
      type: dir
      content: iso,vztmpl,backup
      shared: false
      node: pve1
      status: available
```

The same probes are on the REST API and in the web UI; see
[Discovery](../api/rest/discovery.md).

---

## Metrics

The metrics are off until you switch them on:

```ini
[/settings/proxmox]
metrics = true
```

The module then walks the API in the background every `metrics interval`
seconds (default 60, at least 10), for as long as the agent runs, and
publishes the cluster, each node, each guest and each storage to the
agent's metrics consumers: the web server's `/api/v2/metrics` and
`/api/v2/openmetrics`, the web UI, or a metrics client such as Graphite.
The agent gathers every module's metrics whether or not anything reads
them, so leave `metrics` off on an agent nobody scrapes. An excerpt of `/api/v2/openmetrics` (the `# HELP`,
`# TYPE` and `# UNIT` lines and most series left out):

```
proxmox_cluster_quorate 1
proxmox_cluster_guests{type="qemu"} 4
proxmox_cluster_guests{type="lxc"} 2
proxmox_node_cpu_percent{node="pve2"} 35.18
proxmox_node_memory_used_bytes{node="pve2"} 63350767616
proxmox_guest_running{vmid="100",name="web01",node="pve1",type="qemu"} 1
proxmox_guest_running{vmid="101",name="db01",node="pve1",type="qemu"} 0
proxmox_guest_info{vmid="300",name="legacy",node="pve3",type="qemu",state="unknown"} 1
proxmox_storage_used_bytes{storage="ceph-vm"} 4000000000000
proxmox_storage_used_bytes{storage="local",node="pve2"} 85000000000
proxmox_up 1
proxmox_last_success_age_seconds 3
```

`proxmox_up` says whether the last walk succeeded within the last three
intervals. When walks fail, or stop finishing at all, the last good one is
published for at most three intervals, then only `proxmox_up` (0) and
`proxmox_last_success_age_seconds`, so a dashboard goes blank rather than
flat and an alert on `proxmox_up == 0` fires. A guest on an offline node (`legacy` above) keeps its state but
gets no usage series. The
[reference](../reference/check/CheckProxmox.md#metrics) lists every metric
and its labels; [Prometheus Scraping](prometheus.md) sets up the scrape user
(the bundled `metrics` role) and the Prometheus side. The metrics carry guest
names as label values, so whoever may read them sees the inventory.

---

## Wiring it to your monitoring server

The checks are ordinary commands: schedule them from the monitoring server
over [NRPE](nrpe.md) or the [Icinga 2 agent](icinga-agent.md), or have the
agent push them with [NSCA/NRDP](passive-monitoring-nsca.md) or to the
[Icinga 2 API](passive-monitoring-icinga.md). The
[Kubernetes scenario](kubernetes.md#nagios-icinga-service-definitions) shows
service definitions for a cluster watched from one agent; the Proxmox VE
commands fit the same pattern. Arguments with spaces and quotes (filters,
thresholds) need `allow arguments` and `allow nasty characters` over NRPE, or
an alias in `[/settings/external scripts/alias]` called without arguments.

---

## Troubleshooting

Every failure to read the API is UNKNOWN, with what to fix. The token secret
never appears in the output or the log.

**No token configured.** Nothing is contacted:

```
check_proxmox
No API token configured for Proxmox VE: set `token id` (user@realm!tokenid) and `token secret` (or `token file`) under [/settings/proxmox]
```

**HTTP 401: the token is wrong.** The token id or secret is wrong, or the
token was removed or has expired:

```
check_proxmox
Proxmox VE API at 'https://127.0.0.1:41813' rejected the API token 'nscp@pve!monitoring' (HTTP 401 invalid token value! for GET /version): the token id or secret is wrong, or the token was removed or has expired - check `token id` and `token secret` under [/settings/proxmox]
```

**HTTP 403: the token may not read this.** The token authenticated but lacks
the privilege; the message names the path and the role to grant:

```
check_proxmox
Proxmox VE API at 'https://127.0.0.1:41813' denied GET /cluster/status (HTTP 403 Permission check failed (/, Sys.Audit)): grant the API token 'nscp@pve!monitoring' read access, e.g. the PVEAuditor role on / (`pveum acl modify / --users nscp@pve --roles PVEAuditor`; a token created with privilege separation needs the role itself: `--tokens 'nscp@pve!monitoring'`)
```

The reasons after the status code (`invalid token value!`,
`Permission check failed ...`) are the ones the test server sends; a real
pveproxy words its own.

**Certificate verification fails.** The agent does not trust the node
certificate, so the token is never sent. Point `ca` at the CA that signed
it (the cluster CA, step 1, for the certificate Proxmox VE generates; the
system CA bundle for a publicly trusted, ACME one) and use a name the
certificate was issued for in `url`; a custom certificate does not carry
`localhost`:

```
check_proxmox
Failed to connect to the Proxmox VE API at 'https://127.0.0.1:41813': https://127.0.0.1:41813: Failed to connect to 127.0.0.1:41813: certificate verify failed (SSL routines) - the certificate must be signed by a CA in `ca` under [/settings/proxmox] and carry the host name in `url`: point `ca` at the cluster CA (/etc/pve/pve-root-ca.pem on any node) for the certificate Proxmox VE generates, or the system CA bundle (/etc/ssl/certs/ca-certificates.crt on Debian) for a publicly trusted (ACME) one, and use a name the certificate was issued for in `url` (a custom certificate does not carry localhost)
```

With `ca` set empty the message says that instead: an empty `ca` trusts no
certificate at all.

`verify mode = none` turns verification off and is honoured, but the token
is then sent to whoever answers; the agent logs a warning naming those urls.

**A node is down.** With `url = https://127.0.0.1:1, https://127.0.0.1:41813`
the first node does not answer and the second does; the check is as usual:

```
check_proxmox
OK: Proxmox VE 9.0.3 at https://127.0.0.1:41813: cluster prod quorate, 3/3 nodes online|'prod nodes'=3 'prod nodes offline'=0;0 'prod nodes online'=3
```

When none answers, each url is named with its reason:

```
check_proxmox
Failed to connect to any Proxmox VE API endpoint (2 tried): https://127.0.0.1:1: Failed to connect to 127.0.0.1:1: Connection refused; https://127.0.0.1:2: Failed to connect to 127.0.0.1:2: Connection refused
```

A node that answers 502, 503 or 504 (pveproxy is up but cannot serve the
request) is skipped the same way:

```
check_proxmox
The Proxmox VE API at 'https://127.0.0.1:41813' is unavailable: https://127.0.0.1:41813: HTTP 503 Service Unavailable
```

```
check_proxmox
No Proxmox VE API endpoint (2 tried) could serve the request: https://127.0.0.1:1: Failed to connect to 127.0.0.1:1: Connection refused; https://127.0.0.1:41813: HTTP 503 Service Unavailable
```

**A typo in `node`.** A name the cluster does not know is refused rather than
turned into an empty, green check:

```
check_proxmox_vms
Invalid `node` under [/settings/proxmox]: 'pve9' is not a node of this cluster (nodes: pve1, pve2, pve3). Leave it empty for this host (or every node when the agent is not on one), or use * for every node
```

**A plain `http://` url.** Refused before anything is sent:

```
check_proxmox
Invalid `url` under [/settings/proxmox]: 'http://127.0.0.1:41813' is not https: the Proxmox VE API is served over https only, and the API token must not be sent in cleartext
```

---

## Next steps

- [CheckProxmox reference](../reference/check/CheckProxmox.md) - every option, keyword and metric of the module.
- [Host Facts](../concepts/facts.md) - how fact sets are collected, read and sent to a fleet server.
- [Discovery](../api/rest/discovery.md) - the probes and suggestions over REST and on the command line.
- [Prometheus Scraping](prometheus.md) - scrape the `proxmox_*` metrics.
- [Active Monitoring with NRPE](nrpe.md) - how the monitoring server polls the agent.
