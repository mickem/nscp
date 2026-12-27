#### About `check_sensors`

`check_sensors` reports the readings of the motherboard's monitoring chips,
one record per sensor: fan speeds, voltage rails and clocks. It is the check
for the two hardware failures a thermal check only sees after the fact — a fan
that has stopped and a rail that is drifting.

Every record has a `type` (`fan`, `voltage` or `clock`) and a reading. The
reading is available under two names:

- `value` (with `unit`: `RPM`, `V` or `MHz`) is the reading whatever the type,
  for the message: `${name}: ${value} ${unit}`.
- `rpm`, `voltage` and `clock` are the reading **only on a sensor of that
  type** and have no value on the others. That is what makes a threshold safe
  to write without a filter: `warning=rpm < 500` cannot trip on a 12 V rail,
  because a rail has no `rpm`. These three are also the perfdata, one metric
  per sensor, whether or not a threshold names them.

Temperatures are [`check_temperature`](#check_temperature)'s, and the per-core
CPU clock on Linux is [`check_cpu_frequency`](#check_cpu_frequency)'s.

##### There is no default worth trusting, so there is almost none

The only default threshold is `critical=fault = 1`: the chip reports the
sensor itself as failed or disconnected. Everything else depends on the board:

- An **unpopulated fan header reads 0 RPM** on nearly every board, and a
  semi-passive fan stops on purpose. `rpm = 0` is not a failure until you say
  which fan it is.
- The nominal value of a rail is not something the sensor knows. `in3` reading
  1.65 V is healthy if the board halves the 3.3 V rail before measuring it.
- The chip's own `alarm` flag compares against limits that nobody configured
  on most desktop boards, and then fires on perfectly good readings. On a
  server whose firmware sets the limits it is the best signal there is — which
  is why it is a keyword and not a default.

So the useful shape is: look at what the host reports (`check_sensors
show-all=true`), then pin the sensors that matter by `label` or `name`.

```
check_sensors "filter=type = 'fan' and (rpm > 0 or fault = 1)" "warning=rpm < 600" "critical=rpm < 300 or fault = 1"
check_sensors "filter=label = '+12V'" "warning=voltage < 11.6 or voltage > 12.4" "critical=voltage < 11.4 or voltage > 12.6 or fault = 1"
```

The first filters the empty headers out and then holds every fan that is
turning to a floor. A fan that stops altogether drops out of that filter, so
pin the ones that must turn by name instead when that is the failure you are
after: `critical=label = 'fan1' and rpm < 300`.

Two things to carry into every threshold of your own:

- **Your `critical` replaces the default**, it does not add to it. Keep
  `or fault = 1` in it, as above, or a sensor the chip reports as failed goes
  unnoticed again.
- **A failed sensor may have no reading at all.** It is then reported with
  `value` `unknown` and no `rpm`, `voltage` or `clock`, and no comparison on
  those is true of it — neither `rpm < 300` nor `rpm > 0`. That is why the
  filter above says `rpm > 0 or fault = 1`: a filter on the reading alone
  would drop exactly the fan that died. Such a sensor has no perfdata; nothing
  is invented for it.

##### Limits and alarms (Linux)

Where the hwmon driver publishes them, the chip's limits are `low_limit` and
`high_limit` (in the sensor's own unit; they render as `none` and match no
numeric comparison when the chip has none). They are the warning limits
(`_min`, `_max`); on a chip that only has critical limits (`_lcrit`, `_crit`),
as many power-supply and PMBus drivers do, they are those. Three keywords put them to work:

- `alarm` is 1 when the **chip** flags the reading as outside its limits (one
  of `_alarm`, `_min_alarm`, `_max_alarm`, `_lcrit_alarm` or `_crit_alarm` is
  set).
- `limit_state` is the **agent's** comparison of the reading with `low_limit`
  and `high_limit`: `low`, `high` or `ok`. It is for chips that publish limits
  but no alarm flag, and is `ok` when the chip has no limits and `unknown`
  when the sensor has no reading.
- `fault` is 1 when the chip reports the sensor as failed (`_fault`). A
  faulted channel is reported even when its reading cannot be read; it then
  has no reading (see above).

The filter engine does not compare the reading with another keyword, so
`voltage < low_limit` is not something you can write — `limit_state = 'low'`
is that comparison.

##### Windows needs a helper

Windows has no interface of its own to the Super I/O chip, and the agent does
not ship a kernel driver. `check_sensors` reads
[LibreHardwareMonitor](https://github.com/LibreHardwareMonitor/LibreHardwareMonitor),
which has to be **running** on the host — as a scheduled task at startup,
typically, and elevated, or it cannot reach the chips. The agent neither
installs nor starts it. There are two ways in, and which one works depends on
the helper's version:

- **The remote web server** is all that current releases have. Switch it on in
  LibreHardwareMonitor (*Options → Remote Web Server → Run*) and the check
  finds it: the agent asks `http://127.0.0.1:8085/data.json`, which is where
  the helper listens unless you change its port.
- **The WMI provider** (namespace `root\LibreHardwareMonitor`) is what older
  releases have. It is asked first, so a host running one keeps working with
  the web server off. The older OpenHardwareMonitor
  (`root\OpenHardwareMonitor`) is read the same way, last.

A newer release knows more hardware — on a recent board an old one may see
the graphics card and nothing of the motherboard — so run a current
LibreHardwareMonitor with its web server on unless you have a reason not to.

The address, and the credentials for a web server set to require
authentication, are settings:

```ini
[/settings/system/windows/sensors]
; the default; set it to empty to never ask the web server
web server url = http://127.0.0.1:8085/data.json
web server user =
web server password =
```

The user and password go in their own keys, not in the address: a url of the
form `http://user:password@host/` is refused, and the check says so without
repeating it. No message shows the address as it was written, only its host,
port and path, so a query string stays out of the check's output too.

The web server's readings are the text its own page shows, formatted in the
language of the user LibreHardwareMonitor runs as (`1,248 V`); the check reads
either decimal separator.

The agent trusts whatever answers at the address. While LibreHardwareMonitor
is not running, any local user can listen on port 8085 instead and answer
with readings of their own — and is sent the user and password, when you have
set them. On a host with untrusted local users that does not run the helper,
set `web server url` to empty.

What the helper does not have, the check cannot report: there are no limits
and no alarm or fault flags on Windows, so `low_limit` and `high_limit` have
no value, `alarm` and `fault` are always 0 and the default threshold never
fires. Thresholds on `rpm`, `voltage` and `clock` are the whole check there.
The helper's `Clock` sensors are where the per-core and bus clocks come from.

##### No sensors is UNKNOWN, with the reason

A host without sensors does not reach the filter: the check answers
`UNKNOWN: No hardware sensors found: <why>` — no hwmon device (a virtual
machine, or no driver loaded for the chip), or what each of the helper's
interfaces answered. A LibreHardwareMonitor that is running but has no WMI
provider reads as `LibreHardwareMonitor's WMI provider is not registered` (or
`publishes no sensors`, where an older copy left its namespace behind)
followed by what its web server answered: switch the web server on. That is permanent on a VM or a cloud instance, so enable the
check where there is hardware to read. A filter that matches none of the
sensors a host does have is the ordinary empty state, `UNKNOWN: No sensors
match the filter.` (change it with `empty-state`).

##### Naming is not portable

`name` is the chip and the sensor's label on it, made unique on the host:
`nct6798_fan1` on Linux (spaces become underscores, as in `check_temperature`),
`Nuvoton NCT6798D Fan #1` on Windows. A second chip of the same kind gets a
numeric suffix (`corsairpsu-1_fan1`), as does a second sensor with the same
label. On Windows, where a device labels sensors of different types alike (a
processor's `P-Core #1` is both a clock and a voltage), each of those names
ends in its type instead: `Intel Core Ultra 7 265KF P-Core #1 clock` and
`... P-Core #1 voltage`. `label` stays the helper's own (`P-Core #1`). Labels come from the driver or the helper and differ between boards,
kernel versions and helper versions, so a threshold that names a sensor belongs
to a hardware model, not to a fleet. `id` is the source's own identifier
(`hwmon2/fan1`, `/lpc/nct6798d/fan/0`); on Linux the `hwmon<N>` number can
change between boots, so prefer `chip` and `label`.

##### macOS

Always UNKNOWN (`No hardware sensors found: check_sensors is not supported on
macOS`): the SMC sensors are reachable only through private interfaces.
