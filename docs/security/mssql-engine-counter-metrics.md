---
title: "CheckMSSQL samples the configured SQL Server in the background and publishes its engine counters as metrics"
fixed_in: next
severity: "Informational"
modules: [CheckMSSQL]
action: conditional
---
Not a vulnerability: a new default that changes when the agent authenticates
to SQL Server and who can read what it finds there.

- **A recurring login.** With `CheckMSSQL` loaded and `metrics` left at its
  default (`true`), a thread of the module logs in to the server configured
  under `[/settings/mssql]` every `metrics interval` (60 seconds) and reads
  `sys.dm_os_performance_counters`. It uses the configured connection only -
  Windows integrated authentication as the agent's account, or the configured
  SQL login - exactly as the facts round does. No request can redirect it:
  the sampler takes no `server=`, `target=` or `user=`, and the servers under
  `[/settings/mssql/targets]` are not sampled. Previously the module
  authenticated only when a check, a facts round or a discovery probe ran.
  Where the login is refused, SQL Server records each attempt in its error
  log; the sampler backs off to one attempt per 15 minutes.
- **Counters readable without running a check.** The buffer cache hit ratio,
  page life expectancy and the batch, compilation, lazy write, deadlock, lock
  wait and latch wait figures are now in the agent's metrics. A principal
  with `metrics.list` or `openmetrics.list` (the `metrics` and `monitoring`
  roles) can read them without being allowed to run `check_mssql_counters`,
  and a configured metrics submitter (Graphite, collectd, Elastic, ...) sends
  them off the host. They are aggregate workload figures: no database, login,
  query text or host name is published, and no label carries the server name.

**What to do:** nothing if you want the metrics. If workload figures for this
instance should not be readable by metrics-only principals or leave the host
through a submitter, or the agent should not log in to SQL Server unprompted,
set `metrics = false` under `[/settings/mssql]`. See the
[upgrade note](../setup/upgrading.md).
