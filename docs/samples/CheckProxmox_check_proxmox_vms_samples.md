The output below was captured from the agent running these commands against
the fake Proxmox VE API of the integration suite
(`tests/checkproxmox-commands.test.ts`). Its cluster `prod` has three nodes;
pve1 runs `web01`, `files` (locked by a backup) and the stopped `db01` plus a
template, pve2 runs the container `dns` and the stopped, HA-managed container
`mail` whose HA state is `error`, and pve3 is offline with `legacy` on it.

**Every node's guests, default thresholds (`node = *`):**

```
check_proxmox_vms
CRITICAL: mail: stopped, legacy: unknown|'web01 cpu'=25.12% 'web01 memory'=4294967296B 'db01 cpu'=0% 'db01 memory'=0B 'files cpu'=3.11999% 'files memory'=1073741824B 'dns cpu'=0.20999% 'dns memory'=104857600B 'mail cpu'=0% 'mail memory'=0B 'legacy cpu'=0% 'legacy memory'=0B
```

The stopped `db01` and the locked `files` are not flagged, and the template is
filtered out (see the description).

**One node's guests (`node = pve1`, or empty on the node pve1 itself):**

```
check_proxmox_vms
OK: All 3 guests are fine|'web01 cpu'=25.12% 'web01 memory'=4294967296B 'db01 cpu'=0% 'db01 memory'=0B 'files cpu'=3.11999% 'files memory'=1073741824B
```

**Guests that must exist and run:**

```
check_proxmox_vms vm=web01 vm=db01 vm=ghost
CRITICAL: db01: stopped, ghost: missing|'web01 cpu'=25.12% 'web01 memory'=4294967296B 'db01 cpu'=0% 'db01 memory'=0B 'ghost cpu'=0% 'ghost memory'=0B
```

**CPU and memory thresholds with a custom detail line:**

```
check_proxmox_vms "filter=node = 'pve1' and template = 0" "warning=cpu > 20" "critical=memory_pct > 90" "detail-syntax=%(vm) (%(type) %(vmid)): %(state), cpu %(cpu)% of %(vcpus) vCPUs, memory %(memory_pct)%" "top-syntax=${status}: ${list}"
WARNING: web01 (qemu 100): running, cpu 25.12% of 4 vCPUs, memory 50%, db01 (qemu 101): stopped, cpu 0% of 8 vCPUs, memory 0%, files (qemu 102): running, cpu 3.12% of 2 vCPUs, memory 25%|'web01 cpu'=25.12%;20 'web01 memory'=4294967296B 'web01 memory pct'=50%;;90 'db01 cpu'=0%;20 'db01 memory'=0B 'db01 memory pct'=0%;;90 'files cpu'=3.11999%;20 'files memory'=1073741824B 'files memory pct'=25%;;90
```

**A `node` setting naming a node the cluster does not have (UNKNOWN):**

```
check_proxmox_vms
Invalid `node` under [/settings/proxmox]: 'pve9' is not a node of this cluster (nodes: pve1, pve2, pve3). Leave it empty for this host (or every node when the agent is not on one), or use * for every node
```
