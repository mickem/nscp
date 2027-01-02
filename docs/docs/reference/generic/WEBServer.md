# WEBServer

A server that listens for incoming HTTP connection and processes incoming requests. It provides both a WEB UI as well as a REST API in addition to simplifying configuration of WEB Server module.

## Enable module

To enable this module and allow using the commands you need to add `WEBServer = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
WEBServer = enabled
```


## Configuration

| Path / Section                                        | Description          |
|-------------------------------------------------------|----------------------|
| [/settings/WEB/server](#web-server)                   | Web server           |
| [/settings/WEB/server/log](#log-configuration)        | Log configuration    |
| [/settings/WEB/server/results](#passive-result-cache) | Passive result cache |
| [/settings/WEB/server/roles](#web-server-roles)       | Web server roles     |
| [/settings/WEB/server/users](#web-server-users)       | Web server users     |
| [/settings/default](#default-values)                  | Default values       |


### Web server <a id="/settings/WEB/server"></a>

Section for WEB (WEBServer.dll) (check_WEB) protocol options.

| Key                                                                  | Default Value                       | Description                        |
|----------------------------------------------------------------------|-------------------------------------|------------------------------------|
| [allow anonymous access](#allow-anonymous-access)                    | false                               | ALLOW ANONYMOUS ACCESS             |
| [allow insecure](#allow-insecure-cleartext-http)                     | false                               | ALLOW INSECURE (CLEARTEXT HTTP)    |
| [allowed ciphers](#allowed-ciphers)                                  |                                     | ALLOWED CIPHERS                    |
| [allowed hosts](#allowed-hosts)                                      | 127.0.0.1                           | Allowed hosts                      |
| [auth rate limit block seconds](#auth-rate-limit-block-seconds)      | 60                                  | AUTH RATE LIMIT (BLOCK SECONDS)    |
| [auth rate limit max failures](#auth-rate-limit-failures)            | 10                                  | AUTH RATE LIMIT (FAILURES)         |
| [cache allowed hosts](#cache-list-of-allowed-hosts)                  | true                                | Cache list of allowed hosts        |
| [certificate](#tls-certificate)                                      | ${certificate-path}/certificate.pem | TLS Certificate                    |
| [certificate key](#tls-private-key)                                  |                                     | TLS private key                    |
| [disable admin user](#disable-admin-user)                            | false                               | DISABLE ADMIN USER                 |
| [exporters module](#exporters-module)                                |                                     | Exporters module                   |
| [legacy query auth user agents](#legacy-query-string-auth-allowlist) | Icinga/check_nscp_api               | LEGACY QUERY-STRING AUTH ALLOWLIST |
| [max request size](#max-request-size)                                | 3MiB                                | MAX REQUEST SIZE                   |
| [openmetrics format](#openmetrics-exposition-format)                 | openmetrics                         | OPENMETRICS EXPOSITION FORMAT      |
| [password](#password)                                                |                                     | Password                           |
| [persist sessions](#persist-sessions)                                | true                                | PERSIST SESSIONS                   |
| [port](#server-port)                                                 | 8443                                | Server port                        |
| [threads](#server-threads)                                           | 10                                  | Server threads                     |
| [tls version](#tls-version-to-use)                                   | 1.2+                                | TLS version to use                 |


```ini
# Section for WEB (WEBServer.dll) (check_WEB) protocol options.
[/settings/WEB/server]
allow anonymous access=false
allow insecure=false
allowed hosts=127.0.0.1
auth rate limit block seconds=60
auth rate limit max failures=10
cache allowed hosts=true
certificate=${certificate-path}/certificate.pem
disable admin user=false
legacy query auth user agents=Icinga/check_nscp_api
max request size=3MiB
openmetrics format=openmetrics
persist sessions=true
port=8443
threads=10
tls version=1.2+
```

#### ALLOW ANONYMOUS ACCESS <a id="/settings/WEB/server/allow anonymous access"></a>

When false (the default) any role named \`anonymous\` registered via /settings/WEB/server/roles is ignored and the WEB server never answers an unauthenticated request. Set to true only if you intentionally want to expose endpoints (via the \`anonymous\` role grants) without authentication.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | allow anonymous access                        |
| Default value: | `false`                                       |


**Sample:**

```
[/settings/WEB/server]
# ALLOW ANONYMOUS ACCESS
allow anonymous access=false
```

#### ALLOW INSECURE (CLEARTEXT HTTP) <a id="/settings/WEB/server/allow insecure"></a>

When false (the default) the WEB server refuses to start if the TLS certificate is missing, rather than silently serving HTTP in clear. Set to true to explicitly accept unencrypted HTTP when no certificate is present - session tokens and Basic-auth credentials will then be transmitted unencrypted, so only do this behind a TLS-terminating proxy or on a trusted loopback interface.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | allow insecure                                |
| Default value: | `false`                                       |


**Sample:**

```
[/settings/WEB/server]
# ALLOW INSECURE (CLEARTEXT HTTP)
allow insecure=false
```

#### ALLOWED CIPHERS <a id="/settings/WEB/server/allowed ciphers"></a>

OpenSSL cipher list the listener is restricted to. Empty (the default) leaves the library's own selection in place. Same backend caveat as \`tls version\`.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | allowed ciphers                               |
| Default value: | _N/A_                                         |


**Sample:**

```
[/settings/WEB/server]
# ALLOWED CIPHERS
allowed ciphers=
```

#### Allowed hosts <a id="/settings/WEB/server/allowed hosts"></a>

A comma separated list of allowed hosts. You can use a /N prefix length (10.0.0.0/24) or * (10.0.0.*) to create ranges.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | allowed hosts                                 |
| Default value: | `127.0.0.1`                                   |


**Sample:**

```
[/settings/WEB/server]
# Allowed hosts
allowed hosts=127.0.0.1
```

#### AUTH RATE LIMIT (BLOCK SECONDS) <a id="/settings/WEB/server/auth rate limit block seconds"></a>

How long an IP stays blocked when it hits \`auth rate limit max failures\` consecutive failures. Default 60 s. A further block doubles the wait - up to an hour - only when that IP burned its whole failure budget at machine speed (faster than one attempt every two seconds on average); a slower run, such as a monitoring client retrying a stale password, keeps the base delay however long it goes on, so one broken client cannot lock everyone sharing its address (behind NAT or a proxy) out for hours. The escalation resets on a successful authentication, or after an hour of quiet. A value of an hour or more is already longer than any escalated block and is used as configured, without doubling.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | auth rate limit block seconds                 |
| Default value: | `60`                                          |


**Sample:**

```
[/settings/WEB/server]
# AUTH RATE LIMIT (BLOCK SECONDS)
auth rate limit block seconds=60
```

#### AUTH RATE LIMIT (FAILURES) <a id="/settings/WEB/server/auth rate limit max failures"></a>

How many consecutive failed authentication attempts from one client IP trigger the block. Default 10. Set to 0 to disable the limiter entirely (useful for integration test harnesses that intentionally probe failed auth).


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | auth rate limit max failures                  |
| Default value: | `10`                                          |


**Sample:**

```
[/settings/WEB/server]
# AUTH RATE LIMIT (FAILURES)
auth rate limit max failures=10
```

#### Cache list of allowed hosts <a id="/settings/WEB/server/cache allowed hosts"></a>

If host names (DNS entries) should be cached, improves speed and security somewhat but won't allow you to have dynamic IPs for your Nagios server.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | cache allowed hosts                           |
| Default value: | `true`                                        |


**Sample:**

```
[/settings/WEB/server]
# Cache list of allowed hosts
cache allowed hosts=true
```

#### TLS Certificate <a id="/settings/WEB/server/certificate"></a>

Ssl certificate to use for the ssl server


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | certificate                                   |
| Default value: | `${certificate-path}/certificate.pem`         |


**Sample:**

```
[/settings/WEB/server]
# TLS Certificate
certificate=${certificate-path}/certificate.pem
```

#### TLS private key <a id="/settings/WEB/server/certificate key"></a>

The private key for the certificate if not in the same file


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | certificate key                               |
| Default value: | _N/A_                                         |


**Sample:**

```
[/settings/WEB/server]
# TLS private key
certificate key=
```

#### DISABLE ADMIN USER <a id="/settings/WEB/server/disable admin user"></a>

When true, suppress the built-in \`admin\` user entirely. The default admin is not seeded on first boot, any pre-existing \`admin\` entry in /settings/WEB/server/users is ignored at load time, and the fallback that auto-creates admin when no users are configured is skipped. Use this when you want the WEB server up for monitoring (queries, metrics, anonymous endpoints) but do NOT want any account that can remotely reconfigure the host - even if credentials are compromised. Define your own read-only users under /settings/WEB/server/users (or rely on \`allow anonymous access\` with a tightly-scoped \`anonymous\` role) so something remains callable.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | disable admin user                            |
| Default value: | `false`                                       |


**Sample:**

```
[/settings/WEB/server]
# DISABLE ADMIN USER
disable admin user=false
```

#### Exporters module <a id="/settings/WEB/server/exporters module"></a>

Which PrometheusExporters module /api/v2/exporters serves. Empty (the default) is the module under its own name, which is the one to use unless that module is loaded under an alias: then this is the alias, so that a second web server can front a second set of exporters.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | exporters module                              |
| Advanced:      | Yes (means it is not commonly used)           |
| Default value: | _N/A_                                         |


**Sample:**

```
[/settings/WEB/server]
# Exporters module
exporters module=
```

#### LEGACY QUERY-STRING AUTH ALLOWLIST <a id="/settings/WEB/server/legacy query auth user agents"></a>

Comma-separated list of User-Agent substrings (case-insensitive) for clients allowed to authenticate via the legacy \`?password=...\` / \`?TOKEN=...\` query-string mechanism. The fallback was removed for security in 340b8db1 because URL parameters leak into browser history, proxy logs and Referer headers. Defaults to 'Icinga/check_nscp_api' so Icinga's bundled check_nscp_api plugin keeps working without admitting any other client that happens to mention Icinga in its User-Agent. Set to empty string to disable the fallback entirely.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | legacy query auth user agents                 |
| Default value: | `Icinga/check_nscp_api`                       |


**Sample:**

```
[/settings/WEB/server]
# LEGACY QUERY-STRING AUTH ALLOWLIST
legacy query auth user agents=Icinga/check_nscp_api
```

#### MAX REQUEST SIZE <a id="/settings/WEB/server/max request size"></a>

The largest request body the server accepts, as a byte count with an optional k, m or g unit (\`512k\`, \`3MiB\`). A request declaring more is answered 413 and logged, and nothing of its body is kept. The default, 3MiB, is what the server has always buffered on Windows; raise it for a script upload or a bulk result submission that is larger. A value the server cannot read is logged and the default used. On the mongoose web backend (Windows) values above 3MiB are capped at 3MiB by the backend's receive buffer.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | max request size                              |
| Default value: | `3MiB`                                        |


**Sample:**

```
[/settings/WEB/server]
# MAX REQUEST SIZE
max request size=3MiB
```

#### OPENMETRICS EXPOSITION FORMAT <a id="/settings/WEB/server/openmetrics format"></a>

Which exposition /api/v2/openmetrics serves. \`openmetrics\` (the default) emits a conformant OpenMetrics document: metric names are rewritten to the \`[a-zA-Z_][a-zA-Z0-9_]*\` grammar (\`system.mem.physical.%\` becomes \`system_mem_physical_percent\`), every family carries a \`# TYPE\` line, the body ends with \`# EOF\` and values keep their full precision. \`legacy\` reproduces the previous body byte for byte - \`<name> <value>\` lines with dots, spaces and colons left in the names, and values truncated to six significant digits - for a dashboard or recording rule that has not been migrated yet. The legacy format is deprecated and will be removed in a future release.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | openmetrics format                            |
| Default value: | `openmetrics`                                 |


**Sample:**

```
[/settings/WEB/server]
# OPENMETRICS EXPOSITION FORMAT
openmetrics format=openmetrics
```

#### Password <a id="/settings/WEB/server/password"></a>

Password an inbound caller has to present. Stored hashed (pbkdf2-sha256$...) when written by \`nscp web install\` or \`nscp web password --set\`; a clear-text value written by hand is still accepted, and is hashed in place when re-set. This is a password to verify against, not key material: NSCA encrypts with its shared secret instead of verifying it, so it keeps its own key under /settings/NSCA/server (or the NSCAClient default target) and never reads this one.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | password                                      |
| Default value: | _N/A_                                         |


**Sample:**

```
[/settings/WEB/server]
# Password
password=
```

=== "Windows / Linux"

    #### PERSIST SESSIONS <a id="/settings/WEB/server/persist sessions"></a>

    When true (the default) the sessions handed out by /api/v2/login are kept in ${storage-path}/nsclient.sqlite3 and restored at the next start, so a restart does not log every web user out. Only the SHA-256 of each session key is stored, a session is only restored while the user's password and role are unchanged, and logging one out removes it from the file straight away. Set to false to keep sessions in memory only: every restart then ends every session, which is also the way to invalidate all of them at once without rotating passwords.


    | Key            | Description                                   |
    |----------------|-----------------------------------------------|
    | Path:          | [/settings/WEB/server](#/settings/WEB/server) |
    | Key:           | persist sessions                              |
    | Default value: | `true`                                        |


    **Sample:**

    ```
    [/settings/WEB/server]
    # PERSIST SESSIONS
    persist sessions=true
    ```

=== "macOS"

    #### PERSIST SESSIONS <a id="/settings/WEB/server/persist sessions"></a>

    When true (the default) the sessions handed out by /api/v2/login are kept in ${data-path}/nsclient.sqlite3 and restored at the next start, so a restart does not log every web user out. Only the SHA-256 of each session key is stored, a session is only restored while the user's password and role are unchanged, and logging one out removes it from the file straight away. Set to false to keep sessions in memory only: every restart then ends every session, which is also the way to invalidate all of them at once without rotating passwords.


    | Key            | Description                                   |
    |----------------|-----------------------------------------------|
    | Path:          | [/settings/WEB/server](#/settings/WEB/server) |
    | Key:           | persist sessions                              |
    | Default value: | `true`                                        |


    **Sample:**

    ```
    [/settings/WEB/server]
    # PERSIST SESSIONS
    persist sessions=true
    ```

#### Server port <a id="/settings/WEB/server/port"></a>

Port to use for WEB server.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | port                                          |
| Default value: | `8443`                                        |


**Sample:**

```
[/settings/WEB/server]
# Server port
port=8443
```

#### Server threads <a id="/settings/WEB/server/threads"></a>

How many requests the WEB server serves at once. A request holds its thread until the check it runs returns, so this is how many slow checks can be in flight over REST before the next request waits.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | threads                                       |
| Default value: | `10`                                          |


**Sample:**

```
[/settings/WEB/server]
# Server threads
threads=10
```

#### TLS version to use <a id="/settings/WEB/server/tls version"></a>

Which TLS versions the listener will negotiate, in the same vocabulary as the NRPE and NSCA listeners: an exact version (1.0, 1.1, 1.2, 1.3), a trailing + for that version or later, or \`any\`. The default 1.2+ allows TLS 1.2 and TLS 1.3. \`sslv3\` is the one spelling those listeners take that this one does not: the web listener never serves SSL 3.0, so pinning the range to it would accept no handshake at all and is refused at startup (\`sslv3+\`, a floor rather than a pin, is accepted). A version this listener cannot honour stops it starting rather than falling back to a default. Honoured on builds using the beast web backend (all Linux packages); the mongoose backend drives TLS through its own stack and logs that it is ignoring a value you set.


| Key            | Description                                   |
|----------------|-----------------------------------------------|
| Path:          | [/settings/WEB/server](#/settings/WEB/server) |
| Key:           | tls version                                   |
| Default value: | `1.2+`                                        |


**Sample:**

```
[/settings/WEB/server]
# TLS version to use
tls version=1.2+
```

### Log configuration <a id="/settings/WEB/server/log"></a>

Configure which messages from the web server are logged.

| Key                  | Default Value | Description |
|----------------------|---------------|-------------|
| [debug](#log-debug)  | false         | Log debug   |
| [error](#log-errors) | true          | Log errors  |
| [info](#log-info)    | false         | Log info    |


```ini
# Configure which messages from the web server are logged.
[/settings/WEB/server/log]
debug=false
error=true
info=false
```

#### Log debug <a id="/settings/WEB/server/log/debug"></a>

Enable logging of debug messages from the web server.


| Key            | Description                                           |
|----------------|-------------------------------------------------------|
| Path:          | [/settings/WEB/server/log](#/settings/WEB/server/log) |
| Key:           | debug                                                 |
| Default value: | `false`                                               |


**Sample:**

```
[/settings/WEB/server/log]
# Log debug
debug=false
```

#### Log errors <a id="/settings/WEB/server/log/error"></a>

Enable logging of errors from the web server.


| Key            | Description                                           |
|----------------|-------------------------------------------------------|
| Path:          | [/settings/WEB/server/log](#/settings/WEB/server/log) |
| Key:           | error                                                 |
| Default value: | `true`                                                |


**Sample:**

```
[/settings/WEB/server/log]
# Log errors
error=true
```

#### Log info <a id="/settings/WEB/server/log/info"></a>

Enable logging of info messages from the web server.


| Key            | Description                                           |
|----------------|-------------------------------------------------------|
| Path:          | [/settings/WEB/server/log](#/settings/WEB/server/log) |
| Key:           | info                                                  |
| Default value: | `false`                                               |


**Sample:**

```
[/settings/WEB/server/log]
# Log info
info=false
```

### Passive result cache <a id="/settings/WEB/server/results"></a>

Configure the channel the web server listens on for passive check results and how long they are kept.

| Key                                         | Default Value               | Description                     |
|---------------------------------------------|-----------------------------|---------------------------------|
| [channel](#passive-result-channel)          | WEB                         | PASSIVE RESULT CHANNEL          |
| [clear on poll](#drain-the-cache-on-a-poll) | true                        | DRAIN THE CACHE ON A POLL       |
| [enabled](#enable-the-passive-result-cache) | false                       | ENABLE THE PASSIVE RESULT CACHE |
| [max age](#passive-result-cache-max-age)    | 0                           | PASSIVE RESULT CACHE MAX AGE    |
| [max entries](#passive-result-cache-size)   | 1000                        | PASSIVE RESULT CACHE SIZE       |
| [mode](#which-result-to-keep-per-key)       | last                        | WHICH RESULT TO KEEP PER KEY    |
| [primary index](#passive-result-cache-key)  | ${host}/${alias-or-command} | PASSIVE RESULT CACHE KEY        |


```ini
# Configure the channel the web server listens on for passive check results and how long they are kept.
[/settings/WEB/server/results]
channel=WEB
clear on poll=true
enabled=false
max age=0
max entries=1000
mode=last
primary index=${host}/${alias-or-command}
```

#### PASSIVE RESULT CHANNEL <a id="/settings/WEB/server/results/channel"></a>

The submission channel the web server registers and caches results from. Anything submitted here (by the Scheduler, by check_and_forward, by a relaying client, ...) is kept in memory and served by the /api/v2/results REST endpoints, so a monitoring system that cannot be reached from this host can poll the results out instead. Set to an empty string to register no channel and disable the cache entirely. Read when the web server starts: a channel cannot be registered or moved by a settings reload, so changing this needs a service restart.


| Key            | Description                                                   |
|----------------|---------------------------------------------------------------|
| Path:          | [/settings/WEB/server/results](#/settings/WEB/server/results) |
| Key:           | channel                                                       |
| Default value: | `WEB`                                                         |


**Sample:**

```
[/settings/WEB/server/results]
# PASSIVE RESULT CHANNEL
channel=WEB
```

#### DRAIN THE CACHE ON A POLL <a id="/settings/WEB/server/results/clear on poll"></a>

When true (the default) GET /api/v2/results removes the results it returns, so the next poll reports what has happened since this one rather than repeating it - this is what makes \`mode = worst\` mean "worst since the last poll". Only what a poll actually returns is dropped, so a filtered poll cannot discard results its caller never saw. Set to false when several consumers poll the same agent, or for a dashboard that must not consume what it displays; results then stay until they are replaced, expire or are deleted. Fetching a single result by key is a lookup rather than a poll and never drains.


| Key            | Description                                                   |
|----------------|---------------------------------------------------------------|
| Path:          | [/settings/WEB/server/results](#/settings/WEB/server/results) |
| Key:           | clear on poll                                                 |
| Default value: | `true`                                                        |


**Sample:**

```
[/settings/WEB/server/results]
# DRAIN THE CACHE ON A POLL
clear on poll=true
```

#### ENABLE THE PASSIVE RESULT CACHE <a id="/settings/WEB/server/results/enabled"></a>

When false (the default) the web server registers no submission channel, caches nothing and answers the /api/v2/results endpoints with 503. Set to true to have the agent accept passive results and hold them for a monitoring system to poll. Read when the web server starts: turning the cache on needs a service restart, since a submission channel cannot be registered by a settings reload. Turning it off does take effect on a reload (and empties the cache).


| Key            | Description                                                   |
|----------------|---------------------------------------------------------------|
| Path:          | [/settings/WEB/server/results](#/settings/WEB/server/results) |
| Key:           | enabled                                                       |
| Default value: | `false`                                                       |


**Sample:**

```
[/settings/WEB/server/results]
# ENABLE THE PASSIVE RESULT CACHE
enabled=false
```

#### PASSIVE RESULT CACHE MAX AGE <a id="/settings/WEB/server/results/max age"></a>

Drop cached results that have not been updated for this many seconds. 0 (the default) keeps them until they are replaced or the service restarts. Note that results are never hidden merely for being stale - every result carries an \`age\` field - so this is about bounding memory, not about deciding what counts as current.


| Key            | Description                                                   |
|----------------|---------------------------------------------------------------|
| Path:          | [/settings/WEB/server/results](#/settings/WEB/server/results) |
| Key:           | max age                                                       |
| Default value: | `0`                                                           |


**Sample:**

```
[/settings/WEB/server/results]
# PASSIVE RESULT CACHE MAX AGE
max age=0
```

#### PASSIVE RESULT CACHE SIZE <a id="/settings/WEB/server/results/max entries"></a>

How many distinct keys to keep. Since a repeat result for a key replaces the previous one, this only bites when results arrive under ever-changing keys; the least recently updated entry is then dropped. 0 is treated as 1.


| Key            | Description                                                   |
|----------------|---------------------------------------------------------------|
| Path:          | [/settings/WEB/server/results](#/settings/WEB/server/results) |
| Key:           | max entries                                                   |
| Default value: | `1000`                                                        |


**Sample:**

```
[/settings/WEB/server/results]
# PASSIVE RESULT CACHE SIZE
max entries=1000
```

#### WHICH RESULT TO KEEP PER KEY <a id="/settings/WEB/server/results/mode"></a>

Only one result is kept per key, and this decides which one when a second arrives. \`last\` (the default) keeps the newest, so a recovery replaces the problem before it. \`worst\` keeps the most severe, so a CRITICAL that recovers before the next poll is still reported (an equally severe result still replaces it, keeping the message current). Severity is ordered as elsewhere in NSClient++: OK < WARNING < CRITICAL < UNKNOWN.


| Key            | Description                                                   |
|----------------|---------------------------------------------------------------|
| Path:          | [/settings/WEB/server/results](#/settings/WEB/server/results) |
| Key:           | mode                                                          |
| Default value: | `last`                                                        |


**Sample:**

```
[/settings/WEB/server/results]
# WHICH RESULT TO KEEP PER KEY
mode=last
```

#### PASSIVE RESULT CACHE KEY <a id="/settings/WEB/server/results/primary index"></a>

The key each cached result is stored under: a new result replaces the previous result carrying the same key. Can be any string, optionally including ${host} (the submitting host), ${source} (the raw sender id), ${channel}, ${command}, ${alias} and ${alias-or-command} (alias if set, otherwise command).


| Key            | Description                                                   |
|----------------|---------------------------------------------------------------|
| Path:          | [/settings/WEB/server/results](#/settings/WEB/server/results) |
| Key:           | primary index                                                 |
| Default value: | `${host}/${alias-or-command}`                                 |


**Sample:**

```
[/settings/WEB/server/results]
# PASSIVE RESULT CACHE KEY
primary index=${host}/${alias-or-command}
```

### Web server roles <a id="/settings/WEB/server/roles"></a>

A list of roles and with coma separated list of access rights.

| Key                                                                                   | Default Value                                                                                                 | Description                                                                  |
|---------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------------------------|------------------------------------------------------------------------------|
| [client](#role-for-read-+-run-checks-queries.execute-can-run-side-effecting-commands) | public,info.get,info.get.version,queries.list,queries.get,queries.execute,aliases.list,login.get,modules.list | Role for read + run checks (queries.execute can run side-effecting commands) |
| [full](#role-for-full-access)                                                         | *                                                                                                             | Role for Full access                                                         |
| [legacy](#role-for-legacy-api)                                                        | legacy,login.get                                                                                              | Role for legacy API                                                          |
| [metrics](#role-for-reading-metrics-only)                                             | public,metrics.list,openmetrics.list,login.get,exporters.get                                                  | Role for reading metrics only                                                |
| [monitoring](#role-for-checks,-queries,-metrics-and-facts)                            | public,queries.execute,aliases.list,login.get,metrics.list,openmetrics.list,facts.get,exporters.get           | Role for checks, queries, metrics and facts                                  |
| [restricted](#role-for-checks-and-queries-only,-without-arguments)                    | public,queries.execute.noargs,aliases.list,login.get                                                          | Role for checks and queries only, without arguments                          |


```ini
# A list of roles and with coma separated list of access rights.
[/settings/WEB/server/roles]
client=public,info.get,info.get.version,queries.list,queries.get,queries.execute,aliases.list,login.get,modules.list
full=*
legacy=legacy,login.get
metrics=public,metrics.list,openmetrics.list,login.get,exporters.get
monitoring=public,queries.execute,aliases.list,login.get,metrics.list,openmetrics.list,facts.get,exporters.get
restricted=public,queries.execute.noargs,aliases.list,login.get
```

#### Role for read + run checks (queries.execute can run side-effecting commands) <a id="/settings/WEB/server/roles/client"></a>

Default role for read + run checks (queries.execute can run side-effecting commands)


| Key            | Description                                                                                                     |
|----------------|-----------------------------------------------------------------------------------------------------------------|
| Path:          | [/settings/WEB/server/roles](#/settings/WEB/server/roles)                                                       |
| Key:           | client                                                                                                          |
| Default value: | `public,info.get,info.get.version,queries.list,queries.get,queries.execute,aliases.list,login.get,modules.list` |


**Sample:**

```
[/settings/WEB/server/roles]
# Role for read + run checks (queries.execute can run side-effecting commands)
client=public,info.get,info.get.version,queries.list,queries.get,queries.execute,aliases.list,login.get,modules.list
```

#### Role for Full access <a id="/settings/WEB/server/roles/full"></a>

Default role for Full access


| Key            | Description                                               |
|----------------|-----------------------------------------------------------|
| Path:          | [/settings/WEB/server/roles](#/settings/WEB/server/roles) |
| Key:           | full                                                      |
| Default value: | `*`                                                       |


**Sample:**

```
[/settings/WEB/server/roles]
# Role for Full access
full=*
```

#### Role for legacy API <a id="/settings/WEB/server/roles/legacy"></a>

Default role for legacy API


| Key            | Description                                               |
|----------------|-----------------------------------------------------------|
| Path:          | [/settings/WEB/server/roles](#/settings/WEB/server/roles) |
| Key:           | legacy                                                    |
| Default value: | `legacy,login.get`                                        |


**Sample:**

```
[/settings/WEB/server/roles]
# Role for legacy API
legacy=legacy,login.get
```

#### Role for reading metrics only <a id="/settings/WEB/server/roles/metrics"></a>

Default role for reading metrics only


| Key            | Description                                                    |
|----------------|----------------------------------------------------------------|
| Path:          | [/settings/WEB/server/roles](#/settings/WEB/server/roles)      |
| Key:           | metrics                                                        |
| Default value: | `public,metrics.list,openmetrics.list,login.get,exporters.get` |


**Sample:**

```
[/settings/WEB/server/roles]
# Role for reading metrics only
metrics=public,metrics.list,openmetrics.list,login.get,exporters.get
```

#### Role for checks, queries, metrics and facts <a id="/settings/WEB/server/roles/monitoring"></a>

Default role for checks, queries, metrics and facts


| Key            | Description                                                                                           |
|----------------|-------------------------------------------------------------------------------------------------------|
| Path:          | [/settings/WEB/server/roles](#/settings/WEB/server/roles)                                             |
| Key:           | monitoring                                                                                            |
| Default value: | `public,queries.execute,aliases.list,login.get,metrics.list,openmetrics.list,facts.get,exporters.get` |


**Sample:**

```
[/settings/WEB/server/roles]
# Role for checks, queries, metrics and facts
monitoring=public,queries.execute,aliases.list,login.get,metrics.list,openmetrics.list,facts.get,exporters.get
```

#### Role for checks and queries only, without arguments <a id="/settings/WEB/server/roles/restricted"></a>

Default role for checks and queries only, without arguments


| Key            | Description                                               |
|----------------|-----------------------------------------------------------|
| Path:          | [/settings/WEB/server/roles](#/settings/WEB/server/roles) |
| Key:           | restricted                                                |
| Default value: | `public,queries.execute.noargs,aliases.list,login.get`    |


**Sample:**

```
[/settings/WEB/server/roles]
# Role for checks and queries only, without arguments
restricted=public,queries.execute.noargs,aliases.list,login.get
```

### Web server users <a id="/settings/WEB/server/users"></a>

Users which can access the REST API


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.


**Keys:**


| Key         | Default Value | Description |
|-------------|---------------|-------------|
| alias       |               | ALIAS       |
| is template | false         | IS TEMPLATE |
| parent      | default       | PARENT      |
| password    |               | PASSWORD    |
| role        |               | ROLE        |


**Sample:**

```ini
# An example of a Web server users section
[/settings/WEB/server/users/sample]
#alias=...
is template=false
parent=default
#password=...
#role=...

```






### Default values <a id="/settings/default"></a>

Default values used in other config sections.

| Key                                                 | Default Value | Description                 |
|-----------------------------------------------------|---------------|-----------------------------|
| [allowed hosts](#allowed-hosts)                     | 127.0.0.1     | Allowed hosts               |
| [bind to](#bind-to-address)                         |               | BIND TO ADDRESS             |
| [cache allowed hosts](#cache-list-of-allowed-hosts) | true          | Cache list of allowed hosts |
| [encoding](#nrpe-payload-encoding)                  |               | NRPE PAYLOAD ENCODING       |
| [inbox](#inbox)                                     | inbox         | INBOX                       |
| [password](#password)                               |               | Password                    |
| [script root](#script-root)                         |               | Script root                 |
| [socket queue size](#listen-queue)                  | 0             | LISTEN QUEUE                |
| [thread pool](#thread-pool)                         | 10            | THREAD POOL                 |
| [timeout](#timeout)                                 | 30            | TIMEOUT                     |
| [timezone](#timezone)                               | local         | Timezone                    |


```ini
# Default values used in other config sections.
[/settings/default]
allowed hosts=127.0.0.1
cache allowed hosts=true
inbox=inbox
socket queue size=0
thread pool=10
timeout=30
timezone=local
```

#### Allowed hosts <a id="/settings/default/allowed hosts"></a>

A comma separated list of allowed hosts. You can use a /N prefix length (10.0.0.0/24) or * (10.0.0.*) to create ranges.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | allowed hosts                           |
| Default value: | `127.0.0.1`                             |


**Sample:**

```
[/settings/default]
# Allowed hosts
allowed hosts=127.0.0.1
```

#### BIND TO ADDRESS <a id="/settings/default/bind to"></a>

Allows you to bind server to a specific local address. This has to be a dotted ip address not a host name. Leaving this blank will bind to all available IP addresses.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | bind to                                 |
| Default value: | _N/A_                                   |


**Sample:**

```
[/settings/default]
# BIND TO ADDRESS
bind to=
```

#### Cache list of allowed hosts <a id="/settings/default/cache allowed hosts"></a>

If host names (DNS entries) should be cached, improves speed and security somewhat but won't allow you to have dynamic IPs for your Nagios server.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | cache allowed hosts                     |
| Default value: | `true`                                  |


**Sample:**

```
[/settings/default]
# Cache list of allowed hosts
cache allowed hosts=true
```

#### NRPE PAYLOAD ENCODING <a id="/settings/default/encoding"></a>




| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | encoding                                |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | _N/A_                                   |


**Sample:**

```
[/settings/default]
# NRPE PAYLOAD ENCODING
encoding=
```

#### INBOX <a id="/settings/default/inbox"></a>

The default channel to post incoming messages on


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | inbox                                   |
| Default value: | `inbox`                                 |


**Sample:**

```
[/settings/default]
# INBOX
inbox=inbox
```

#### Password <a id="/settings/default/password"></a>

Password an inbound caller has to present. Stored hashed (pbkdf2-sha256$...) when written by \`nscp web install\` or \`nscp web password --set\`; a clear-text value written by hand is still accepted, and is hashed in place when re-set. This is a password to verify against, not key material: NSCA encrypts with its shared secret instead of verifying it, so it keeps its own key under /settings/NSCA/server (or the NSCAClient default target) and never reads this one.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | password                                |
| Default value: | _N/A_                                   |


**Sample:**

```
[/settings/default]
# Password
password=
```

=== "Windows / Linux"

    #### Script root <a id="/settings/default/script root"></a>

    The folder this module's scripts live in: ${scripts} by default (empty, or \`default\`). \`fleet\` is ${fleet-folder}/scripts, where the fleet sync stages a bundle's \`scripts/\` entries - a bundle that ships scripts sets this to \`fleet\` and refers to them as \`scripts\\<name>\`. \`shared\` is ${shared-path}/scripts; any other value is a folder (${...} tokens expanded). Python and Lua scripts live in its \`python\` and \`lua\` sub-folders. An external script is started in the folder *above* it, with a relative command such as \`scripts\\check.bat\` resolved against that folder - the rule the default layout has always followed, so a scripts folder moved elsewhere runs unchanged, scripts that call each other by relative path included. Set it under [/settings/default] to apply to every script module at once. SECURITY: whoever can write to this folder can change what the service runs. It is also what ext-scr show/delete are confined to and where ext-scr add --import copies to; ext-scr add --script <path> is not bounded by it (an administrator-only action, equivalent to editing the configuration directly).


    | Key            | Description                             |
    |----------------|-----------------------------------------|
    | Path:          | [/settings/default](#/settings/default) |
    | Key:           | script root                             |
    | Default value: | _N/A_                                   |


    **Sample:**

    ```
    [/settings/default]
    # Script root
    script root=
    ```

=== "macOS"

    #### Script root <a id="/settings/default/script root"></a>

    The folder this module's scripts live in: ${scripts} by default (empty, or \`default\`). \`fleet\` is ${fleet-folder}/scripts, where the fleet sync stages a bundle's \`scripts/\` entries - a bundle that ships scripts sets this to \`fleet\` and refers to them as \`scripts\\<name>\`. \`shared\` is ${shared-path}/scripts; any other value is a folder (${...} tokens expanded). Python and Lua scripts live in its \`python\` and \`lua\` sub-folders. An external script is started in the folder *above* it, with a relative command such as \`scripts\\check.bat\` resolved against that folder - the rule the default layout has always followed, so a scripts folder moved elsewhere runs unchanged, scripts that call each other by relative path included. Set it under [/settings/default] to apply to every script module at once. SECURITY: whoever can write to this folder can change what the service runs.


    | Key            | Description                             |
    |----------------|-----------------------------------------|
    | Path:          | [/settings/default](#/settings/default) |
    | Key:           | script root                             |
    | Default value: | _N/A_                                   |


    **Sample:**

    ```
    [/settings/default]
    # Script root
    script root=
    ```

#### LISTEN QUEUE <a id="/settings/default/socket queue size"></a>

Number of sockets to queue before starting to refuse new incoming connections. This can be used to tweak the amount of simultaneous sockets that the server accepts.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | socket queue size                       |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | `0`                                     |


**Sample:**

```
[/settings/default]
# LISTEN QUEUE
socket queue size=0
```

#### THREAD POOL <a id="/settings/default/thread pool"></a>




| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | thread pool                             |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | `10`                                    |


**Sample:**

```
[/settings/default]
# THREAD POOL
thread pool=10
```

#### TIMEOUT <a id="/settings/default/timeout"></a>

Timeout (in seconds) when reading packets on incoming sockets. If the data has not arrived within this time we will bail out.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | timeout                                 |
| Default value: | `30`                                    |


**Sample:**

```
[/settings/default]
# TIMEOUT
timeout=30
```

#### Timezone <a id="/settings/default/timezone"></a>

Timezone used to render dates such as boot time. Accepts 'local' (default), 'utc', or any POSIX TZ string parseable by Boost.Date_time (e.g. 'MST-07' or 'EST-05EDT,M3.2.0,M11.1.0').


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/default](#/settings/default) |
| Key:           | timezone                                |
| Advanced:      | Yes (means it is not commonly used)     |
| Default value: | `local`                                 |


**Sample:**

```
[/settings/default]
# Timezone
timezone=local
```
