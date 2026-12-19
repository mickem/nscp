!!! note "Illustrative output"
    These results were rendered by the check's own code from synthetic counter
    values (a 4 vCPU guest on a 2.6 GHz host), not captured on a VMware guest.
    The message and perfdata are exactly what the check's code renders for
    those values; the values themselves are made up.

**Default check (ballooning warns, host swapping is critical, steal above 5% / 10% per vCPU):**

```
check_vmware_guest
OK: VMware guest: CPU stolen 0.3%, ballooned 0B, swapped 0B, host info available|'vmware_cpu_load'=23.4% 'vmware_cpu_stolen_pct'=0.29999%;5;10 'vmware_memory_ballooned'=0B;0 'vmware_memory_swapped'=0B;;0
```

**A host that is short of memory:**

```
check_vmware_guest
WARNING: VMware guest: CPU stolen 1%, ballooned 2GB, swapped 0B, host info available|'vmware_cpu_load'=23.4% 'vmware_cpu_stolen_pct'=1%;5;10 'vmware_memory_ballooned'=2147483648B;0 'vmware_memory_swapped'=0B;;0
```

```
check_vmware_guest
CRITICAL: VMware guest: CPU stolen 1%, ballooned 2GB, swapped 512MB, host info available|'vmware_cpu_load'=23.4% 'vmware_cpu_stolen_pct'=1%;5;10 'vmware_memory_ballooned'=2147483648B;0 'vmware_memory_swapped'=536870912B;;0
```

**A busy host (CPU steal):**

```
check_vmware_guest
WARNING: VMware guest: CPU stolen 7.5%, ballooned 0B, swapped 0B, host info available|'vmware_cpu_load'=23.4% 'vmware_cpu_stolen_pct'=7.5%;5;10 'vmware_memory_ballooned'=0B;0 'vmware_memory_swapped'=0B;;0
```

**The host withholds its figures:**

Every counter reads 0, which proves nothing, so the default warns.

```
check_vmware_guest
WARNING: VMware guest: CPU stolen 0%, ballooned 0B, swapped 0B, host info hidden|'vmware_cpu_load'=0% 'vmware_cpu_stolen_pct'=0%;5;10 'vmware_memory_ballooned'=0B;0 'vmware_memory_swapped'=0B;;0
```

**Not a VMware guest (or no VMware Tools):**

```
check_vmware_guest
UNKNOWN: No VMware guest counters found (VM Processor, VM Memory): not a VMware guest, VMware Tools is not installed, or its counters cannot be read
```

For a check definition deployed to physical and virtual hosts alike:

```
check_vmware_guest empty-state=ok
OK: No VMware guest counters found (VM Processor, VM Memory): not a VMware guest, VMware Tools is not installed, or its counters cannot be read
```

**Flag a CPU or memory limit set on the VM:**

```
check_vmware_guest "warn=cpu_limit >= 0 or memory_limit >= 0" crit=none "top-syntax=${status}: ${list}" "detail-syntax=CPU limit ${cpu_limit} MHz (effective ${cpu_effective_mhz} of ${cpu_host_mhz} MHz), memory limit ${memory_limit}, target ${memory_target}"
WARNING: CPU limit 2000 MHz (effective 2390 of 2600 MHz), memory limit 8GB, target 16GB|'vmware_cpu_limit'=2000MHz;0 'vmware_cpu_load'=23.4% 'vmware_cpu_stolen_pct'=0.29999% 'vmware_memory_ballooned'=0B 'vmware_memory_limit'=8589934592B;0 'vmware_memory_swapped'=0B
```

**Threshold on the unnormalised steal rate (milliseconds per second over all vCPUs):**

```
check_vmware_guest "warn=memory_ballooned > 0 or cpu_stolen_rate > 50" "crit=memory_swapped > 0 or cpu_stolen_rate > 100"
OK: VMware guest: CPU stolen 0.3%, ballooned 0B, swapped 0B, host info available|'vmware_cpu_load'=23.4% 'vmware_cpu_stolen_pct'=0.29999% 'vmware_cpu_stolen_rate'=12;50;100 'vmware_memory_ballooned'=0B;0 'vmware_memory_swapped'=0B;;0
```
