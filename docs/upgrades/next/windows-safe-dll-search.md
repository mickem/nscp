---
icon: "🔒"
modules: [core]
action: conditional
---
**Windows: module DLLs are loaded with the safe DLL search order.** Only if you run a third-party module whose dependencies sit on `PATH` or in the service's working directory rather than next to the module or in the system folders. Such a module still loads, but the log says `Module <name> needed the legacy DLL search order`; move its dependencies next to the module DLL. See the [security notice](../security/notices.md#forwarded-client-requests-method-override-listener-connection-limits-and-module-dll-search-hardened).
