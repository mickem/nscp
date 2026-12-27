The samples are from a Linux desktop with a Nuvoton Super I/O chip
(`nct6798`), a monitored power supply (`corsairpsu`) and an AMD graphics card
(`amdgpu`). Sensor names differ on every board, and on Windows they are the
helper's (`Nuvoton NCT6798D Fan #1`).

**A host with no sensors:**

Virtual machines and cloud instances have none, and neither does a Windows
host where LibreHardwareMonitor is not running. The check is UNKNOWN and says
why, rather than a misleading OK.

```
check_sensors
No hardware sensors found: /sys/class/hwmon does not exist (no hwmon support in this kernel or container)
```

**Windows, with LibreHardwareMonitor running but its web server off:**

Current releases have no WMI provider, so the web server is the only way in.
Switch it on in LibreHardwareMonitor (*Options → Remote Web Server → Run*).

```
check_sensors
No hardware sensors found: LibreHardwareMonitor's WMI provider is not registered, its web server at http://127.0.0.1:8085/data.json could not be read (Failed to connect to 127.0.0.1:8085: No connection could be made because the target machine actively refused it), OpenHardwareMonitor's WMI provider is not registered (run LibreHardwareMonitor elevated with its remote web server switched on, or a helper version that has a WMI provider)
```

**Windows, what a current LibreHardwareMonitor reports:**

The motherboard's chip, the processor and the graphics card. The processor
labels a core's clock and its voltage alike, so those names end in the type.

```
check_sensors show-all=true
OK: NVIDIA GeForce RTX 5070 GPU Core: 630 MHz, NVIDIA GeForce RTX 5070 GPU Fan 1: 0 RPM, NVIDIA GeForce RTX 5070 GPU Core Voltage: 0.835 V, Intel Core Ultra 7 265KF Bus Speed: 99.4 MHz, Intel Core Ultra 7 265KF P-Core #1 clock: 5171.2 MHz, ... Intel Core Ultra 7 265KF P-Core #1 voltage: 1.181 V, ... Nuvoton NCT6701D Fan #1: 0 RPM, Nuvoton NCT6701D Fan #2: 651 RPM, ... Nuvoton NCT6701D Fan #7: 3118 RPM, Nuvoton NCT6701D Vcore: 1.272 V, Nuvoton NCT6701D +3.3V: 3.312 V, Nuvoton NCT6701D AVCC: 3.376 V, ...
```

**Default check (only a sensor the chip reports as failed is a problem):**

Every reading is perfdata: fans in `rpm`, voltages in `V`, clocks in `MHz`.

```
check_sensors
OK: All 12 sensor(s) seem ok.|'nct6798_fan1'=1180rpm 'nct6798_fan2'=742rpm 'nct6798_fan3'=0rpm ... 'corsairpsu_psu_fan'=612rpm 'corsairpsu_+12V'=12.093V ... 'amdgpu_fan1'=0rpm 'amdgpu_sclk'=300MHz
```

**See what the host reports:**

The first thing to run on a new hardware model. `nct6798_fan3` is an empty
header and `amdgpu_fan1` a fan that stops when the card is idle — the reason
`rpm = 0` is not a default.

```
check_sensors show-all=true
OK: nct6798_fan1: 1180 RPM, nct6798_fan2: 742 RPM, nct6798_fan3: 0 RPM, nct6798_in0: 1.248 V, nct6798_in2: 3.392 V, nct6798_in8: 3.184 V, corsairpsu_psu_fan: 612 RPM, corsairpsu_+12V: 12.093 V, corsairpsu_+5V: 5.031 V, corsairpsu_+3.3V: 3.312 V, amdgpu_fan1: 0 RPM, amdgpu_sclk: 300 MHz
```

**A floor for every fan that is turning:**

`rpm > 0` leaves the empty headers out. `or fault = 1` is in the filter and in
`critical` on purpose: your `critical` replaces the default one, and a fan the
chip reports as failed may have no reading for `rpm > 0` to match.

```
check_sensors "filter=type = 'fan' and (rpm > 0 or fault = 1)" "warning=rpm < 700" "critical=rpm < 300 or fault = 1"
WARNING: corsairpsu_psu_fan: 612 RPM|'nct6798_fan1'=1180rpm;700;300 'nct6798_fan2'=742rpm;700;300 'corsairpsu_psu_fan'=612rpm;700;300
```

**The same check when the power supply's fan has failed:**

The driver flags the fan and has no reading for it, so the check reports
`unknown` rather than a number, and writes no perfdata for it.

```
check_sensors "filter=type = 'fan' and (rpm > 0 or fault = 1)" "warning=rpm < 700" "critical=rpm < 300 or fault = 1"
CRITICAL: corsairpsu_psu_fan: unknown RPM|'nct6798_fan1'=1180rpm;700;300 'nct6798_fan2'=742rpm;700;300
```

**A fan that must never stop:**

The filter above drops a fan once it reads 0, so name the ones whose failure
you are watching for. `rpm` has no value on a voltage or a clock, so those
rows cannot trip the threshold.

```
check_sensors "critical=label = 'fan3' and rpm < 300 or fault = 1"
CRITICAL: nct6798_fan3: 0 RPM
```

**A voltage rail held to a tolerance (ATX allows ±5% on +12V):**

```
check_sensors "filter=label = '+12V'" "warning=voltage < 11.6 or voltage > 12.4" "critical=voltage < 11.4 or voltage > 12.6 or fault = 1"
CRITICAL: corsairpsu_+12V: 11.35 V|'corsairpsu_+12V'=11.35V;11.6;11.4
```

**Every rail against the chip's own limits (Linux):**

`limit_state` compares the reading with the `low_limit` and `high_limit` the
driver publishes; a rail without limits is `ok`.

```
check_sensors "filter=type = 'voltage'" "warning=limit_state != 'ok'" "detail-syntax=${name}: ${voltage} V is ${limit_state} (${low_limit}..${high_limit})"
WARNING: corsairpsu_+12V: 11.35 V is low (11.4..12.6)
```

**Trust the chip's alarm flags (Linux, on hardware whose firmware sets the limits):**

```
check_sensors "warning=alarm = 1"
OK: All 12 sensor(s) seem ok.
```

**One device, in your own words:**

```
check_sensors "filter=chip = 'corsairpsu'" "top-syntax=${list}" "detail-syntax=${label}=${value}${unit}"
psu fan=612RPM, +12V=12.093V, +5V=5.031V, +3.3V=3.312V
```

**Clocks:**

```
check_sensors "filter=type = 'clock'" "warning=clock > 2000" show-all=true
OK: amdgpu_sclk: 300 MHz|'amdgpu_sclk'=300MHz;2000
```

**Over NRPE against a remote host:**

```
check_nrpe --host 192.168.56.103 --command check_sensors --arguments "filter=type = 'fan' and (rpm > 0 or fault = 1)" "critical=rpm < 300 or fault = 1"
OK: All 3 sensor(s) seem ok.|'nct6798_fan1'=1180rpm;;300 'nct6798_fan2'=742rpm;;300 'corsairpsu_psu_fan'=612rpm;;300
```
