---
icon: "📊 🔒"
modules: [CheckMSSQL]
action: conditional
---
**CheckMSSQL publishes the engine counters as metrics, on by default.**
With `CheckMSSQL` loaded, the agent now reads the counters
`check_mssql_counters` reports - buffer cache hit ratio, page life
expectancy, the batch, compilation, lazy write, deadlock and lock wait rates
and the average latch wait - in the background and publishes them under
`mssql` on `/api/v2/metrics` and `/api/v2/openmetrics` (`mssql_up`,
`mssql_last_success_age_seconds`, `mssql_counters_*`) and to the metrics
submitters (Graphite, collectd, ...). Until now `CheckMSSQL` only connected
when a check, a facts round or a discovery probe asked it to. **It now logs
in to the server configured under `[/settings/mssql]` once every `metrics
interval` (60 seconds, new setting, at least 10) for as long as the agent
runs**, as the agent's account or the configured SQL login, and reads
`sys.dm_os_performance_counters`, which needs `VIEW SERVER STATE`. Check this
if the module is enabled on a host where that login does not work - no SQL
Server on `localhost`, or no login for the agent's account: the failure is
logged once by the agent, `mssql_up` reads 0, and each refused login is a
line in SQL Server's error log. A server that cannot be read is retried less
and less often (the wait doubles per failure, up to 15 minutes). To turn the
sampling off:

```ini
[/settings/mssql]
metrics = false
```

A settings reload applies it; turning it off stops the thread and nothing
connects. The rates are per second over the interval and every value is a
gauge; the [CheckMSSQL reference](../reference/windows/CheckMSSQL.md#metrics)
lists the families. The checks, the fact sets and the module's other settings
are unchanged, and the module is still experimental. See the
[security notice](../security/notices.md#checkmssql-samples-the-configured-sql-server-in-the-background-and-publishes-its-engine-counters-as-metrics).
