---
title: "WEB: reading the log was enough to clear it for everyone"
fixed_in: next
severity: "Low"
modules: [WEBServer]
action: none
---
`DELETE /api/v2/logs/status` emptied the web server's in-memory log for every
user, but only asked for `logs.list`, the grant to read it. `DELETE /api/v2/logs`,
which did the same, asks for `logs.delete`. So a user who was only meant to read
the log could remove entries, including errors about their own rejected requests,
before anyone else saw them in the web UI or over REST. The agent's log file was
never affected.

Clearing the log now only changes what the calling session sees. Nothing is
removed, so no user can hide an entry from another, whichever grant they have.

**What to do:** nothing.
