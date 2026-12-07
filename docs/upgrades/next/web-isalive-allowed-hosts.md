---
icon: "🔒"
modules: [WEBServer]
action: conditional
---
**`/core/isalive` honours `allowed hosts`.** Only if something polls the legacy `/core/isalive` endpoint from an address outside `[/settings/WEB/server] allowed hosts`. It used to answer anyone; it now returns `403` to such a host, like every other route. Add the poller to `allowed hosts`. See the [security notice](../security/notices.md#forwarded-client-requests-method-override-listener-connection-limits-and-module-dll-search-hardened).
