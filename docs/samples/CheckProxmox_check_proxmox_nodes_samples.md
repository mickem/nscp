The output below was captured from the agent running these commands against
the fake Proxmox VE API of the integration suite
(`tests/checkproxmox-commands.test.ts`). Its cluster `prod` has three nodes
with 16 logical CPUs and 64 GiB of memory each: pve1 is idle, pve2 has 92% of
its memory in use, and pve3 is online in the first samples and offline in the
second.

**Every node, default thresholds (`node = *`):**

```
check_proxmox_nodes
WARNING: pve2: online, memory 92.1875%, root fs 30%|'pve1 cpu'=4.12% 'pve1 disk'=12000000000B 'pve1 disk pct'=12%;80;90 'pve1 memory'=21474836480B 'pve1 memory pct'=31.25%;90 'pve2 cpu'=35.18% 'pve2 disk'=30000000000B 'pve2 disk pct'=30%;80;90 'pve2 memory'=63350767616B 'pve2 memory pct'=92.1875%;90 'pve3 cpu'=1% 'pve3 disk'=10000000000B 'pve3 disk pct'=10%;80;90 'pve3 memory'=8589934592B 'pve3 memory pct'=12.5%;90
```

**The same with pve3 offline:**

```
check_proxmox_nodes
CRITICAL: pve2: online, memory 92.1875%, root fs 30%, pve3: offline, memory 0%, root fs 0%|'pve1 cpu'=4.12% 'pve1 disk'=12000000000B 'pve1 disk pct'=12%;80;90 'pve1 memory'=21474836480B 'pve1 memory pct'=31.25%;90 'pve2 cpu'=35.18% 'pve2 disk'=30000000000B 'pve2 disk pct'=30%;80;90 'pve2 memory'=63350767616B 'pve2 memory pct'=92.1875%;90 'pve3 cpu'=0% 'pve3 disk'=0B 'pve3 disk pct'=0%;80;90 'pve3 memory'=0B 'pve3 memory pct'=0%;90
```

**One node (`node = pve1`, or empty on the node pve1 itself):**

```
check_proxmox_nodes
OK: All 1 nodes are fine|'pve1 cpu'=4.12% 'pve1 disk'=12000000000B 'pve1 disk pct'=12%;80;90 'pve1 memory'=21474836480B 'pve1 memory pct'=31.25%;90
```

**A CPU threshold and a detail line listing every node:**

```
check_proxmox_nodes "warning=cpu > 30 or memory_pct > 90" "critical=online = 0" "detail-syntax=%(node): %(state), cpu %(cpu)% of %(cpus), memory %(memory_pct)%, root fs %(disk_pct)%, up %(uptime)" "top-syntax=${status}: ${list}"
WARNING: pve1: online, cpu 4.12% of 16, memory 31.25%, root fs 12%, up 1209600, pve2: online, cpu 35.18% of 16, memory 92.1875%, root fs 30%, up 86400, pve3: online, cpu 1% of 16, memory 12.5%, root fs 10%, up 3600|'pve1 cpu'=4.12%;30 'pve1 disk'=12000000000B 'pve1 memory'=21474836480B 'pve1 memory pct'=31.25%;90 'pve2 cpu'=35.18%;30 'pve2 disk'=30000000000B 'pve2 memory'=63350767616B 'pve2 memory pct'=92.1875%;90 'pve3 cpu'=1%;30 'pve3 disk'=10000000000B 'pve3 memory'=8589934592B 'pve3 memory pct'=12.5%;90
```
