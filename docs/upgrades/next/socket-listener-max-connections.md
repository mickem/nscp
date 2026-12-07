---
icon: "🔧 🔒"
modules: [NRPEServer, NSClientServer, NSCAServer, CheckMKServer]
action: conditional
---
**Socket listeners refuse connections beyond `max connections` (default 256).** Only if one listener really needs more than 256 connections open at once. The NRPE, NSClient, NSCA and Check_MK servers gained a `max connections` setting in their `server` section; a connection beyond it is closed straight away and logged as `Refused connection from <ip>: <n> connections are already open (max connections)` (rate-limited). Raise it if you see that line under normal load, or set `0` for no limit:

```ini
[/settings/NRPE/server]
max connections = 1024
```

See the [security notice](../security/notices.md#forwarded-client-requests-method-override-listener-connection-limits-and-module-dll-search-hardened).
