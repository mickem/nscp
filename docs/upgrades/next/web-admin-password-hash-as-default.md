---
icon: "🔒"
modules: [WEBServer, core]
action: conditional
---
**The key descriptions no longer give out the admin password hash.** Nothing to
do on a default setup, where `admin` is the only web user. Only a logged-in web
user whose role holds `settings.get` could read it, and none of the built-in
roles below `full` does. If you added a role with `settings.get` but not
`settings.put` for a user who is not an administrator, and the agent's
configuration had a shared password but no `[/settings/WEB/server/users/admin]`
section, change the web password. `GET /api/v2/settings/descriptions` returned
the hash as the `default_value` of that user's `password` key; the default of a
key whose value is masked is now left out. See the
[security notice](../security/notices.md#web-the-key-descriptions-gave-out-the-admin-password-hash).
