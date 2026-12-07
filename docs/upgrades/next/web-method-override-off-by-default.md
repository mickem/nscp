---
icon: "💥 🔒"
modules: [WEBServer]
action: conditional
---
**`X-HTTP-Method-Override` is ignored unless you turn it on.** Only if a client of the REST API sends the header to tunnel `PUT`/`DELETE` through `GET`/`POST`. The header let a request that a proxy or WAF allowed as a `GET` reach routes it meant to block, so it is now off by default and the request is served with the method it was sent with. To keep the old behaviour, set it under the web server:

```ini
[/settings/WEB/server]
allow method override = true
```

The setting is read at startup. See the [security notice](../security/notices.md#forwarded-client-requests-method-override-listener-connection-limits-and-module-dll-search-hardened).
