---
icon: "🐧"
modules: [CheckMSSQL]
action: none
---
**CheckMSSQL is built for Linux, in the Debian and Ubuntu packages.** Nothing
to do on an existing install: the module is not loaded unless it is enabled.
It is the same module as on Windows - every `check_mssql*` command, the
inventory facts and the opt-in metrics - talking to SQL Server through
unixODBC instead of the Windows driver manager, so a Linux agent can monitor
a remote instance or SQL Server on Linux. The package pulls in unixODBC's driver
manager, as it does MariaDB's client library for CheckMySQL, but not a
driver: install Microsoft's `msodbcsql18` (from packages.microsoft.com)
before enabling the module, or every check fails to connect, naming a driver
unixODBC cannot open. Three things differ from Windows. The driver is
found the same way (newest `ODBC Driver NN for SQL Server` registered in
`odbcinst.ini`), but there is no legacy driver to fall back to. An empty
`user` and `password` still asks for integrated authentication, which on
Linux means Kerberos: the agent's account needs a ticket, so a SQL login is
the usual choice. And nothing discovers installed instances - that reads the
Windows registry - so the list of installed instances stays empty and
`server` is typed in. The RPM and macOS packages do
not carry the module yet. This is the first release it has run on Linux, and
it is tested there against SQL Server 2022 with a SQL login only.
