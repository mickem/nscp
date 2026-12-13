---
icon: "📊"
modules: [CheckMSSQL]
action: none
---
**CheckMSSQL can publish the engine counters as metrics.** Nothing to do on
an existing install: it is off until switched on. With `metrics = true` under
`[/settings/mssql]`, the agent reads the counters `check_mssql_counters`
reports - buffer cache hit ratio, page life expectancy, the batch,
compilation, lazy write, deadlock and lock wait rates and the average latch
wait - in the background and publishes them under `mssql` on
`/api/v2/metrics` and `/api/v2/openmetrics` (`mssql_up`,
`mssql_last_success_age_seconds`, `mssql_counters_*`) and to the metrics
submitters (Graphite, collectd, ...):

```ini
[/settings/mssql]
metrics = true
```

While it is on, a thread of the module logs in to the configured server once
every `metrics interval` (60 seconds, new setting, at least 10) for as long
as the agent runs - the core gathers every module's metrics whether or not
anything reads them - as the agent's account or the configured SQL login, and
reads `sys.dm_os_performance_counters`, which needs `VIEW SERVER STATE`. A
server that cannot be read is retried less and less often (the wait doubles
per failure, up to 15 minutes), and `mssql_up` reads 0. A metrics read waits
at most 10 seconds for the login and 30 for the query - the defaults of
`timeout` and `query timeout`: lower settings are honoured, higher ones and 0
only apply to the checks. The counters are then
readable by anyone who may read the agent's metrics (`metrics.list`,
`openmetrics.list`), without the right to run the check. The rates are per
second over the interval and every value is a gauge; the
[CheckMSSQL reference](../reference/windows/CheckMSSQL.md#metrics) lists the
families. A settings reload applies the switch either way. The checks and the
fact sets are unchanged, and the module is still experimental.
