# CheckMySQL

*Available on Windows, Linux only.*

!!! warning "Experimental"

    This module is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check MySQL, MariaDB, Percona and other MySQL-compatible servers: connectivity, health and custom queries.

CheckMySQL checks MySQL, MariaDB, Percona and other MySQL-compatible database
servers on both Windows and Linux. It connects with MariaDB Connector/C
(speaking the native protocol, so one module covers the whole MySQL family)
and is only built/shipped when the connector is available.

Default connection settings live under `/settings/mysql` (host, port, socket,
user, password, TLS, timeouts) and every command accepts the network overrides
per request (`host=`, `port=`, `user=`, `password=`, `tls=true`, ...). The
parameters that name a local resource the service loads or reads on its own
account — `socket`, `plugin dir` and `defaults file` — are configured only in
`/settings/mysql`, never per request, so a check caller cannot make the agent
load a plugin or read a file it chooses. Credentials can be kept out of
`nsclient.ini` entirely via `defaults file` pointing at a permission-protected
my.cnf-style file.

A request either uses the configured connection or describes its own, never
a mix. Without `host=`, `port=` or `tls=` it connects as configured (host or
socket, user and password or defaults file) and may only pick the database, the
timeouts, credentials of its own, or another server the operator listed under
`[/settings/mysql/targets]` (`<name> = <host>[:<port>]`) with `target=<name>`.
Naming any of those three describes a connection of the request's own, which
must name its `host=` and bring its own `user=` and `password=`, and gets
neither the configured socket nor the defaults file -
otherwise anyone able to run a check could have the configured password sent to
a server of their choosing.


## Enable module

To enable this module and allow using the commands you need to add `CheckMySQL = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
CheckMySQL = enabled
```

## Queries

A quick reference for all available queries (check commands) in the CheckMySQL module.

**List of commands:**

A list of all available queries (check commands)

| Command                                                  | Description                                                                                |
|----------------------------------------------------------|--------------------------------------------------------------------------------------------|
| [check_mysql](#check_mysql) *(experimental)*             | Check MySQL/MariaDB server connectivity and health (version, flavor, uptime, connections). |
| [check_mysql_query](#check_mysql_query) *(experimental)* | Run a custom SQL query and apply thresholds to the returned rows.                          |

### check_mysql

Check MySQL/MariaDB server connectivity and health (version, flavor, uptime, connections).

#### About `check_mysql`

`check_mysql` verifies that a MySQL-compatible server is reachable and healthy.
It connects (TCP by default, or via the `socket` setting), reads the
server version and a couple of global status values, and reports them. Being
able to connect is the health signal: a reachable server is **OK** unless you
add thresholds, and any connection failure is reported as **UNKNOWN** with the
driver's error message ("Access denied ...", "Can't connect ...").

The check works identically against MySQL, MariaDB and Percona; the `flavor`
keyword tells them apart when you need to (e.g. `warning=flavor != 'mariadb'`
to catch an unplanned migration).

Common connection options that can be passed per request (shared by all
CheckMySQL commands, defaults come from `/settings/mysql`): `host=`, `port=`,
`user=`, `password=`, `database=`, `tls=true`, `timeout=`, `query-timeout=`.

The `socket`, `defaults file` and `plugin dir` connection parameters are set
**only** in `/settings/mysql`, not per request. Each names a local resource the
service loads or reads as its own account — a plugin directory the connector
loads a DLL/`.so` from, a named pipe that can point off-box, an option file read
for credentials — so accepting them from a check request would let any caller
who can run a check load code or exfiltrate credentials as the agent. They are
deployment properties; configure them once in `nsclient.ini`.

Notes:

* `host=localhost` connects over **TCP** like any other host name; set the
  `socket` setting when you want the local socket / named pipe (the check does
  not inherit the mysql client's silent localhost-means-socket behaviour).
* MySQL 8 accounts default to the `caching_sha2_password` auth plugin, which
  the connector loads from its plugin directory; if that fails set the
  `plugin dir` setting to point at it.
* Give the monitoring user as few privileges as possible; `USAGE` is enough
  for `check_mysql`.

**Jump to section:**

* [Sample Commands](#check_mysql_samples)
* [Data sources and privileges](#check_mysql_sources)
* [Command-line Arguments](#check_mysql_options)
* [Filter keywords](#check_mysql_filter_keys)


<a id="check_mysql_samples"></a>
#### Sample Commands

**Check that a MySQL/MariaDB server is up (connecting is the health signal):**

```
check_mysql host=127.0.0.1 user=monitor password=secret
OK: mariadb 11.8.8-MariaDB-ubu2404, uptime 771002s, connections 3/151 (1%)
```

**Warn when the server restarted recently (uptime keyword supports time units):**

```
check_mysql host=127.0.0.1 user=monitor password=secret "warning=uptime < 15m"
WARNING: mariadb 11.8.8-MariaDB-ubu2404, uptime 2s, connections 1/151 (0%)|'mariadb_uptime'=2s;900;0
```

**Alert when the connection pool is close to max_connections:**

```
check_mysql host=127.0.0.1 user=monitor password=secret "warning=connections_pct > 60" "critical=connections_pct > 80"
OK: mariadb 11.8.8-MariaDB-ubu2404, uptime 771002s, connections 3/151 (1%)|'mariadb_connections_pct'=1%;60;80
```

**An unreachable or refusing server is clearly reported (UNKNOWN):**

```
check_mysql host=127.0.0.1 port=9999 user=monitor password=secret timeout=2
Failed to connect to MySQL server '127.0.0.1:9999': Can't connect to server on '127.0.0.1' (110)
```

```
check_mysql host=127.0.0.1 user=root password=wrong
Failed to connect to MySQL server '127.0.0.1:3306': Access denied for user 'root'@'192.168.127.1' (using password: YES)
```

**Connect through the local socket instead of TCP:**

```
check_mysql socket=/run/mysqld/mysqld.sock user=monitor password=secret
OK: mariadb 11.8.8-MariaDB-ubu2404, uptime 771002s, connections 3/151 (1%)
```

**MySQL 8 with a non-default client-plugin directory (caching_sha2_password):**

```
check_mysql host=db1 user=monitor password=secret plugin-dir=C:\Program Files\MariaDB\MariaDB Connector C 64-bit\lib\plugin
OK: mysql 8.4.11, uptime 1011s, connections 1/151 (0%)
```



<a id="check_mysql_sources"></a>
#### Data sources and privileges

| Source                                                                                                                                   | Provides                                                                     | Privilege        | Requires                                                                                                                                                                                                                                                                                                                                                                       | Notes  |
|------------------------------------------------------------------------------------------------------------------------------------------|------------------------------------------------------------------------------|------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------|
| MySQL client protocol: `SELECT @@version, @@version_comment, @@max_connections` and `SHOW GLOBAL STATUS` (`Uptime`, `Threads_connected`) | version, flavor, uptime, threads_connected, max_connections, connections_pct | *not determined* | MariaDB Connector/C (libmariadb), linked at build time<br>Network reachability of `host`:`port` (default `localhost:3306`), or the `socket` setting<br>Credentials: `user`/`password` options, or a `defaults file` (`[client]` group) configured under `/settings/mysql`<br>A server account; `@@` variables and `SHOW GLOBAL STATUS` need no extra grants (`USAGE` suffices) | note 1 |

1. Connects over TCP unless a unix socket path or Windows named pipe is configured in the `socket` setting (not settable per request). *Without it:* Connection failure is UNKNOWN `Failed to connect to MySQL server '<target>': ...`; a query failure is UNKNOWN `Query failed: ...`

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_mysql_options"></a>
#### Command-line Arguments

<a id="check_mysql_target"></a>
<a id="check_mysql_host"></a>
<a id="check_mysql_port"></a>
<a id="check_mysql_database"></a>
<a id="check_mysql_user"></a>
<a id="check_mysql_password"></a>

        
        
        
        
        
        
        
        
        
        
        
| Option                                      | Default Value | Description                                                                                                                                                                                 |
|---------------------------------------------|---------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| target                                      |               | A server listed in [/settings/mysql/targets] to connect to with the configured credentials, instead of the configured server.                                                               |
| host                                        |               | MySQL/MariaDB server to connect to (default: the one configured in /settings/mysql). Naming it requires user and password; for another server with the configured credentials, use target=. |
| port                                        |               | TCP port of the server (default: the configured port). Naming it requires user and password.                                                                                                |
| database                                    |               | Default database (schema) to connect to.                                                                                                                                                    |
| user                                        |               | User to authenticate with. Without host, port or tls it logs in to the configured server; with any of them it is required.                                                                  |
| password                                    |               | Password to authenticate with.                                                                                                                                                              |
| [tls](#check_mysql_tls)                     | true          | Require TLS on the connection (default: the configured tls). Naming it requires user and password.                                                                                          |
| [timeout](#check_mysql_timeout)             | 10            | Connection timeout in seconds.                                                                                                                                                              |
| [query-timeout](#check_mysql_query-timeout) | 30            | Query (read/write) timeout in seconds.                                                                                                                                                      |
| [w](#check_mysql_w)                         |               | Short form of warning: -w N is the same as warning="connections_pct > N" and replaces the default warning.                                                                                  |
| [c](#check_mysql_c)                         |               | Short form of critical: -c N is the same as critical="connections_pct > N" and replaces the default critical.                                                                               |



<h5 id="check_mysql_tls">tls:</h5>

Require TLS on the connection (default: the configured tls). Naming it requires user and password.

*Default Value:* `true`

<h5 id="check_mysql_timeout">timeout:</h5>

Connection timeout in seconds.

*Default Value:* `10`

<h5 id="check_mysql_query-timeout">query-timeout:</h5>

Query (read/write) timeout in seconds.

*Default Value:* `30`

<h5 id="check_mysql_w">w:</h5>

Short form of warning: -w N is the same as warning="connections_pct > N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.


<h5 id="check_mysql_c">c:</h5>

Short form of critical: -c N is the same as critical="connections_pct > N" and replaces the default critical.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.



**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                      | Default Value                                                                                                      |
|-------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------------------------------------------------------------|
| <a id="check_mysql_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                                                    |
| <a id="check_mysql_warning"></a>[warning](../common-options.md#warning)                                     |                                                                                                                    |
| <a id="check_mysql_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                                                    |
| <a id="check_mysql_critical"></a>[critical](../common-options.md#critical)                                  |                                                                                                                    |
| <a id="check_mysql_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                                                    |
| <a id="check_mysql_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                                                    |
| <a id="check_mysql_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                                              |
| <a id="check_mysql_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                                              |
| <a id="check_mysql_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                                                            |
| <a id="check_mysql_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                                                    |
| <a id="check_mysql_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                                              |
| <a id="check_mysql_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                                                  |
| <a id="check_mysql_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                                                 |
| <a id="check_mysql_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                                                                                                                    |
| <a id="check_mysql_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No server information returned                                                                          |
| <a id="check_mysql_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${flavor} ${version}, uptime ${uptime}s, connections ${threads_connected}/${max_connections} (${connections_pct}%) |
| <a id="check_mysql_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${flavor}                                                                                                          |
| <a id="check_mysql_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                                              |
| <a id="check_mysql_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                                                    |
| <a id="check_mysql_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                                                    |
| <a id="check_mysql_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                                                 |
| <a id="check_mysql_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                                                    |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_mysql_filter_keys"></a>
#### Filter keywords

| Option            | Description                                                         |
|-------------------|---------------------------------------------------------------------|
| connections_pct   | Open connections as a percentage of max_connections                 |
| flavor            | Server flavor derived from the version: mysql, mariadb or percona   |
| max_connections   | Configured connection limit (max_connections)                       |
| threads_connected | Currently open connections (Threads_connected)                      |
| uptime            | Seconds since the server started (supports units, e.g. uptime < 1h) |
| version           | Server version, e.g. 10.11.14-MariaDB-ubu2404 or 8.4.3              |
| version_comment   | Server version comment (distribution/build description)             |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_mysql_query

Run a custom SQL query and apply thresholds to the returned rows.

#### About `check_mysql_query`

`check_mysql_query` runs an arbitrary SQL query and applies thresholds to the
returned rows, CheckWMI-style: every column of the result set is registered as
a filter keyword, so `filter=`, `warning=` and `critical=` expressions can
reference columns by name, and `detail-syntax` can render them with
`%(column)`. The built-in `line` keyword renders a whole row as
`column=value` pairs.

Notes:

* Each row of the result set is matched separately, so a query returning one
  row per database/queue/job gives per-item results and `${problem_list}`
  works as usual.
* Columns are compared numerically when the threshold side is a number
  (decimal text such as `99.6` is rounded) and as strings otherwise.
* Like other generic query checks, performance data is emitted once you choose
  a `perf-syntax` (there is no meaningful default alias for arbitrary
  queries); the thresholded columns then appear as perf values.
* Statements that produce no result set (a lone `UPDATE`, `SET`, ...) are
  reported as UNKNOWN rather than silently OK — the check is for reading
  state, not mutating it.
* Use a read-only monitoring account: the query runs with whatever privileges
  the configured user has.

**Jump to section:**

* [Sample Commands](#check_mysql_query_samples)
* [Data sources and privileges](#check_mysql_query_sources)
* [Command-line Arguments](#check_mysql_query_options)
* [Filter keywords](#check_mysql_query_filter_keys)


<a id="check_mysql_query_samples"></a>
#### Sample Commands

**List rows returned by a custom query (each column becomes a keyword):**

```
check_mysql_query host=127.0.0.1 user=monitor password=secret "query=SELECT table_schema AS db, COUNT(*) AS tables_count FROM information_schema.tables GROUP BY table_schema" "detail-syntax=%(db)=%(tables_count)" "top-syntax=${list}"
information_schema=85, mysql=31, performance_schema=81, sys=102
```

**Threshold on a column value (e.g. long-running queries):**

```
check_mysql_query host=127.0.0.1 user=monitor password=secret "query=SELECT COUNT(*) AS slow_queries FROM information_schema.processlist WHERE time > 60 AND command != 'Sleep'" "critical=slow_queries > 0" "top-syntax=${status}: ${list}" "detail-syntax=%(slow_queries) slow queries"
OK: 0 slow queries
```

**Emit the thresholded column as performance data (set a perf-syntax):**

```
check_mysql_query host=127.0.0.1 user=monitor password=secret "query=SELECT COUNT(*) AS tables_count FROM information_schema.tables" "critical=tables_count > 5000" "perf-syntax=tables" "top-syntax=${status}: ${list}" "detail-syntax=%(tables_count) tables"
OK: 299 tables|'tables_counttables'=299;0;5000
```

**A statement that returns no result set is reported instead of a silent OK:**

```
check_mysql_query host=127.0.0.1 user=monitor password=secret "query=SET @x = 1"
Query returned no result set (the statement produced no columns)
```

**A missing query is rejected with a clear message:**

```
check_mysql_query host=127.0.0.1 user=monitor password=secret
No query specified (use query=<SQL>)
```



<a id="check_mysql_query_sources"></a>
#### Data sources and privileges

| Source                                                     | Provides                                          | Privilege        | Requires                                                                                                                                                                                                                                                                                                                              | Notes  |
|------------------------------------------------------------|---------------------------------------------------|------------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------|
| User-supplied SQL (`query`) over the MySQL client protocol | one row per result row, every column as a keyword | *not determined* | MariaDB Connector/C (libmariadb), linked at build time<br>Network reachability of `host`:`port` (default `localhost:3306`), or the `socket` setting<br>Credentials: `user`/`password` options, or a `defaults file` (`[client]` group) configured under `/settings/mysql`<br>Whatever privileges the query itself needs on the server | note 1 |

1. Connects over TCP unless a unix socket path or Windows named pipe is configured in the `socket` setting (not settable per request). *Without it:* No `query` is UNKNOWN `No query specified ...`; a statement producing no columns is UNKNOWN `Query returned no result set ...`; a SQL error is UNKNOWN `Query failed: ...`

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_mysql_query_options"></a>
#### Command-line Arguments

<a id="check_mysql_query_query"></a>
<a id="check_mysql_query_target"></a>
<a id="check_mysql_query_host"></a>
<a id="check_mysql_query_port"></a>
<a id="check_mysql_query_database"></a>
<a id="check_mysql_query_user"></a>
<a id="check_mysql_query_password"></a>

        
        
        
        
        
        
        
        
        
        
| Option                                            | Default Value | Description                                                                                                                                                                                 |
|---------------------------------------------------|---------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| query                                             |               | The SQL query to execute.                                                                                                                                                                   |
| target                                            |               | A server listed in [/settings/mysql/targets] to connect to with the configured credentials, instead of the configured server.                                                               |
| host                                              |               | MySQL/MariaDB server to connect to (default: the one configured in /settings/mysql). Naming it requires user and password; for another server with the configured credentials, use target=. |
| port                                              |               | TCP port of the server (default: the configured port). Naming it requires user and password.                                                                                                |
| database                                          |               | Default database (schema) to connect to.                                                                                                                                                    |
| user                                              |               | User to authenticate with. Without host, port or tls it logs in to the configured server; with any of them it is required.                                                                  |
| password                                          |               | Password to authenticate with.                                                                                                                                                              |
| [tls](#check_mysql_query_tls)                     | true          | Require TLS on the connection (default: the configured tls). Naming it requires user and password.                                                                                          |
| [timeout](#check_mysql_query_timeout)             | 10            | Connection timeout in seconds.                                                                                                                                                              |
| [query-timeout](#check_mysql_query_query-timeout) | 30            | Query (read/write) timeout in seconds.                                                                                                                                                      |



<h5 id="check_mysql_query_tls">tls:</h5>

Require TLS on the connection (default: the configured tls). Naming it requires user and password.

*Default Value:* `true`

<h5 id="check_mysql_query_timeout">timeout:</h5>

Connection timeout in seconds.

*Default Value:* `10`

<h5 id="check_mysql_query_query-timeout">query-timeout:</h5>

Query (read/write) timeout in seconds.

*Default Value:* `30`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                            | Default Value |
|-------------------------------------------------------------------------------------------------------------------|---------------|
| <a id="check_mysql_query_filter"></a>[filter](../common-options.md#filter)                                        |               |
| <a id="check_mysql_query_warning"></a>[warning](../common-options.md#warning)                                     |               |
| <a id="check_mysql_query_warn"></a>[warn](../common-options.md#warn)                                              |               |
| <a id="check_mysql_query_critical"></a>[critical](../common-options.md#critical)                                  |               |
| <a id="check_mysql_query_crit"></a>[crit](../common-options.md#crit)                                              |               |
| <a id="check_mysql_query_ok"></a>[ok](../common-options.md#ok)                                                    |               |
| <a id="check_mysql_query_debug"></a>[debug](../common-options.md#debug)                                           | false         |
| <a id="check_mysql_query_show-all"></a>[show-all](../common-options.md#show-all)                                  | false         |
| <a id="check_mysql_query_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ignored       |
| <a id="check_mysql_query_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |               |
| <a id="check_mysql_query_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false         |
| <a id="check_mysql_query_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,             |
| <a id="check_mysql_query_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${list}       |
| <a id="check_mysql_query_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |               |
| <a id="check_mysql_query_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      |               |
| <a id="check_mysql_query_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | %(line)       |
| <a id="check_mysql_query_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         |               |
| <a id="check_mysql_query_show-query"></a>[show-query](../common-options.md#show-query)                            | false         |
| <a id="check_mysql_query_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |               |
| <a id="check_mysql_query_c"></a>[c](../common-options.md#c)                                                       |               |
| <a id="check_mysql_query_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |               |
| <a id="check_mysql_query_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1            |
| <a id="check_mysql_query_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |               |
| <a id="check_mysql_query_w"></a>[w](../common-options.md#w)                                                       |               |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_mysql_query_filter_keys"></a>
#### Filter keywords

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

## Configuration

| Path / Section                                  | Description   |
|-------------------------------------------------|---------------|
| [/settings/mysql](#/settings/mysql)             |               |
| [/settings/mysql/facts](#/settings/mysql/facts) |               |
| [/settings/mysql/targets](#mysql-targets)       | MYSQL TARGETS |


### /settings/mysql <a id="/settings/mysql"></a>



| Key                             | Default Value | Description        |
|---------------------------------|---------------|--------------------|
| [database](#database)           |               | DATABASE           |
| [defaults file](#defaults-file) |               | DEFAULTS FILE      |
| [hostname](#mysql-server)       | localhost     | MYSQL SERVER       |
| [password](#mysql-password)     |               | MYSQL PASSWORD     |
| [plugin dir](#plugin-directory) |               | PLUGIN DIRECTORY   |
| [port](#mysql-port)             | 3306          | MYSQL PORT         |
| [query timeout](#query-timeout) | 30            | QUERY TIMEOUT      |
| [socket](#mysql-socket)         |               | MYSQL SOCKET       |
| [timeout](#connection-timeout)  | 10            | CONNECTION TIMEOUT |
| [tls](#tls)                     | false         | TLS                |
| [user](#mysql-user)             |               | MYSQL USER         |


```ini
# 
[/settings/mysql]
hostname=localhost
port=3306
query timeout=30
timeout=10
tls=false
```

#### DATABASE <a id="/settings/mysql/database"></a>

Default database (schema) to connect to.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/mysql](#/settings/mysql) |
| Key:           | database                            |
| Default value: | _N/A_                               |


**Sample:**

```
[/settings/mysql]
# DATABASE
database=
```

#### DEFAULTS FILE <a id="/settings/mysql/defaults file"></a>

my.cnf-style file whose [client] section supplies credentials, so passwords can be kept out of nsclient.ini.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/mysql](#/settings/mysql) |
| Key:           | defaults file                       |
| Advanced:      | Yes (means it is not commonly used) |
| Default value: | _N/A_                               |


**Sample:**

```
[/settings/mysql]
# DEFAULTS FILE
defaults file=
```

#### MYSQL SERVER <a id="/settings/mysql/hostname"></a>

Default MySQL/MariaDB server to connect to.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/mysql](#/settings/mysql) |
| Key:           | hostname                            |
| Default value: | `localhost`                         |


**Sample:**

```
[/settings/mysql]
# MYSQL SERVER
hostname=localhost
```

#### MYSQL PASSWORD <a id="/settings/mysql/password"></a>

Password used to authenticate.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/mysql](#/settings/mysql) |
| Key:           | password                            |
| Default value: | _N/A_                               |


**Sample:**

```
[/settings/mysql]
# MYSQL PASSWORD
password=
```

#### PLUGIN DIRECTORY <a id="/settings/mysql/plugin dir"></a>

Directory the connector loads client auth plugins from (needed for MySQL 8's caching_sha2_password when the connector's default is wrong).


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/mysql](#/settings/mysql) |
| Key:           | plugin dir                          |
| Advanced:      | Yes (means it is not commonly used) |
| Default value: | _N/A_                               |


**Sample:**

```
[/settings/mysql]
# PLUGIN DIRECTORY
plugin dir=
```

#### MYSQL PORT <a id="/settings/mysql/port"></a>

Default TCP port of the server.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/mysql](#/settings/mysql) |
| Key:           | port                                |
| Default value: | `3306`                              |


**Sample:**

```
[/settings/mysql]
# MYSQL PORT
port=3306
```

#### QUERY TIMEOUT <a id="/settings/mysql/query timeout"></a>

Query (read/write) timeout in seconds.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/mysql](#/settings/mysql) |
| Key:           | query timeout                       |
| Advanced:      | Yes (means it is not commonly used) |
| Default value: | `30`                                |


**Sample:**

```
[/settings/mysql]
# QUERY TIMEOUT
query timeout=30
```

#### MYSQL SOCKET <a id="/settings/mysql/socket"></a>

Unix socket path (or Windows named pipe) to connect through instead of TCP.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/mysql](#/settings/mysql) |
| Key:           | socket                              |
| Default value: | _N/A_                               |


**Sample:**

```
[/settings/mysql]
# MYSQL SOCKET
socket=
```

#### CONNECTION TIMEOUT <a id="/settings/mysql/timeout"></a>

Connection timeout in seconds.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/mysql](#/settings/mysql) |
| Key:           | timeout                             |
| Advanced:      | Yes (means it is not commonly used) |
| Default value: | `10`                                |


**Sample:**

```
[/settings/mysql]
# CONNECTION TIMEOUT
timeout=10
```

#### TLS <a id="/settings/mysql/tls"></a>

Require TLS on the connection.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/mysql](#/settings/mysql) |
| Key:           | tls                                 |
| Advanced:      | Yes (means it is not commonly used) |
| Default value: | `false`                             |


**Sample:**

```
[/settings/mysql]
# TLS
tls=false
```

#### MYSQL USER <a id="/settings/mysql/user"></a>

User used to authenticate.


| Key            | Description                         |
|----------------|-------------------------------------|
| Path:          | [/settings/mysql](#/settings/mysql) |
| Key:           | user                                |
| Default value: | _N/A_                               |


**Sample:**

```
[/settings/mysql]
# MYSQL USER
user=
```

### /settings/mysql/facts <a id="/settings/mysql/facts"></a>



| Key                                       | Default Value | Description           |
|-------------------------------------------|---------------|-----------------------|
| [mysql](#mysql-server-facts)              | false         | MYSQL SERVER FACTS    |
| [mysql.databases](#mysql-databases-facts) | false         | MYSQL DATABASES FACTS |


```ini
# 
[/settings/mysql/facts]
mysql=false
mysql.databases=false
```

#### MYSQL SERVER FACTS <a id="/settings/mysql/facts/mysql"></a>

Collect the server record of the \`mysql\` fact set: the flavor (mysql, mariadb or percona, the same value check_mysql calls \`flavor\`), the version and version comment, the hostname and port the server reports about itself, its server id, its default character set and collation and the OS and architecture it was built for. Not its uptime or connections: those are monitoring, and they live in check_mysql. One connection and one query per facts round, made with the credentials configured in this section's parent (user, password or defaults file): a facts round has no request to take them from. Nothing is collected while this is off.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/mysql/facts](#/settings/mysql/facts) |
| Key:           | mysql                                           |
| Default value: | `false`                                         |


**Sample:**

```
[/settings/mysql/facts]
# MYSQL SERVER FACTS
mysql=false
```

#### MYSQL DATABASES FACTS <a id="/settings/mysql/facts/mysql.databases"></a>

Collect the \`mysql.databases\` fact set: one record per database (schema) the configured user may see, system schemas included - its name (the record id), its default character set and collation. Not its size: that is monitoring. One query of information_schema.SCHEMATA per facts round, over the same connection as the server record. Nothing is collected while this is off.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/mysql/facts](#/settings/mysql/facts) |
| Key:           | mysql.databases                                 |
| Default value: | `false`                                         |


**Sample:**

```
[/settings/mysql/facts]
# MYSQL DATABASES FACTS
mysql.databases=false
```

### MYSQL TARGETS <a id="/settings/mysql/targets"></a>

Other MySQL/MariaDB servers the checks may connect to with the credentials configured above, as <name> = <host> or <host>:<port>. A request selects one with target=<name>; the user, password or defaults file and the TLS setting are the ones configured above. A request that names a host= of its own instead has to bring its own user and password.


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.





