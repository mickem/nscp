---
title: "Discovery: a new admin-only API that tells its caller what is on the host"
fixed_in: next
severity: "Informational"
modules: [WEBServer, CheckSystem]
action: conditional
---
The new [discovery API](../api/rest/discovery.md) answers named *probes* about
the host the agent runs on - in this release the performance counters
(`pdh.counters`), later what is installed and running and what a saved
database login can see. That is more than an inventory reader should learn,
and a probe makes the agent do work (a PDH enumeration, later a connection or
a directory walk), so the design keeps it to what an administrator could
already find out:

- **Its own grant.** Both endpoints need `discovery.run`. Only the built-in
  `full` role (`*`) holds it; `facts.get` does not imply it, and grants are
  matched segment by segment, so no existing wildcard short of `*` covers it.
- **No arguments.** A probe takes no host, path or credential: it reads what
  the module's saved settings say, or nothing. A caller cannot point the
  agent's login at a server of its choosing through discovery. The one thing
  a caller may add is `module`, which only picks *which loaded module's*
  saved settings answer when a module is loaded twice under two aliases; it
  names a module the operator configured, never a target.
- **No guessing.** When several loaded modules answer a probe and the caller
  names none, the agent answers `409` with the choices rather than run it on
  one of them - including when one of them could not say which probes it
  answers.
- **One run at a time.** A probe already running on a module answers `429`
  rather than queueing a second run behind the first; the same probe on a
  different instance may run meanwhile.
- **Nothing kept, nothing sent.** A probe's answer is never written to the
  fact document, a state report or a fleet upload, and is not logged.
- **REST and the local console only.** NRPE, NSCA and the other check
  transports cannot run a probe.

The performance counter list this replaces was served at
`/api/v2/metadata/counters` under `metadata.get.counters`; that route is gone,
so a role that held only that grant no longer sees the counter list.

**What to do:** nothing on a default install. A custom role that should see
the counter picker in the web UI needs `discovery.run` - give it only to roles
that may learn what runs on the host.
