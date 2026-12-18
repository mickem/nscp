---
icon: "🧪"
modules: [CheckSystem]
action: none
---
**CheckSystem: `check_vmware_guest` reports host contention inside a VMware guest (experimental).** Nothing to do: this is a new command. It reads the `VM Processor` and `VM Memory` performance counters VMware Tools installs, so a "slow VM" whose in-guest CPU and memory checks read healthy can be traced to the host: CPU stolen time (as a percentage per vCPU over a one-second sample), ballooned and host-swapped memory, and the CPU and memory limits, reservations and shares the host applies. By default ballooning warns, host swapping is critical, steal warns above 5% and is critical above 10%, and a guest whose host withholds its figures warns rather than passing on a row of zeroes. On a host that is not a VMware guest the check is UNKNOWN; set `empty-state=ok` for a check deployed to physical and virtual hosts alike. The command is marked experimental while its keywords settle.
