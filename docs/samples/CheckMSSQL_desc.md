## Metrics

With `metrics = true` under `[/settings/mssql]` (off by default), CheckMSSQL
publishes the engine counters of the configured server - the ones
[`check_mssql_counters`](#check_mssql_counters) reports - under `mssql` on
`/api/v2/metrics` and `/api/v2/openmetrics`, and to any metrics submitter.

```ini
[/settings/mssql]
metrics = true
```

A thread of the module's own logs in with the connection configured under
`[/settings/mssql]` (Windows authentication as the agent's account, or the
configured SQL login) and reads `sys.dm_os_performance_counters` every
`metrics interval` seconds (default 60, at least 10). The core gathers every
module's metrics on every `metrics interval` under `[/settings/core]` whether
or not anything reads them, so while `metrics` is on the read runs for as long
as the agent does; while it is off nothing connects. The core's metrics
collection only ever takes the last read, and never waits on SQL Server, and
neither does a settings reload: the read in flight is left to finish on its
own and the new settings take over after it (after a minute at the latest,
should the ODBC driver let that read outlast its timeouts, which is logged).
A metrics read waits at most 10 seconds for the login and 30 for the query -
the defaults of `timeout` and `query timeout`; lower settings are honoured,
higher ones and 0 are not, though they still apply in full to the checks - so
stopping the agent does not wait on SQL Server for longer than that. A read
that fails under an overridden timeout says so in the log. The
login needs `VIEW SERVER STATE`, as the check does. Only the configured server
is sampled, not the ones under `[/settings/mssql/targets]`.

| Key (`/api/v2/metrics`)               | OpenMetrics family                            | Unit         |
|---------------------------------------|-----------------------------------------------|--------------|
| `mssql.up`                            | `mssql_up`                                    |              |
| `mssql.last_success_age`              | `mssql_last_success_age_seconds`              | seconds      |
| `mssql.counters.hit_ratio`            | `mssql_counters_hit_ratio_percent`            | percent      |
| `mssql.counters.page_life_expectancy` | `mssql_counters_page_life_expectancy_seconds` | seconds      |
| `mssql.counters.batch_requests`       | `mssql_counters_batch_requests`               |              |
| `mssql.counters.compilations`         | `mssql_counters_compilations`                 |              |
| `mssql.counters.recompilations`       | `mssql_counters_recompilations`               |              |
| `mssql.counters.lazy_writes`          | `mssql_counters_lazy_writes`                  |              |
| `mssql.counters.deadlocks`            | `mssql_counters_deadlocks`                    |              |
| `mssql.counters.lock_waits`           | `mssql_counters_lock_waits`                   |              |
| `mssql.counters.latch_wait`           | `mssql_counters_latch_wait_milliseconds`      | milliseconds |

Every value is a gauge, and means what the keyword of the same name means in
`check_mssql_counters` (`latch_wait` is `latch_wait_ms`).

- **The rates are per second, averaged over the interval between two reads**
  - not SQL Server's cumulative totals, which restart from 0 with the
  instance. Use them as they are; do not wrap them in `rate()`. Where the
  check samples for one second, the metrics average over the whole
  `metrics interval`, so a short spike shows lower here than in the check.
- **`hit_ratio` and `latch_wait` are over the same interval.** When nothing
  touched the buffer cache between two reads `hit_ratio` falls back to the
  ratio since the instance started, as it does in the check.
- **The first read has nothing to compare with**, so the rates and
  `latch_wait` appear from the second read on: one `metrics interval` after
  the first.
- **A counter that is unavailable gets no series.** The check's `-1` is never
  published as a value. The read after an instance restart publishes no rates
  for the same reason: the totals went backwards.

#### When the server cannot be read

Nothing is published before the first read has finished. After that,
`mssql_up` is 1 while the latest read succeeded and finished at most three
intervals ago, and `mssql_last_success_age_seconds` says how long ago the last
successful read finished. The values of that read are published for up to
three intervals after it, so one or two failed reads leave no gap; after that
only `mssql_up` (0) and the age remain, until a read succeeds again. A server
that has never answered publishes `mssql_up` 0 and no age. `mssql_up` drops
with the values even when no read fails: a read that hangs produces no
failure, only silence. An alert on `mssql_up == 0` covers all of these.

A failed read is logged once, in the words the checks use (`Failed to connect
to SQL Server 'localhost': ...`), and the recovery once. A server that cannot
be read is asked less and less often - the interval doubles with every failed
read, up to 15 minutes - because every refused login is a line in SQL
Server's error log. It is asked every `metrics interval` again from the first
read that succeeds.

If `mssql_up` stays 0 because the agent's account has no login on the
configured server, grant it one (with `VIEW SERVER STATE`) or configure a SQL
login under `[/settings/mssql]`.
