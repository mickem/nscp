---
title: "Hardware sensors are read from a local web server by default"
fixed_in: 0.30.2
severity: "Low"
modules: [CheckSystem]
action: conditional
---
`check_sensors` on Windows reads its fan, voltage and clock readings from a
helper, LibreHardwareMonitor. Current releases of the helper publish them only
through a web server on port 8085, so the check now asks
`http://127.0.0.1:8085/data.json` when the helper's WMI provider gives
nothing. The address is the new setting `web server url` in
`[/settings/system/windows/sensors]`.

The agent does not verify what answers there. Port 8085 is not a privileged
port: while LibreHardwareMonitor is not running, any local user can listen on
it and answer with readings of their own, which the check then reports. If
`web server user` and `web server password` are set, they are sent to
whatever answers, unencrypted. They are never part of the check's output:
an address written as `http://user:password@host/` is refused without being
repeated, and messages show only the host, port and path of the address.
Nothing but sensor readings is taken from the
answer: the document is size-limited, parsed as data and never executed, and
the request is made only when `check_sensors` runs.

The WMI provider older releases have cannot be imitated this way — registering
one needs administrator rights — which is why this is new with the web server.

**What to do:** nothing on a host that runs LibreHardwareMonitor with its web
server on, or that has only trusted local users. Where local users are not
trusted and the helper is not used, set `web server url` to empty; where it
is used, make sure the helper is always running (a scheduled task at startup),
and prefer not to configure a password for it.
