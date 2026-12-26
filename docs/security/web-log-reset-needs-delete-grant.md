---
title: "WEB: reading the log was enough to clear it"
fixed_in: 0.30.0
severity: "Low"
modules: [WEBServer]
action: conditional
---
`DELETE /api/v2/logs/status` empties the web server's in-memory log for every
user, but only asked for `logs.list`, the grant to read it. `DELETE /api/v2/logs`,
which does the same, asks for `logs.delete`. So a user who was only meant to read
the log could remove entries, including errors about their own rejected requests,
before anyone else saw them in the web UI or over REST. The agent's log file was
never affected, and of the built-in roles only `full` has `logs.list`.

Both now ask for `logs.delete`.

**What to do:** nothing, unless users of a custom role with `logs.list` should be
able to clear the log. Then add `logs.delete` to that role.
