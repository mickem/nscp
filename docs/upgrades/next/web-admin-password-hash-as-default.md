---
icon: "🔒"
modules: [WEBServer, core]
action: conditional
---
**The key descriptions no longer give out the admin password hash.** Change the
web password if a user other than the administrator holds `settings.get` and
the agent's configuration had a shared password but no
`[/settings/WEB/server/users/admin]` section. `GET /api/v2/settings/descriptions`
returned the hash as the `default_value` of that user's `password` key; a
password key is now described without a default. See the
[security notice](../security/notices.md#web-the-key-descriptions-gave-out-the-admin-password-hash).
