---
title: "WEB: the key descriptions gave out the admin password hash"
fixed_in: next
severity: "Medium"
modules: [WEBServer, core]
action: conditional
---
`GET /api/v2/settings/descriptions` masks the value of a password key as `***`,
but it also returns each key's registered default, and a default was not masked.
When the agent starts with a shared password under `/settings/default` and no
`[/settings/WEB/server/users/admin]` section on disk, `WEBServer` creates the
`admin` user from that password, and it registered the user's `password` key
with the stored value as its default. So the response carried the admin's
`pbkdf2-sha256$…` hash in `default_value`, next to a `value` of `***`. On an
agent whose shared password is still in clear text the hash is of that password,
and on a build without password hashing the default was the password itself.

Anyone with the `settings.get` grant could read it and try to recover the
password offline. That is every role granted `*` (the built-in `full`, and
`legacy = *` or `view = *` where an older configuration still has them), the
role `nscp ncpa install --web-user` creates, and any custom role that lists the
grant. An agent whose configuration already holds the `admin` section, which is
what `nscp web install` writes, did not register the hash.

The key is now registered without a default, and the descriptions leave out the
default of every key whose value they mask, whatever a module registered.

**What to do:** if the agent has web users other than the administrator whose
role holds `settings.get` or `*`, and its configuration had a shared password but no `admin`
user section, change the password with `nscp web password --set <password>`.
