---
icon: "🔧 🔒"
modules: [core, WEBServer]
action: none
---
**Settings can be overridden from the agent's environment.** Nothing to do
unless you want it. A key under `/settings` that is read by name now takes its
value from an environment variable named after it when the agent is started
with one: `allowed hosts` in `[/settings/NRPE/server]` is
`NSCP_SETTINGS_NRPE_SERVER_ALLOWED_HOSTS`. The variable wins over the settings
store, is read once at startup, is never written to the store, and is removed
from the agent's own environment so external scripts do not inherit it. It
cannot add entries to sections that are read by listing them (modules, scripts,
aliases, targets), and `/modules`, `/includes` and `/paths` cannot be
overridden. The web UI shows an overridden key read-only with the name of the
variable, `GET /api/v2/settings/descriptions` reports it as `overridden_by`,
and a `PUT` of such a key is refused. `nscp settings --validate` and the
startup report flag a variable that overrides nothing. If your agent already
runs with variables starting with `NSCP_SETTINGS_` for some other purpose, they
are now read as settings. See
[Overriding a setting from the environment](../concepts/settings.md#overriding-a-setting-from-the-environment)
and the
[security notice](../security/notices.md#settings-can-be-overridden-from-the-agents-environment).
