#### About `check_mssql`

`check_mssql` verifies that a Microsoft SQL Server instance is **reachable and
answering queries**: it connects over ODBC, reads `SERVERPROPERTY(...)` and
`sys.dm_os_sys_info` and reports version, patch level, edition and uptime.
A reachable server is OK by default; a failed connection is UNKNOWN with the
stable message prefix `Failed to connect to SQL Server '<server>':` followed by
the ODBC diagnostic (SQLSTATE and native error included).

Defaults: no warning/critical expressions — being able to connect is the health
signal. Add thresholds when needed, e.g. alert after a restart
(`warning=uptime < 1h`) or pin the expected major version
(`critical=version not like '16.'`).

Connection options shared by all CheckMSSQL commands: `target` (a server listed
under `[/settings/mssql/targets]`), `server` (host, `host\INSTANCE` or
`host,port`), `database`, `user`/`password`, `driver`,
`timeout` (login), `query-timeout`, `trust-cert` and `encrypt`. Defaults come
from the `/settings/mssql` section, so the connection and its credentials can
be configured once in `nsclient.ini` instead of per check.

A request either uses that configured connection or describes its own, never
a mix. Without `server`, `driver`, `encrypt` or `trust-cert` it connects as
configured - the configured SQL login, the configured `connection string`, or,
with neither, Windows integrated authentication as the NSClient++ service
account - and may only pick the database, the timeouts, a SQL login of its own
(not an empty one, which would mean the service account), or another server the
operator listed under `[/settings/mssql/targets]` with `target=<name>`. Naming
any of those four describes a connection of the request's own, which must name
its `server=` (plain `host`, `host\INSTANCE` or `host,port`), bring its own
`user=` and `password=`, and is reached over TCP only (a named pipe would
authenticate over SMB as the service account): the configured credentials, and
integrated authentication, are never used for a server the caller chose. A raw
connection string is a setting only (`connection string` in `/settings/mssql`),
since it picks its own authentication.

The ODBC driver is auto-detected (newest installed *ODBC Driver NN for SQL
Server* first, falling back to the legacy `SQL Server` driver that ships with
Windows). On the modern drivers `TrustServerCertificate=yes` is added by
default since most instances run with a self-signed certificate; set
`trust server certificate = false` (and optionally `encrypt = yes`) under
`/settings/mssql` when the server has a properly trusted certificate.
