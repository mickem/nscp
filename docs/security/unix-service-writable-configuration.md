---
title: "Letting the service account save its configuration is an explicit choice on Unix"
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

This release keeps that default and adds three ways around it, each of which
needs root on the host:

* **A save is staged, not written.** The agent writes the configuration it
  would have saved to `nsclient.ini.pending` in its state directory, mode
  `0600`, created anew each time rather than opened, so a link planted under
  that name is replaced and not followed. `nscp settings --apply-pending`, run
  as root, installs it: it reads the staged file without following a link and
  refuses anything but a regular file, lists the keys it changes (names, never
  values), keeps the owner and mode of the file it replaces, and refuses when
  `nsclient.ini` was edited after the staging. **The staged file is written by
  the service account, so applying it is trusting what the agent was told to
  save - look at `--dry-run` first.**
* **`nscp settings --service-writable overlay`** leaves the file as it is
  and adds `[/overlay] file = ...` to it. The agent then saves to that file -
  in its state directory, created `0600` - and reads it laid over
  `nsclient.ini`, the overlay winning. Whether there is an overlay, and where,
  is read from `nsclient.ini` alone, so the service account cannot give itself
  one. Once there is one, though, it can hold anything `nsclient.ini` can:
  **this is the writable file with better housekeeping, not a restricted
  one**, and an `nscp` command run as root reads the overlay as well.
* **`nscp settings --service-writable on`** makes the file `0660` for the
  service account's group and records the choice in `.service-writable` beside
  it, which the post-install scripts read on upgrade. From then on a web user
  with `settings.put`, and anything running as the service account, can change
  what the agent runs. `off` takes it away again.

The status endpoint now tells a caller with `settings.get` that the
configuration is read-only and where it is; the path was already part of the
same answer (`context`).

**What to do:** nothing, unless you turn `--service-writable` to `overlay` or
`on`. If you do,
treat the `settings.put` grant and the web admin password as equivalent to
being the service account on that host, and review what `--apply-pending
--dry-run` lists before applying a configuration somebody else staged.
