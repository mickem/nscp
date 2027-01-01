---
icon: "🔧 🔒"
modules: [WEBServer, core, packaging]
action: conditional
---
**Saving from the web UI on Linux and macOS: the agent says it cannot, and can
be allowed to.** The packages install `nsclient.ini` readable but not writable
by the service account, so a *Save* in the web UI fails and the change is lost
at the next restart. Now `GET /api/v2/settings/status` reports `"writable":
false` with the file and the reason, and the web UI says so before you change
anything. `sudo nscp settings --service-writable on` lets the agent write its
configuration, and survives package upgrades; `off` takes it away again, and
purging or removing the package forgets the choice. Nothing changes unless you
turn it on. Windows is unaffected. See
[Saving configuration from the web UI](installing.md#saving-configuration-from-the-web-ui)
and the
[security notice](../security/notices.md#letting-the-service-account-write-nsclientini-is-an-explicit-choice-on-unix).
