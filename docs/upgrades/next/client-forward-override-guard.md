---
icon: "🔒"
modules: [NRPEClient, NSCAClient, NSCANgClient, NSCPClient, NRDPClient, IcingaClient, SMTPClient]
action: conditional
---
**Forwarded requests may no longer move a configured target.** Only if you relay queries or results through a client module (`forward_*` commands, or a header that names a different address, transport security or credentials for a configured target). Those requests used to bypass the host-override guard that ordinary client commands are held to; they are now refused with the same message (for example `the request changed address`). Point such a request at a target configured with the address you want instead. Ordinary passive submissions (Scheduler, NSCA, NRDP) are unaffected. See the [security notice](../security/notices.md#forwarded-client-requests-method-override-listener-connection-limits-and-module-dll-search-hardened).
