---
title: "Module commands: an exec request names its caller, and a broadcast no longer reaches a declared command by accident"
fixed_in: 0.29.0
severity: "Informational"
modules: [core, WEBServer, PythonScript, LUAScript]
action: none
---
Hardening of the exec path (`nscp <module> <command>`, `core:simple_exec` in
scripts, the `/api/v2/scripts` endpoints). No vulnerability is known to have
been exploitable through it.

- **The caller is on the request.** An exec made through
  `core_helper::exec_simple_command`, the Lua and Python bridges or the WEB
  scripts API is stamped with the calling module, and the WEB scripts API adds
  the authenticated user. The core resolves the module from its own plugin
  list. A request a script or a .NET plugin composes itself (`Core.exec`,
  `core:exec`, `ICore.exec`) is restamped by the module hosting it, so it
  cannot name another module or user as its subject. With
  `[/settings/permissions] log allows = true` every exec is logged with its
  subject; the decision is still the single `allow exec` switch.
- **Only a declared command reaches a module that declares its commands.**
  For such a module (`WEBServer` in this release) the core resolves the
  command and answers an unknown one itself. A broadcast exec (`any`, `all`)
  runs a declared command only when the request names it as the command;
  a first argument that happens to spell one (`install`, say) is no longer
  taken for it.

**What to do:** nothing. Modules that have not been converted keep the
previous behaviour, including matching a broadcast on its first argument.
