---
icon: "📊 🔧"
modules: [CheckHyperV]
action: conditional
---
**CheckHyperV publishes per-VM metrics only when `vm metrics` is on.**
The per-virtual-machine series of the `hyperv` metrics bundle (`state`,
`running`, `heartbeat`, `uptime`, `cpu_load`, `memory_assigned`, `vcpus`,
`snapshots`) and `vms.total` / `vms.running` come from a background thread
that walks the `root\virtualization\v2` WMI namespace once a minute. That
thread used to start on every Hyper-V host with the module loaded, because the
core collects metrics every interval whether or not anything reads them, while
the documentation said it only ran when something collected them. It is now
opt-in, default off: with it off no thread is started and those series are not
published. The host counters (`vms.health_ok`, `vms.health_critical`,
`logical_processors`, `virtual_processors`, `partitions`) are one local PDH
sample per metrics interval and are published as before. The checks and the
`hyperv.vms` fact set are unaffected. If you graph or alert on the per-VM
series (on `/api/v2/metrics`, `/api/v2/openmetrics`, Graphite, collectd...),
turn the walk back on:

```ini
[/settings/hyperv]
vm metrics = true
```

A settings reload applies it either way; turning it off stops the thread.
