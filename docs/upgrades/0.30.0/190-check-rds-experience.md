---
icon: "🖥️"
modules: [CheckWindowsApps]
action: none
---
**New check: `check_rds_experience` reports how an RDP session feels.** Nothing to do. `CheckWindowsApps` gained a check with one record per connected Remote Desktop session: round-trip time (`rtt`), detected bandwidth (`bandwidth`), packet loss, frame quality, encoding time and frames skipped per second, split by whether the client, the network or the server could not keep up. It reads the `RemoteFX Network` and `RemoteFX Graphics` performance counter sets, which despite the name are the RDP transport and graphics counters on current Windows. There are no default thresholds; for example `check_rds_experience "warning=rtt > 150" "critical=rtt > 300"`. The frame rates and skipped-frame keywords need `averages=true`. The check is experimental, like the rest of the module.
