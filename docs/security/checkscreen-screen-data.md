---
title: "CheckScreen: what the agent reads from the console screen"
fixed_in: next
severity: "Informational (new experimental module, not loaded by default)"
modules: [CheckScreen]
action: none
---
The new `CheckScreen` module reads the screen of the physical console, which
no check did before. No vulnerability is involved; this notice says what it
reads, where it goes and who can reach it.

- **No screenshot leaves the device.** Check output holds numbers and window
  metadata only. Every region is reduced to a 32×32 grid of colours in the
  capture helper, and only that grid crosses into the agent. Learned
  references are those grids, stored in `${data-path}/screen-references.txt`;
  a grid that coarse cannot be turned back into readable screen content.
  The only command that writes an image is `nscp screen --snapshot`, run
  locally, to a file the operator names.
- **Learning and snapshots are not checks.** `nscp screen` is a command
  line: no query - over NRPE, the REST query endpoints or any other protocol -
  can learn a reference or take a snapshot. The one remote path is the web
  console's `exec CheckScreen ...`, which needs the `console.exec` grant; that
  grant already runs arbitrary commands on the host, so it adds no reach.
- **The helper only observes.** `nscp-screen-helper.exe` has no input-injection
  code, no network code and no settings; it captures, lists windows and exits.
  The agent starts it in the console session with the logged-in user's token
  (`WTSQueryUserToken` and `CreateProcessAsUser`, the mechanism the
  `CheckExternalScripts` `session` option uses), so it runs with that user's
  rights: launching it is not an elevation. It needs the agent to run as
  LocalSystem.
- **Helper output is untrusted input.** The helper runs as whoever is logged
  in at the console, so the agent validates everything it reads back -
  header, trailer, counts, field lengths, numeric ranges and the signature
  format - and refuses anything else.
- **Window titles can be sensitive.** `check_window` reports the title and
  owning executable of every visible window on the console (a document name,
  a customer's name in a browser tab) to anyone allowed to run checks on the
  agent.

**What to do:** nothing; the module is not loaded unless enabled. Where it is,
restrict who may run `check_window` the way you restrict any other check.
The references file takes the permissions of the folder `${data-path}` points
at.
