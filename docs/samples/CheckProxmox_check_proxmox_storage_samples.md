The output below was captured from the agent running these commands against
the fake Proxmox VE API of the integration suite
(`tests/checkproxmox-commands.test.ts`). Its cluster `prod` has three nodes,
each with a node-local `local` directory storage (pve2's is 85% full), and a
Ceph RBD storage `ceph-vm` shared by all three. pve3 is online in the first
samples and offline in the second.

**Every node's storage, default thresholds (`node = *`):**

```
check_proxmox_storage
WARNING: pve2/local: available, 85% used|'ceph-vm used'=4000000000000B 'ceph-vm used pct'=40%;80;90 'pve1/local used'=20000000000B 'pve1/local used pct'=20%;80;90 'pve2/local used'=85000000000B 'pve2/local used pct'=85%;80;90 'pve3/local used'=20000000000B 'pve3/local used pct'=20%;80;90
```

`ceph-vm` is one row, not three: a shared storage is the same space whichever
node reports it.

**The same with pve3 offline:**

```
check_proxmox_storage "detail-syntax=%(label): %(state) (unavailable on %(unavailable_on))"
WARNING: ceph-vm: unknown (unavailable on pve3), pve2/local: available (unavailable on ), pve3/local: unknown (unavailable on pve3)|'ceph-vm used'=4000000000000B 'ceph-vm used pct'=40%;80;90 'pve1/local used'=20000000000B 'pve1/local used pct'=20%;80;90 'pve2/local used'=85000000000B 'pve2/local used pct'=85%;80;90 'pve3/local used'=0B 'pve3/local used pct'=0%;80;90
```

**One node's storage (`node = pve1`, or empty on the node pve1 itself):**

```
check_proxmox_storage
OK: All 2 storages are fine|'ceph-vm used'=4000000000000B 'ceph-vm used pct'=40%;80;90 'pve1/local used'=20000000000B 'pve1/local used pct'=20%;80;90
```

**Free space thresholds with units on node-local storage only:**

```
check_proxmox_storage "filter=shared = 0" "warning=free < 50G" "critical=free < 10G" "detail-syntax=%(label) (%(type)): %(free) free of %(size)"
WARNING: pve2/local (dir): 15000000000 free of 100000000000|'pve1/local free'=80000000000B;53687091200;10737418240 'pve1/local used'=20000000000B 'pve1/local used pct'=20% 'pve2/local free'=15000000000B;53687091200;10737418240 'pve2/local used'=85000000000B 'pve2/local used pct'=85% 'pve3/local free'=80000000000B;53687091200;10737418240 'pve3/local used'=20000000000B 'pve3/local used pct'=20%
```

**The storage that holds backups, listed:**

```
check_proxmox_storage "filter=content like 'backup'" "top-syntax=${status}: ${list}" "detail-syntax=%(label) %(used_pct)% used, on %(node)"
WARNING: pve1/local 20% used, on pve1, pve2/local 85% used, on pve2, pve3/local 20% used, on pve3|'pve1/local used'=20000000000B 'pve1/local used pct'=20%;80;90 'pve2/local used'=85000000000B 'pve2/local used pct'=85%;80;90 'pve3/local used'=20000000000B 'pve3/local used pct'=20%;80;90
```
