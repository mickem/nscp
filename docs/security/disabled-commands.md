---
title: "Single checks can be removed from an agent"
fixed_in: next
severity: "Hardening (opt-in)"
modules: [core]
action: none
---
Enabling a module made every check it provides reachable by every caller
allowed to run commands. The only way to narrow that was the
[permission policy](../concepts/permissions.md), which is an allow-list per
caller and leaves the command in place for whoever is granted it.

`[/settings/core] disabled commands` removes named checks from the agent's
command registry instead. A disabled command does not resolve for any caller
or transport, is not listed, and is answered like a command that does not
exist, so the reply does not reveal that it was removed. It applies to
commands registered by modules, external scripts, aliases and scripts alike,
and is in force before the first module is loaded.

It covers check commands (queries). The exec surface (`nscp <module> …`,
script management) is governed by `[/settings/permissions] allow exec`.

**What to do:** nothing required. To reduce what an agent exposes, list the
checks it should not offer, see
[Removing single checks](../concepts/settings.md#removing-single-checks).
