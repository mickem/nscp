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
must bring its own `user=` and `password=` and does not get the defaults file
(a configured socket is replaced only by a `host=`; `port=` alone is refused
there) -
otherwise anyone able to run a check could have the configured password sent to
a server of their choosing.
