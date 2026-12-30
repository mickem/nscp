---
icon: "🔒"
modules: [WEBServer, core]
action: conditional
---
**The key descriptions no longer give out the admin password hash.** Change the
web password if a user other than the administrator holds `settings.get` or `*` and
the agent's configuration had a shared password but no
`[/settings/WEB/server/users/admin]` section. `GET /api/v2/settings/descriptions`
returned the hash as the `default_value` of that user's `password` key; the
default of a key whose value is masked is now left out. See the
[security notice](../security/notices.md#web-the-key-descriptions-gave-out-the-admin-password-hash).
