# Central management with NSClient Fleet

**Goal:** run an [NSClient Fleet](https://github.com/mickem/nsclient-fleet-server) server as
a container, enroll NSClient++ agents against it, and manage their configuration centrally
instead of editing `nsclient.ini` on every machine.

This is the whole round trip in one page: the server, the trust between the two, the
enrollment, and what actually changes on an agent afterwards.

---

## What you get

The fleet server is a control plane for NSClient++ installations. Agents pull from it;
it never pushes.

```
      operator's browser                      NSClient++ agent
              │                                      │
              │ HTTPS                                │ mTLS, ALPN nsclient-fleet/1
              ▼                                      ▼
      ┌───────────────────────────────────────────────────┐
      │  fleet server  (one container, one port)          │
      │    groups → bundles → desired state per host      │
      └───────────────────────────────────────────────────┘
```

An enrolled agent polls for its desired configuration, downloads the bundles assigned to
it, renders them into a `fleet.ini` that its own `nsclient.ini` includes, and reports back.
There is no module to enable and no inbound port to open on the agent.

<!-- @formatter:off -->
!!! note "Two separate products"
    NSClient++ is the agent; NSClient Fleet is the server, and lives in
    [its own repository](https://github.com/mickem/nsclient-fleet-server). This page covers
    the agent side in full and the server side as far as you need it to get going — for
    production deployment of the server (backups, sizing, Let's Encrypt, multi-tenant) see
    that repository's `docs/`.
<!-- @formatter:on -->

---

## Step 1 — Run the fleet server

One container. The database, the web UI and TLS termination are all inside the binary, so
there is nothing else to stand up.

```bash
MASTER_KEY=$(openssl rand -base64 32)

docker run -d --name nsclient-fleet --restart unless-stopped \
  -e MASTER_KEY="$MASTER_KEY" \
  -e BASE_URL="https://fleet.example.internal:8443" \
  -e LISTEN_HTTPS=0.0.0.0:8443 \
  -e ON_PREM=true \
  -e ON_PREM_ADMIN_EMAIL=admin@example.internal \
  -e ON_PREM_ADMIN_PASSWORD='a strong password' \
  -v fleet-data:/data \
  -p 8443:8443 \
  ghcr.io/mickem/nsclient-fleet:latest
```

<!-- @formatter:off -->
!!! danger "Two things here cannot be recovered"
    **`MASTER_KEY`** encrypts the tenant CA in the database. Start the server with a
    different one and everything it protects is unreadable — store it in a password
    manager now, not later, and not only inside `fleet-data`.

    **`fleet-data`** holds `mtls-server.key`, the certificate every enrolled agent pins.
    Lose the volume and every agent is stranded: renewal itself needs a working mTLS
    session, so they cannot recover on their own and must be re-enrolled by hand.
<!-- @formatter:on -->

`BASE_URL` is the address **agents** will dial, and its hostname ends up inside the
certificate they pin — so it has to be the name they can resolve, not `localhost`. Getting
it wrong is cheap to fix now and expensive after the first host enrolls.

Check it came up:

```bash
docker logs nsclient-fleet | tail -5
curl -k https://fleet.example.internal:8443/healthz    # → OK
```

Then open `https://fleet.example.internal:8443/` and sign in with the address and password
you passed. Your browser will warn about the certificate — by default the server issues
itself a self-signed one. That warning is also the subject of the next step, which matters
for a reason that has nothing to do with browsers.

## Step 2 — Give the agents something to trust

This is the step that catches people, so it gets its own section.

**Enrollment is the one call an agent makes over ordinary HTTPS.** Everything afterwards is
mTLS against a certificate the agent pinned during enrollment, but that first call has to
verify the server the normal way — against the machine's own CA bundle
(`/etc/ssl/certs/ca-certificates.crt` on Debian, the Windows ROOT store). A self-signed
certificate is not in there, so enrollment fails:

```
Enrolling with https://fleet.example.internal:8443...
Enrollment failed: Failed to contact https://fleet.example.internal:8443/enroll/v1:
  Failed to connect to fleet.example.internal:8443: certificate verify failed (SSL routines)
```

That is the error, verbatim, and it is not about the token.

Take the server's certificate out of the container and hand it to the agents as a trust
anchor:

```bash
docker cp nsclient-fleet:/data/web-server.crt ./fleet-ca.pem
openssl x509 -in fleet-ca.pem -noout -subject -ext subjectAltName
```

Copy that one file to each machine you are going to enroll — it is a public certificate,
so it needs no special handling in transit. Then pass it as `--ca`:

```bash
sudo install -D -m 0644 fleet-ca.pem /etc/nsclient/security/fleet-ca.pem
sudo nscp enroll --server https://fleet.example.internal:8443 \
                 --token <bootstrap-token> \
                 --ca /etc/nsclient/security/fleet-ca.pem
```

If the fleet server uses a certificate from your own internal CA, or from Let's Encrypt,
this step disappears: point `--ca` at your CA bundle, or drop the flag entirely for a
publicly trusted certificate.

<!-- @formatter:off -->
!!! warning "The lab shortcut, and why `--insecure` alone is not it"
    `--insecure` on its own does **not** skip verification over `https://` — the CA still
    defaults to the platform bundle and you get exactly the same failure. Turning
    verification off takes both flags:

    ```bash
    sudo nscp enroll --server https://fleet.example.internal:8443 \
                     --token <token> --verify none --insecure
    ```

    Only on a network you trust. The enrollment response carries the certificate this agent
    pins from then on *and* the key it trusts for executable bundles, so an unverified
    enrollment hands both to whoever answered — and pinning then keeps working perfectly,
    against the wrong server. The command warns when you do this.
<!-- @formatter:on -->

## Step 3 — Add the host on the server

In the UI: **Hosts → Add host**. You get back an install command carrying a one-time
bootstrap token, valid for an hour:

```
nscp enroll --server https://fleet.example.internal:8443 --token eyJ0eXAiOiJKV1Qi…
```

Or over the API, with an API key from **API keys**:

```bash
curl -sS -X POST -H "Authorization: Bearer nsk_…" \
  https://fleet.example.internal:8443/api/hosts
```

The host appears immediately as **awaiting enrollment** and stays there until an agent
uses the token.

<!-- @formatter:off -->
!!! note "The token is one-time and is burned on first use"
    A second attempt with the same token is refused:

    ```
    Enrollment failed: Enrollment rejected (401): the bootstrap token is invalid,
    expired or already used - generate a new install command on the fleet server
    ```

    Note *which* failures burn it. A TLS failure (Step 2) happens before the token is ever
    sent, so that token is still good — fix the `--ca` and run the same command again.
<!-- @formatter:on -->

## Step 4 — Enroll the agent

NSClient++ must already be installed — see [Installation](installing.md).

=== "Linux"

    ```bash
    sudo nscp enroll --server https://fleet.example.internal:8443 \
                     --token <bootstrap-token> \
                     --ca /etc/nsclient/security/fleet-ca.pem
    sudo systemctl restart nsclient
    ```

    Run it as root: enrollment writes the identity and then hands ownership to the
    unprivileged service account. If it cannot, it says so and prints the `chown` to run —
    skipping that leaves a healthy-looking agent that never appears in the fleet.

=== "Windows"

    At install time, as MSI properties:

    ```
    msiexec /qn /i NSCP-<version>-x64.msi ^
      FLEET_SERVER=https://fleet.example.internal:8443 ^
      FLEET_TOKEN=<bootstrap-token> ^
      FLEET_CA=C:\path\to\fleet-ca.pem
    ```

    Or afterwards, from an elevated prompt:

    ```
    nscp enroll --server https://fleet.example.internal:8443 --token <bootstrap-token> --ca C:\path\to\fleet-ca.pem
    ```

    See [Enrolling with a fleet server](installing.md#enrolling-with-a-fleet-server) for
    the MSI properties in full, including what happens on upgrade and uninstall.

A successful enrollment says so and tells you where it put things:

```
Enrolling with https://fleet.example.internal:8443...
Enrollment successful.
  Identity stored in: /var/lib/nsclient/security/agent-state.json
  Agent API (mTLS):   https://fleet.example.internal:8443
  Fleet configuration sync starts on the next service start.
```

### What enrollment changed

Two things, and nothing else:

| | |
| --- | --- |
| `/var/lib/nsclient/security/agent-state.json` | This host's private key, its issued client certificate, the server certificate it now pins, and the key that authorises bundles |
| `[/includes] fleet = ${fleet-folder}/fleet.ini` in `nsclient.ini` | The one line that makes the agent read what the server sends it |

The include is written as the `${fleet-folder}` token rather than a resolved path, so it
follows the [file layout](../concepts/file-layout.md) rather than pinning it. No module is
enabled: the sync starts automatically whenever `agent-state.json` exists.

### Confirm it worked

On the agent:

```bash
sudo journalctl -u nsclient | grep -i fleet
```

```
fleet Fleet configuration sync started (manifest: /var/lib/nsclient/security/agent-state.json)
fleet Applied fleet configuration 44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a
```

On the server, the host moves off *awaiting enrollment* to a real status — **in sync** once
it has applied what it was given. Its hostname and OS are filled in from what the agent
reported, which replaces whatever you typed when adding it.

## Step 5 — Send it some configuration

Configuration travels as **bundles** — signed archives holding an INI fragment and,
optionally, scripts. Bundles are assigned to **groups**, and a group selects hosts by tag.

In the UI:

1. **Bundles → New bundle.** Give it a name and a version, and write the fragment as
   ordinary INI:

   ```ini
   [/modules]
   CheckSystem = enabled
   CheckDisk = enabled
   CheckHelpers = enabled

   [/settings/default]
   allowed hosts = 10.0.0.0/8

   [/settings/NRPE/server]
   port = 5666
   ```

2. **Groups → New group.** A group with no clauses matches every host in the tenant, which
   is the right starting point; narrow it later with tag selectors.

3. Assign the bundle to the group.

Within one poll interval the agent picks it up, and `fleet.ini` is rewritten:

```bash
cat /var/lib/nsclient/fleet/fleet.ini
```

```ini
; Managed by the fleet sync - DO NOT EDIT, changes are overwritten on the next sync.

[/modules]
CheckDisk=enabled
CheckHelpers=enabled
CheckSystem=enabled

[/settings/NRPE/server]
port=5666

[/settings/default]
allowed hosts=10.0.0.0/8
```

From there it is ordinary configuration — the agent reads it through the include:

```bash
sudo nscp settings --path /settings/default --key "allowed hosts" --show
10.0.0.0/8
```

<!-- @formatter:off -->
!!! important "Local settings win"
    A key set in the host's own `nsclient.ini` keeps its local value even when the fleet
    server sends a different one. That is a legitimate way to run — pin something locally,
    manage the rest centrally — but it is a genuine surprise when a fleet setting appears
    to have no effect. `nscp enroll` warns at enrollment time when the host already has
    local configuration, and the server is told that local overrides exist (never what they
    are).

    So: if a fleet-managed value is not taking effect, look in `nsclient.ini` before you
    look at the server.
<!-- @formatter:on -->

Never edit `fleet.ini` itself. It is rewritten wholesale on the next sync, which is exactly
what the banner at the top of it says.

### Bundles that ship scripts

A bundle can carry the scripts its configuration refers to. Every entry under `scripts/` in
the bundle is staged, with its path, under `${fleet-folder}/scripts` - the tree the sync owns,
rewritten wholesale on every apply like `fleet.ini`. Lay it out the way the agent's own
scripts folder is laid out, and point the script modules at it with one setting:

```
scripts/
├── python/
│   ├── check_thing.py
│   └── lib/helper.py          importable from check_thing.py
├── lua/
│   ├── check_other.lua
│   └── lib/helper.lua         require("helper") from check_other.lua
├── check_disk.sh
└── check_disk.bat
```

```ini
[/settings/default]
script root = fleet

[/settings/python/scripts]
check_thing = check_thing.py

[/settings/lua/scripts]
check_other = check_other.lua

[/settings/external scripts/scripts]
check_disk_sh = sh scripts/check_disk.sh
check_disk_bat = scripts\check_disk.bat
```

`script root = fleet` makes every script module read `${fleet-folder}/scripts` instead of
`${scripts}`. An external script runs with the parent of the scripts folder as its working
directory, exactly as on a plain install, so here that is `${fleet-folder}` - and
`scripts\check_disk.bat` is the same spelling it has always had in `nsclient.ini`, a script that
calls a sibling by relative path keeps working, and nothing in the bundle names a host path. The same bundle serves Windows and Linux; ship both forms and register
each under its own name. On Linux and macOS the sync writes files without an execute bit, so run
a shell script through its interpreter (`sh scripts/check_disk.sh`) rather than directly.

The modules themselves have to be enabled on the host already: a bundle can enable a module in
`fleet.ini` but cannot load one into a running agent. A changed script is a changed bundle, so it
is picked up like any other change - the sync re-stages the tree and reloads the configuration.
The `script root` setting is described under
[Settings](../concepts/settings.md#moving-the-whole-tree-script-root).

### Encrypted bundles

A bundle can hold things the fleet server has no business reading — an API token, a
database password, a script that embeds a credential. For those, the server supports
**encrypted bundles**: you seal the bundle in the browser before it is uploaded, the server
stores and serves only the ciphertext, and the agent opens it with a key that never passed
through the server.

The key is a tenant-wide secret. The server shows it **once**, when you create it under
**Bundles → Encryption key**, and keeps only its fingerprint. Put it in a password manager,
then hand it to each agent out of band — never through the fleet itself:

=== "Linux"

    ```bash
    sudo nscp enroll --server https://fleet.example.internal:8443 \
                     --token <bootstrap-token> \
                     --ca /etc/nsclient/security/fleet-ca.pem \
                     --bundle-key <key>
    ```

    On a host that is already enrolled, rotate or add keys without touching the identity:

    ```bash
    sudo nscp enroll --update-bundle-keys --bundle-key <new-key> --bundle-key <old-key>
    sudo systemctl restart nsclient
    ```

=== "Windows"

    At install time, next to the other fleet properties:

    ```
    msiexec /qn /i NSCP-<version>-x64.msi ^
      FLEET_SERVER=https://fleet.example.internal:8443 ^
      FLEET_TOKEN=<bootstrap-token> ^
      FLEET_BUNDLE_KEY=<key>
    ```

    Running the installer again on an enrolled host with only `FLEET_BUNDLE_KEY` replaces the
    stored keys and keeps the enrollment; separate several keys with commas. From an elevated
    prompt, `nscp enroll --update-bundle-keys --bundle-key <key>` does the same.

The key lives in the enrollment manifest (`agent-state.json`) beside the host's private key,
and nowhere else: not in `nsclient.ini`, and not in anything the server sends. That is
deliberate — the fleet-managed configuration is an include of the settings store, so a key
kept there could be planted by the server the bundles are meant to be sealed against.

What the agent does with a sealed bundle:

- The download is verified exactly as before: the published SHA-256 and the Ed25519 signature
  cover the sealed envelope. Only then is it opened, with the key whose fingerprint the
  envelope names. The plaintext exists on disk only while it is being unpacked; the cache
  keeps the envelope. A cache hit is re-verified on every apply rather than trusted because
  it is already on disk, so tampering with the cached file is caught too.
- The bundle's name and version are bound twice over: into the signature, which covers the
  bundle's whole identity (tenant, id, name, version, format and digest) rather than just its
  bytes, and into the seal itself. A server that re-labels a sealed bundle — serving last
  year's `secrets 1.0` as `secrets 2.0` — gets a refusal at the signature, before the
  envelope is opened at all; re-signing it correctly only moves the refusal to the seal.
- A bundle sealed with a key the host does not hold is refused, and the state report names
  the missing key's fingerprint so you can match it against the server's key page. The
  previously applied configuration stays in force.

`nscp enroll` prints the fingerprint of each key it stores, and the service logs them at
debug level on start, so a mismatch is visible without exposing the key.

For a server you do not trust with plaintext at all, make sealed bundles the only kind the
host accepts: pass `--require-encrypted-bundles` to `nscp enroll` (at enrollment, or later
with `--update-bundle-keys`), or `FLEET_REQUIRE_ENCRYPTED_BUNDLES=1` to the installer. Then
no **bundle** is applied unless a key holder produced it — ordinary plain bundles included,
which are refused with an error in the state report.

<!-- @formatter:off -->
!!! warning "The flag covers bundles, not the managed configuration"
    The desired state itself — the merged configuration rendered into `fleet.ini` — carries
    no signature and is applied whatever this flag says. Sealing decides who may author a
    bundle's contents; it does not narrow what the configuration is allowed to tell this
    agent to do. See
    [What the fleet server can do to a host](#what-the-fleet-server-can-do-to-a-host).
<!-- @formatter:on -->

This is deliberately not a setting. It is stored in the enrollment manifest with the keys,
where the fleet-managed include cannot reach it: a server that could switch the requirement
off would not be much of a requirement. To switch it off yourself, run
`nscp enroll --update-bundle-keys` with your keys and without the flag.

<!-- @formatter:off -->
!!! warning "There is no key escrow"
    The server holds only the fingerprint. Lose the key and every bundle sealed with it is
    unreadable, on the server and on every host; re-seal and re-upload with a new one.
<!-- @formatter:on -->

### Collect an inventory

The agent can also tell the server what the host *is*: its OS, hardware, network
interfaces, volumes and installed software. These are [host facts](../concepts/facts.md),
and nothing is collected until a fact set is turned on in the module that produces it.
The switches are ordinary INI, so a bundle turns inventory on for a whole group:

```ini
[/modules]
CheckSystem = enabled
CheckDisk = enabled

; CheckSystem on Windows hosts
[/settings/system/windows/facts]
os = true
hardware = true
network.interfaces = true

; CheckSystem on Linux hosts (same module name, its own section)
[/settings/system/unix/facts]
os = true
hardware = true
network.interfaces = true

[/settings/disk/facts]
storage.volumes = true
```

A section for a platform the host is not on is simply unused, so one bundle serves a mixed
group. Each switch is its own key, so another bundle that turns on
`software.installed` adds to this one rather than replacing it.

After the reload that applies the bundle, the agent collects the sets. Its next poll
carries the hash of the new document, the server answers that it does not have it, and
the agent uploads it once. From then on the document is only sent again when it changes
or the server loses it; every poll and state report carries only the hash. To see what the agent holds, run `facts` in `nscp test`,
or read [`/api/v2/facts`](../api/rest/facts.md) when the web server is enabled.

A server that does not support inventory yet ignores the hash and never asks, so the agent
never sends it the document.

### Send failure context

When checks fail, the agent can send the server *failure context*: what the host looked like
at that moment. That is the host's metrics and [diagnostics](../api/rest/diagnostics.md) (the
top processes, the services in trouble, the last log errors, the failures before it), with
one failed check from its [log of failed checks](../api/rest/failures.md) and a count of the
other failures since the last report to say what the host was in trouble over.

It is there to enrich an alert your monitoring system already holds, not to replace it. At
most one report goes per interval, whatever fails, and every check that failed in that
interval shares its snapshot. Alerting on each failed check, telling one problem from
another and counting how often each occurs all stay with the monitoring system. A server
files the snapshots by host and time, and looks one up for the alert it wants to explain.
Nothing is sent for a failure that has no snapshot, so the agent has to capture at least one
of the two:

```ini
[/settings/core/failed checks]
; Keep the metrics snapshot with each failure, so the report can carry it.
capture metrics = true
; Optional: leave out zeros, empty strings, values that restate others
; (memory and disk percentages, free next to used) and duplicate instances
; (idle disks, unused adapters) to make the report smaller and easier to read.
prune metrics = zeros, empty, duplicates
; Optional: leave out every metric whose key contains one of these.
prune pattern = HarddiskVolume8, Hyper-V Virtual, VirtualBox
; Keep the diagnostics tables with each failure too: the last failed checks,
; and the tables switched on below.
capture diagnostics = true

; The processes using the most CPU and memory (use system/unix on Linux).
[/settings/system/windows/diagnostics]
processes = true

[/settings/fleet]
; Send failure context to a server that asks (the default).
failure context = true
; At most one report per interval (at least 5s; the server can ask for longer).
failure context interval = 1h
```

How it works:

- **Only to a server that asks.** The server opts in with an `X-Failure-Context: accept`
  header on its desired-state answers, optionally `accept; min-interval=3600` to ask for a
  longer interval than the agent's. A server that does not send it never gets a report, and
  one that stops sending it gets no more. `failure context = false` sends nothing, whatever
  the server says.
- **One report per interval.** The interval is a wait after a report, not before one: a
  failure on a host that has not reported within it goes on the next poll turn, and a host
  that has reported within it waits until it has passed. The report is
  `POST /agent/v1/failure-context`. It carries the
  newest failure that still has a snapshot, metrics or diagnostics (the freshest picture of
  the system in trouble). Every other failure since the last
  report goes into a `suppressed` summary, grouped by check and status, so a check that flapped
  thirty times in the hour reaches the server as one report and a count.
- **Only with a snapshot.** When none of the failures since the last report has a snapshot
  still held, nothing is sent. That is every failure while both `capture metrics` and
  `capture diagnostics` are off, which the agent logs once, and otherwise the odd one
  recorded before the first collection round or whose snapshot was released. Such a failure
  does not use up the interval, and it is not forgotten: the next report that does go counts
  it in `suppressed` with the others.
- **Survives a restart.** The time of the last report is kept with the applied fleet state,
  so an agent that restarts inside the interval sends nothing until it has passed.
- **Backs off like the facts upload.** No report in a turn whose poll or report was turned
  away, a `Retry-After` holds every report, a rejected report is retried after 1 minute,
  doubling to an hour, and a report refused as too large (`413`) is dropped rather than
  retried.
- **A retry is the same report.** `report_id` is chosen when a report is first attempted and
  kept until it lands or is dropped. A server that received a report whose answer was lost
  sees the retry under the same id and replaces what it stored. Replaces, because the retry
  covers every failure since the last acknowledged report and can have grown.

The report:

```json
{
  "version": 1,
  "report_id": "01KA0V8K9RZ3M6T2QH5XJ7W4NE",
  "sent_at": "2026-10-31T09:12:44Z", "sent_at_unix": 1793437964,
  "arguments_mode": "safe",
  "failure": {
    "index": 42, "timestamp": 1793437964, "date": "2026-10-31T09:12:44Z",
    "subject": "Scheduler", "depth": 0, "command": "check_cpu", "alias": "cpu",
    "status": 2, "result": "CRITICAL", "message": "CRITICAL: 5m: 97%",
    "lines": [{ "message": "CRITICAL: 5m: 97%", "perf": { "total 5m": { "value": 97, "unit": "%" } } }],
    "arguments": ["time=5m", "critical=load > 90"]
  },
  "context": {
    "state": "captured", "snapshot_id": 310, "captured_at": "2026-10-31T09:12:39Z",
    "captured_at_unix": 1793437959, "age_seconds": 5,
    "metrics": { "system.cpu.total.idle": 3, "system.mem.physical.used": 15032385536 },
    "metadata": { "system.cpu.total.idle": { "type": "gauge", "unit": "percent" } }
  },
  "diagnostics": {
    "state": "captured", "snapshot_id": 310, "captured_at": "2026-10-31T09:12:39Z",
    "captured_at_unix": 1793437959, "age_seconds": 5,
    "sections": {
      "processes.top_cpu": {
        "source": "CheckSystem", "captured_at": "2026-10-31T09:12:38Z", "truncated": true,
        "columns": [{ "name": "name", "type": "string" }, { "name": "pid", "type": "int" },
                    { "name": "cpu", "type": "float", "unit": "percent" }],
        "rows": [{ "name": "acme-indexer.exe", "pid": 4242, "cpu": 87.5 }]
      }
    }
  },
  "suppressed": {
    "since": "2026-10-31T08:12:40Z", "since_unix": 1793434360, "count": 37, "evicted": 0,
    "by_check": [
      { "command": "check_cpu", "status": 2, "count": 30,
        "first": "2026-10-31T08:13:02Z", "first_unix": 1793434382,
        "last": "2026-10-31T09:11:40Z", "last_unix": 1793437900 },
      { "command": "check_drivesize", "status": 1, "count": 7,
        "first": "2026-10-31T08:40:00Z", "first_unix": 1793436000,
        "last": "2026-10-31T09:10:00Z", "last_unix": 1793437800 }
    ]
  }
}
```

`version` is the format of the body: it is raised when a field changes meaning or goes away,
not when one is added. Every time is there twice, as an ISO string to show and as unix
seconds (`*_unix`, and `failure.timestamp`) to sort and join on. `captured_at_unix` is the
one a server matches an alert to a snapshot by.

`suppressed.by_check` groups by check name and status only. Two targets of one check, such
as two full drives, are one group there; the monitoring system is where they are two alerts.

`failure` is the entry as [`/api/v2/failures`](../api/rest/failures.md#list-failed-checks)
renders it, with `arguments` only when the agent records them; `arguments_mode` is the
agent's [`record arguments`](../api/rest/failures.md#configuration) (`none`, `safe` or `all`),
so a server can tell a list cut down to the allow-listed options from a complete one. `context.metrics` and
`context.metadata` are only there when `context.state` is `captured`, in the shape
`/api/v2/metrics?meta=1` serves. With [`prune metrics` or `prune pattern`](../api/rest/failures.md#pruning-the-snapshot)
set, the snapshot is trimmed before it is kept and `context.pruned` says what was taken out,
including which instance each collapsed one duplicated. Without `capture metrics` the state is `disabled`. `suppressed.evicted` counts the
failures the log's `max entries` cap dropped before they could be reported. `diagnostics`
is built the same way: the state and, when `captured`, every table of the snapshot the
failure was recorded with, each in the shape
[`/api/v2/diagnostics/{section}`](../api/rest/diagnostics.md#read-one-section) serves. It
rides on the same `X-Failure-Context: accept` opt-in, with no second value: a server that
does not know diagnostics ignores the key, and without `capture diagnostics` the state is
`disabled`. A metrics snapshot is
around 70 KB of protobuf on a busy Windows host and roughly 120 KB as JSON, so a report is
well under the size a server should accept for this route.

## What the fleet server can do to a host

Worth stating plainly, because every control above narrows something *within* this and none
of them changes it:

**A fleet server can run code as `SYSTEM` or `root` on every host enrolled with it.**

The mechanism is not a back door, it is the feature. `fleet.ini` is an ordinary INI include
of the settings store, and the desired state the server sends is rendered into it verbatim
and unsigned. A configuration file for this agent can enable `CheckExternalScripts`, define
a script and the command line that runs it, add an `[/includes]` entry pointing anywhere,
and rewrite `[/settings/fleet]` itself. Anything you could do by editing `nsclient.ini` as
an administrator, the server can do by sending a desired state.

That is the same trust you extend to any configuration-management system — Ansible, Puppet,
an MDM — and it is the reason the enrollment step matters so much:

- **Enroll over a verified link.** An unverified enrollment (`--insecure`, or a bootstrap
  URL served without a certificate you checked) hands the server pin and the bundle keys to
  whoever answered. From that moment they are your fleet server.
- **Treat the server as a production admin host.** Whoever can write a desired state on it
  has the run of every enrolled machine. Access to the server's configuration UI is
  administrator access to the fleet.
- **Bundle signing and sealing are strong — and they only cover bundles.** A bundle is
  signed offline, so a compromised server cannot forge one; a sealed bundle is AES-256-GCM
  with its name and version as additional data, so that server cannot read it, alter it, or
  re-label it either. Only a key holder can produce a bundle at all. None of that reaches
  the desired state, which is rendered into `fleet.ini` verbatim and unsigned — so these
  controls bound what arrives *as a bundle*, and do not make an untrusted server safe.
- **A host can opt out of being managed.** Local configuration takes precedence over
  `fleet.ini`, and leaving the fleet is one command (below). Both are host-side decisions,
  which is the point.

If a host must not be administrable this way, do not enroll it — run it with local
configuration and a monitoring transport of its own.

## Step 6 — Living with it

**Leaving the fleet** is one command, run as root or from an elevated prompt:

```bash
sudo nscp enroll --unenroll
sudo systemctl restart nsclient
```

It deletes the enrollment manifest (the host's identity and any bundle keys), the
fleet-managed directory (`fleet.ini`, synced scripts, the bundle cache) and the
`[/includes] fleet` entry, and reports each. The service stops syncing at the next
restart, because the sync only starts at boot when the manifest exists. Nothing is sent to
the server, so remove the host there as well — its certificate is simply no longer used.
Running it on a host that is not enrolled is harmless.

**Certificates renew themselves.** The client certificate an agent gets is short-lived and
the agent renews it over its existing mTLS session, before expiry. Nothing to schedule.

**Re-enrolling.** `agent-state.json` is this host's identity. To move a host to a different
fleet server, or to recover one whose identity was lost, add it on the server again and
enroll with `--force`:

```bash
sudo nscp enroll --server https://fleet.example.internal:8443 --token <new-token> \
                 --ca /etc/nsclient/security/fleet-ca.pem --force
```

**Leaving the fleet.** Delete `agent-state.json` and remove the `[/includes] fleet` line.
The agent goes back to whatever is in its own `nsclient.ini`; nothing else is touched.

**Upgrading the server.** Pull the new image and recreate the container with the *same*
`MASTER_KEY` and the *same* volume. Agents see the same server with the same pinned
certificate and nothing re-enrolls.

**How often the agent polls.** The server names the poll interval in every answer, so
there is normally nothing to set on the host. Three settings bound it from the agent's
side, for a host that should not follow the rest of the fleet: one on a metered or slow
link, say, or one that must pick up changes within a known time.

```ini
[/settings/fleet]
; Used until the server names an interval, which its first answer does.
poll interval = 60s
; Never poll more often than this, even if the server asks for it.
min poll interval = 5m
; Never poll less often than this, even if the server asks for it.
max poll interval = 1h
```

The defaults (`1s` and `1d`) leave the choice to the server. A `max poll interval` set
below `min poll interval` is raised to it. The bounds apply to the interval only: a
`Retry-After` on a rate-limited or failing poll is slept as the server gave it, and the
backoff after a failed poll is a multiple of the interval in force (twice, four times, at
most five times). The three are read when the service starts.

---

## Troubleshooting

**`certificate verify failed (SSL routines)` during enrollment.** Step 2 — the agent does
not trust the fleet server's certificate. The token is untouched; fix `--ca` and retry.

**`Failed to load CA <path>: load_verify_file: No such file or directory`.** The `--ca`
path is wrong or unreadable by the user running the command. It is read before the verify
mode is considered, so this fails even with `--verify none`.

**`the bootstrap token is invalid, expired or already used`.** Tokens last an hour and are
one-time. Generate a new install command.

**Enrollment succeeds, but the host never leaves *awaiting enrollment*.** The sync starts
at the next service start — `sudo systemctl restart nsclient`. If it still does not appear,
check that nothing is terminating TLS between agent and server: agents dial with ALPN
`nsclient-fleet/1` and pin the server's certificate, so an inspecting proxy or a
TLS-terminating load balancer breaks both.

**`Desired-state poll rate limited` in the agent log.** Harmless. The server enforces a
minimum poll interval per tier and the agent asked early; it backs off and retries. It is
only a problem if you see nothing else.

**A fleet setting has no effect.** Something local is overriding it — see the note in
Step 5.

**The agent applied a configuration you did not expect.** `fleet.ini` shows exactly what
arrived, and the server's audit log shows who changed what. Section names come from the
bundle's structure, so a stray leading slash in a hand-built bundle produces `[//modules]`
rather than `[/modules]` and silently matches nothing — worth a glance if a module refuses
to load.

---

## Next steps

- [Installation](installing.md) — installing NSClient++ itself, on Windows and Linux.
- [File layout](../concepts/file-layout.md) — where `agent-state.json`, `fleet.ini` and the
  bundle cache live, and why they are under `/var` on Linux.
- [Securing NSClient++](securing.md) — hardening the agent's own listeners, which the fleet
  server does not touch.
- [nsclient-fleet-server](https://github.com/mickem/nsclient-fleet-server) — running the
  server properly: backups, certificates, sizing, multi-tenant.
