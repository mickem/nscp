---
title: "Letting the service account write nsclient.ini is an explicit choice on Unix"
fixed_in: next
severity: "Informational"
modules: [WEBServer, core, packaging]
action: conditional
---
Since 0.22.0 the Linux packages (and the macOS package since it exists) install
`nsclient.ini` so that the service account reads it and cannot write it. That
keeps a caller who reaches the agent - a web user with `settings.put`, or code
that comes to run as the service account - from making a change that outlives
the process: enabling a module, or defining an external script, that the agent
runs from then on. It also meant the web UI could not save anything.

This release keeps that default and adds one way around it, which needs root
on the host:

* **`nscp settings --service-writable on`** makes the file `0660` for the
  service account's group and records the choice in `.service-writable` beside
  it, which the post-install scripts read on upgrade. From then on a web user
  with `settings.put`, and anything running as the service account, can change
  what the agent runs. `off` takes it away again.

The status endpoint now tells a caller with `settings.get` that the
configuration is read-only and where it is; the path was already part of the
same answer (`context`).

**What to do:** nothing, unless you turn `--service-writable on`. If you do,
treat the `settings.put` grant and the web admin password as equivalent to
being the service account on that host.
