---
title: "Discovery: a new admin-only API that tells its caller what is on the host"
fixed_in: 0.28.0
severity: "Informational"
modules: [WEBServer, CheckSystem, CheckMSSQL, CheckMySQL, CheckExternalScripts, PythonScript, LUAScript]
action: conditional
---
The new [discovery API](../api/rest/discovery.md) answers named *probes* about
the host the agent runs on. In this release:

| Probe | What it tells its caller |
|---|---|
| `pdh.counters` | the performance counters on the host |
| `mssql.instances` | the SQL Server instances installed, with version and edition |
| `mssql.databases`, `mysql.databases` | the databases the configured login can see |
| `scripts.external`, `scripts.python`, `scripts.lua` | the file names under the configured script root |
| `host.services`, `host.software` | every service on the host and whether it runs, and every installed package with its version |

`GET /api/v2/discovery/recommendations` runs the last two and answers which
modules fit the host, so it tells its caller the same and sits behind the
same grant.

That is more than an inventory reader should learn, and a probe makes the
agent do work (a PDH enumeration, a database connection, a
package-manager query or a directory walk), so the design keeps it to what an administrator could
already find out:

- **Its own grant.** Every endpoint needs `discovery.run`. Only the built-in
  `full` role (`*`) holds it; `facts.get` does not imply it, and grants are
  matched segment by segment, so no existing wildcard short of `*` covers it.
- **No arguments.** A probe takes no host, path or credential: it reads what
  the module's saved settings say, or nothing. A caller cannot point the
  agent's login at a server of its choosing through discovery. The one thing
  a caller may add is `module`, which only picks *which loaded module's*
  saved settings answer when a module is loaded twice under two aliases; it
  names a module the operator configured, never a target.
- **The configured connection, the configured folder.** The database probes
  connect with the connection saved under `[/settings/mssql]` or
  `[/settings/mysql]`, never one a request describes, so they reach no server
  the checks could not. `mssql.instances` reads the registry and logs in to
  nothing. The script probes list the configured script root by file name,
  leave `lib` helpers out, and name nothing above the root; they never read a
  file's contents.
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
