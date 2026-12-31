---
icon: "🔧"
modules: [WEBServer]
action: conditional
---
**The web `admin` user is no longer seeded before there is a password to give it.** `WEBServer` creates
`[/settings/WEB/server/users/admin]` from `/settings/default/password` whenever it loads and finds no such section, and
`nscp settings --set` loads the enabled modules too. A configuration built one key at a time with the module enabled
*before* the password was written (`nscp settings --path /modules --key WEBServer --set enabled`, then
`--path /settings/default --key password --set …`) therefore got an `admin` section holding `role = full` and no
password. Because the section then existed, no later start seeded it, and `admin` was refused with 403 whatever the
shared password said. The section is now only written once a password is set, so the order of those commands no longer
matters. `nscp web install` always wrote the whole row and is unaffected.

A section that is already missing its password is **not** filled in from the shared one - it is your configuration, and
an account that cannot log in is not turned into one that can behind your back. The agent logs
`WEB user 'admin' has no password and cannot log in` at startup instead (also when `/settings/default/password` is not
set at all). If you see it, set the password:

```
nscp web password --set <password>
```

or, to leave `/settings/default/password` as it is, `nscp web password --set <password> --only-web`. Agents running
with `disable admin user = true` are unaffected and log nothing.
