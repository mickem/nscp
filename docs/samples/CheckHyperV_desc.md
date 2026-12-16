#### Metrics

The module publishes a `hyperv` metrics bundle in two parts, and only the
first is on by default.

| Series | Source | When |
|--------|--------|------|
| `vms.health_ok`, `vms.health_critical`, `logical_processors`, `virtual_processors`, `partitions` | PDH counters *Hyper-V Virtual Machine Health Summary* and *Hyper-V Hypervisor* | Always, on a host where the counters exist |
| Per VM: `state`, `running`, `heartbeat`, `uptime`, `cpu_load`, `memory_assigned`, `vcpus`, `snapshots`; plus `vms.total`, `vms.running` | WMI `root\virtualization\v2` (the queries `check_hyperv_vms` runs) | Only with `vm metrics = true` |

The host counters are read on the core's metrics thread every metrics interval
(`metrics interval` in `[/settings/core]`, 10 s by default): one local PDH
sample of two counter objects, no WMI. On a host without the Hyper-V role (or
with the hypervisor not running) they do not exist; nothing is published, no
error is logged, and they are not looked up again for five minutes.

The per-VM series need a walk of the virtualization namespace, which grows
with every VM and checkpoint and can stall while the Hyper-V management
provider starts. It runs once a minute on a thread of its own, and the core
asks for metrics whether or not anything reads them, so it is opt-in:

```ini
[/settings/hyperv]
vm metrics = true
```

While it is off no thread is started and no per-VM series are published.
Turning it off on a settings reload stops the running thread. The walk only
starts once the host counters have been read, so it never runs on a host
without the role. Like `check_hyperv_vms`, it needs local administrator or
*Hyper-V Administrators* rights for the service account; when the walk cannot
vouch for the list (VMs hidden from the account, a stopped `vmms`) it
publishes no per-VM series and no `vms.total` rather than a 0 that is not
true.
