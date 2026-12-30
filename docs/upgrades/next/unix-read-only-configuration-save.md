---
icon: "🔧 🔒"
modules: [WEBServer, core, packaging]
action: conditional
---
**Saving from the web UI on Linux and macOS: the agent says it cannot, stages
the change, and can be allowed to.** The packages install `nsclient.ini`
readable but not writable by the service account, so a *Save* in the web UI
failed with an I/O error and the change was lost at the next restart. Now
`GET /api/v2/settings/status` reports `"writable": false` with the file and the
reason, the web UI says so up front, and a save writes the configuration to
`/var/lib/nsclient/nsclient.ini.pending` for `sudo nscp settings
--apply-pending` to install. `sudo nscp settings --service-writable on` lets the
agent save by itself, and survives package upgrades. **A script that calls
`POST /api/v2/settings/command` with `save` on such a host now gets `409` with
`"status": "read-only"` where it got `500`**. Windows is unaffected. See
[Saving configuration from the web UI](installing.md#saving-configuration-from-the-web-ui)
and the
[security notice](../security/notices.md#letting-the-service-account-save-its-configuration-is-an-explicit-choice-on-unix).
