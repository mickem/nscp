---
title: "System health exposes the current check output to health.get"
fixed_in: next
severity: "Low"
modules: [core, WEBServer]
action: conditional
---
The core now keeps the current state of every check that passes through it, and
the WEB server serves it at `/api/v2/health` and on the web UI's dashboard. A
caller with the new `health.get` grant can see checks that *other* callers ran:
the name and command, the status, the first line of the output, who asked for
it, and - with `?all=true` - also those that came back OK. The grant is held by
the built-in `full` role alone. No other built-in role, and no existing custom
role, gets it without an operator adding it.

What is kept is limited:

* **Arguments** are never shown in full. Only the options the failed-check log
  keeps under `record arguments = safe` are, whatever that setting is, and none
  with `record arguments = none`. Checks are told apart by a hash of their
  arguments, which stays inside the agent.
* **A `password=` or `token=` pair echoed in the output** is redacted. A check
  that prints a secret in another form prints it here too.
* The state is in memory only, and capped by `max entries`.

The `health:degraded` and `health:restored` events name the failing checks and
their status, not their output or arguments. Whoever can read events
(`events.list`) sees those names, and a script that runs on every event is
given them.

A caller that may run or submit checks can change the overall status, by
running one that fails. A query that was refused by a permission rule does not
count. The status is for display and must not be used as an authorization or a
fail-over decision.

**What to do:** nothing on a default install. Treat `health.get` as "may read
the first output line of every check this agent runs" when granting it. Set
`enabled = false` under `[/settings/core/health]` to switch it off.
