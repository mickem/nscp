---
title: "WEB: the key descriptions gave out the admin password hash"
fixed_in: next
severity: "Low"
modules: [WEBServer, core]
action: conditional
---
**Not reachable without logging in, and a default setup is not affected.** Only
a web user who is already logged in, with a role that holds `settings.get`,
could read the value. On an agent whose only web user is `admin` that is the
administrator reading their own password hash. A role granted `*` or
`settings.put` gains nothing either: it can already set the admin password.
None of the other built-in roles (`client`, `monitoring`, `restricted`,
`metrics`) holds `settings.get`.

So this concerns an agent where somebody added a role that can read the
settings without being able to change them, `settings.get` without
`settings.put`, and gave it to a user who is not meant to be an administrator.

`GET /api/v2/settings/descriptions` masks the value of a password key as `***`,
but it also returns each key's registered default, and a default was not masked.
When the agent starts with a shared password under `/settings/default` and no
`[/settings/WEB/server/users/admin]` section on disk, `WEBServer` creates the
`admin` user from that password, and it registered the user's `password` key
with the stored value as its default. So the response carried the admin's
`pbkdf2-sha256$…` hash in `default_value`, next to a `value` of `***`, and such
a user could try to recover the password from it offline. On a build without
password hashing the default was the password itself. An agent whose
configuration already holds the `admin` section, which is what
`nscp web install` writes, did not register the hash.

The key is now registered without a default, and the descriptions leave out the
default of every key whose value they mask, whatever a module registered.

**What to do:** nothing on an agent where `admin` is the only web user, or
where every other user's role lacks `settings.get`. If a user who is not an
administrator has a role with `settings.get`, and the configuration had a shared
password but no `admin` user section, change the password with
`nscp web password --set <password>`.
