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
agent whose shared password is still in clear text the hash is of that password.

Anyone with the `settings.get` grant could read it and try to recover the
password offline. Of the built-in roles only `full` has that grant; the role
`nscp ncpa install --web-user` creates has it too, and so may a custom role. An
agent whose configuration already holds the `admin` section, which is what
`nscp web install` writes, did not register the hash.

The key is now registered without a default, and the core no longer keeps a
default for any key a module declares as a password, whatever the module passes.

**What to do:** if the agent has web users other than the administrator that
hold `settings.get`, and its configuration had a shared password but no `admin`
user section, change the password with `nscp web password --set <password>`.
