---
icon: "🔒"
modules: [CheckMSSQL, CheckMySQL]
action: conditional
---
**SQL checks use either the configured connection or one the request describes - never the configured credentials elsewhere.**
A `check_mssql*` request that names `server`, `driver`, `encrypt` or
`trust-cert`, and a `check_mysql*` request that names `host`, `port` or `tls`,
now describes a connection of its own and must supply its own `user=` and
`password=`; without them it is refused, even when the value repeats the
configured one or asks for more protection (`tls=true`, `trust-cert=false`).
For CheckMSSQL this includes the default, credential-less setup, whose
configured connection is Windows integrated authentication as the agent's
account. Such a connection inherits nothing credential-bearing from the
settings - no configured login, no SQL Server `connection string`, no MySQL
`defaults file` - and a SQL Server it names is reached over TCP only: a
named-pipe server (`np:`, `\\host\pipe\...`) is refused. A MySQL request
that names `port=` but not `host=` while a `socket` is configured is refused
rather than moved to TCP; one naming only `tls=` keeps the socket.

To check **another server with the configured credentials** (a second named
instance with Windows authentication, say), list it in the new targets section
and select it with `target=`:

```ini
[/settings/mssql/targets]
express = DBSRV01\SQLEXPRESS

[/settings/mysql/targets]
replica = db2.example.com:3307
```

```
check_mssql target=express
```

A request that names none of those options is unaffected and uses the
configured connection as before, except that an explicitly empty `user=` is
refused: it would select Windows authentication as the agent's account.
`connection-string` is no longer a request option; set it as
`connection string` under `/settings/mssql`. CheckMSSQL also gains
`trust server certificate` (default `true`, as before) and `encrypt` settings
for the configured connection:

```ini
[/settings/mssql]
hostname = db1.example.com
trust server certificate = false
```

See the
[security notice](../security/notices.md#sql-checks-could-send-the-configured-login-or-the-machine-account-to-a-caller-chosen-server).
