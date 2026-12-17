---
icon: "🌀"
modules: [CheckSystem]
action: none
---
**New check: `check_sensors` reads the motherboard's fans, voltages and
clocks.** Nothing to do. `CheckSystem` gained an experimental `check_sensors`,
which reports one row per fan (`rpm`), voltage rail (`voltage`) and clock
(`clock`, in MHz) with the reading as perfdata, so a failing fan or a drifting
rail can be alerted on:

```
check_sensors "warning=rpm < 500 and label like 'cpu'" "critical=fault = 1 or (voltage < 11.4 and label = '+12V')"
```

On Linux the readings come from the kernel's hwmon class
(`/sys/class/hwmon`), which also supplies the chip's own limits
(`low_limit`, `high_limit`, `limit_state`) and its `alarm` and `fault` flags.
On Windows there is no operating-system interface to these chips, so the check
reads the WMI provider of
[LibreHardwareMonitor](https://github.com/LibreHardwareMonitor/LibreHardwareMonitor)
(or the older OpenHardwareMonitor), which has to be running on the host; the
agent does not install or start it. macOS has no reader.

The only default threshold is `critical=fault = 1` (the chip reports the
sensor itself as failed). No reading is wrong on every board — an unpopulated
fan header reads 0 RPM — so the thresholds on `rpm` and `voltage` are yours to
set; keep `or fault = 1` in a `critical` of your own, since it replaces the
default. A host without sensors (a virtual machine, Windows without the helper) is
`UNKNOWN: No hardware sensors found: <why>`, never a quiet OK. See
[check_sensors](../reference/check/CheckSystem.md#check_sensors).
