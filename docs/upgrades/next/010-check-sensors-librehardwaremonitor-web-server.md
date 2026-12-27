---
icon: "🌀 🔒"
modules: [CheckSystem]
action: conditional
---
**`check_sensors` reads current LibreHardwareMonitor releases, through their
web server.** Only for Windows hosts that run `check_sensors`.
LibreHardwareMonitor's current releases no longer have the WMI provider the
check reads, so on a host running one the check was `UNKNOWN: No hardware
sensors found` and blamed a helper that "is not running". The check now also
reads the helper's remote web server: switch it on in LibreHardwareMonitor
(*Options → Remote Web Server → Run*) and the check finds it, with nothing to
configure in the agent. A helper whose WMI provider still answers is read as
before — though a newer LibreHardwareMonitor knows more hardware, and on a
recent board an old one may report the graphics card and nothing of the
motherboard.

The address is a new setting, with a user and password for a web server that
requires authentication:

```ini
[/settings/system/windows/sensors]
web server url = http://127.0.0.1:8085/data.json
```

That default means the check asks the loopback interface whenever the WMI
provider gives nothing, and trusts what answers. On a host with untrusted
local users that does not run the helper, set `web server url` to empty; see
the
[security notice](../security/notices.md#hardware-sensors-are-read-from-a-local-web-server-by-default).
A host with no helper at all takes about two seconds longer to answer its
`UNKNOWN`, the time Windows spends on a refused connection.

A name shared by sensors of different types now ends in the type. Current
processors label a core's clock and its voltage alike, which the check used to
tell apart with a number (`... P-Core #1` and `... P-Core #1-1`); they are now
`... P-Core #1 clock` and `... P-Core #1 voltage`. Only such names change, on
either interface; update a filter, a threshold or a perfdata consumer that
names one.

The reason given with `No hardware sensors found` is reworded to say what each
interface answered (`LibreHardwareMonitor's WMI provider is not registered, its
web server at ... could not be read (...), ...`) rather than "is not installed"
and "is not running", which were wrong for a helper that runs without a WMI
provider. Anything matching on the old wording needs the new one. See
[check_sensors](../reference/check/CheckSystem.md#check_sensors).
