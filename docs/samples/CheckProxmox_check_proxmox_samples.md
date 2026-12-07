The output below was captured from the agent running these commands against
the fake Proxmox VE API of the integration suite
(`tests/checkproxmox-commands.test.ts`), which answers with PVE 9-shaped
payloads on a local port; against a real cluster only the address, the names
and the numbers differ.

**Check that the API answers and the cluster is quorate:**

```
check_proxmox
OK: Proxmox VE 9.0.3 at https://127.0.0.1:33323: cluster prod quorate, 3/3 nodes online|'prod nodes'=3 'prod nodes offline'=0;0 'prod nodes online'=3
```

**A node that is offline is a warning:**

```
check_proxmox
WARNING: Proxmox VE 9.0.3 at https://127.0.0.1:33323: cluster prod quorate, 2/3 nodes online|'prod nodes'=3 'prod nodes offline'=1;0 'prod nodes online'=2
```

**A cluster without quorum is critical:**

```
check_proxmox
CRITICAL: Proxmox VE 9.0.3 at https://127.0.0.1:33323: cluster prod NOT quorate, 2/3 nodes online|'prod nodes'=3 'prod nodes offline'=1;0 'prod nodes online'=2
```

**Failover: with `url = https://127.0.0.1:1, https://127.0.0.1:33323` the first node is down and the second answers:**

```
check_proxmox
OK: Proxmox VE 9.0.3 at https://127.0.0.1:33323: cluster prod quorate, 3/3 nodes online|'prod nodes'=3 'prod nodes offline'=0;0 'prod nodes online'=3
```

**A rejected token (UNKNOWN) names the setting, never the secret:**

```
check_proxmox
Proxmox VE API at 'https://127.0.0.1:33323' rejected the API token 'nscp@pve!monitoring' (HTTP 401 invalid token value! for GET /version): the token id or secret is wrong, or the token was removed or has expired - check `token id` and `token secret` under [/settings/proxmox]
```

**A token without read access (UNKNOWN) is told what to grant:**

```
check_proxmox
Proxmox VE API at 'https://127.0.0.1:33323' denied GET /cluster/status (HTTP 403 Permission check failed (/, Sys.Audit)): grant the API token 'nscp@pve!monitoring' read access, e.g. the PVEAuditor role on / (`pveum acl modify / --users nscp@pve --roles PVEAuditor`; a token created with privilege separation needs the role itself: `--tokens 'nscp@pve!monitoring'`)
```

**No CA is trusted (`ca` set empty; UNKNOWN):**

```
check_proxmox
Failed to connect to the Proxmox VE API at 'https://127.0.0.1:33323': https://127.0.0.1:33323: Failed to connect to 127.0.0.1:33323: certificate verify failed (SSL routines) - `ca` under [/settings/proxmox] is set empty, which trusts no certificate: point it at the cluster CA (/etc/pve/pve-root-ca.pem on any node) for the certificate Proxmox VE generates, or the system CA bundle (/etc/ssl/certs/ca-certificates.crt on Debian) for a publicly trusted (ACME) one, or remove the key to use the system CA bundle
```

The HTTP 401 and 403 reasons above are the ones the fake server sends; a real
pveproxy words its own.
