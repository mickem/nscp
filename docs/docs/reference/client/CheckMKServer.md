# CheckMKServer

A server that listens for incoming check_mk connection and processes incoming requests.

## Enable module

To enable this module and allow using the commands you need to add `CheckMKServer = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
CheckMKServer = enabled
```


## Configuration

| Path / Section                                               | Description              |
|--------------------------------------------------------------|--------------------------|
| [/settings/check_mk/server](#check-mk-server-section)        | CHECK MK SERVER SECTION  |
| [/settings/check_mk/server/local](#local-check-entries)      | LOCAL CHECK ENTRIES      |
| [/settings/check_mk/server/mrpe](#mrpe-entries)              | MRPE ENTRIES             |
| [/settings/check_mk/server/scripts](#lua-scripts-deprecated) | LUA SCRIPTS (DEPRECATED) |
| [/settings/default](#default-values)                         | Default values           |


### CHECK MK SERVER SECTION <a id="/settings/check_mk/server"></a>

Section for check_mk (CheckMKServer.dll) protocol options.

| Key                                                  | Default Value                       | Description                         |
|------------------------------------------------------|-------------------------------------|-------------------------------------|
| [allowed ciphers](#allowed-ciphers)                  | ALL:!ADH:!LOW:!EXP:!MD5:@STRENGTH   | ALLOWED CIPHERS                     |
| [allowed hosts](#allowed-hosts)                      | 127.0.0.1                           | Allowed hosts                       |
| [bind to](#bind-to-address)                          |                                     | BIND TO ADDRESS                     |
| [ca](#ca)                                            | ${certificate-path}/ca.pem          | CA                                  |
| [cache allowed hosts](#cache-list-of-allowed-hosts)  | true                                | Cache list of allowed hosts         |
| [certificate](#ssl-certificate)                      | ${certificate-path}/certificate.pem | SSL CERTIFICATE                     |
| [certificate format](#certificate-format)            | PEM                                 | CERTIFICATE FORMAT                  |
| [certificate key](#ssl-certificate)                  |                                     | SSL CERTIFICATE                     |
| [debug verify](#debug-peer-certificate-verification) | false                               | Debug peer certificate verification |
| [dh](#dh-key)                                        |                                     | DH KEY                              |
| [local channel](#local-submission-channel)           | check_mk-local                      | LOCAL SUBMISSION CHANNEL            |
| [mrpe channel](#mrpe-submission-channel)             | check_mk-mrpe                       | MRPE SUBMISSION CHANNEL             |
| [port](#port-number)                                 | 6556                                | PORT NUMBER                         |
| [script](#lua-script)                                | default_check_mk.lua                | LUA SCRIPT                          |
| [script root](#script-root)                          |                                     | Script root                         |
| [socket queue size](#listen-queue)                   | 0                                   | LISTEN QUEUE                        |
| [ssl options](#verify-mode)                          |                                     | VERIFY MODE                         |
| [submission ttl](#submitted-result-ttl)              | 60                                  | SUBMITTED RESULT TTL                |
| [thread pool](#thread-pool)                          | 10                                  | THREAD POOL                         |
| [timeout](#timeout)                                  | 30                                  | TIMEOUT                             |
| [tls version](#tls-version-to-use)                   | tlsv1.2+                            | TLS version to use                  |
| [use ssl](#enable-ssl-encryption)                    | false                               | ENABLE SSL ENCRYPTION               |
| [verify mode](#verify-mode)                          | none                                | VERIFY MODE                         |


```ini
# Section for check_mk (CheckMKServer.dll) protocol options.
[/settings/check_mk/server]
allowed ciphers=ALL:!ADH:!LOW:!EXP:!MD5:@STRENGTH
allowed hosts=127.0.0.1
ca=${certificate-path}/ca.pem
cache allowed hosts=true
certificate=${certificate-path}/certificate.pem
certificate format=PEM
debug verify=false
local channel=check_mk-local
mrpe channel=check_mk-mrpe
port=6556
script=default_check_mk.lua
socket queue size=0
submission ttl=60
thread pool=10
timeout=30
tls version=tlsv1.2+
use ssl=false
verify mode=none
```

#### ALLOWED CIPHERS <a id="/settings/check_mk/server/allowed ciphers"></a>

The chipers which are allowed to be used.
The default here will differ is used in "insecure" mode or not. check_nrpe uses a very old chipers and should preferably not be used. For details of chipers please see the OPEN ssl documentation: https://www.openssl.org/docs/apps/ciphers.html


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | allowed ciphers                                         |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | `ALL:!ADH:!LOW:!EXP:!MD5:@STRENGTH`                     |


**Sample:**

```
[/settings/check_mk/server]
# ALLOWED CIPHERS
allowed ciphers=ALL:!ADH:!LOW:!EXP:!MD5:@STRENGTH
```

#### Allowed hosts <a id="/settings/check_mk/server/allowed hosts"></a>

A comma separated list of allowed hosts. You can use a /N prefix length (10.0.0.0/24) or * (10.0.0.*) to create ranges.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | allowed hosts                                           |
| Default value: | `127.0.0.1`                                             |


**Sample:**

```
[/settings/check_mk/server]
# Allowed hosts
allowed hosts=127.0.0.1
```

#### BIND TO ADDRESS <a id="/settings/check_mk/server/bind to"></a>

Allows you to bind server to a specific local address. This has to be a dotted ip address not a host name. Leaving this blank will bind to all available IP addresses.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | bind to                                                 |
| Default value: | _N/A_                                                   |


**Sample:**

```
[/settings/check_mk/server]
# BIND TO ADDRESS
bind to=
```

#### CA <a id="/settings/check_mk/server/ca"></a>




| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | ca                                                      |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | `${certificate-path}/ca.pem`                            |


**Sample:**

```
[/settings/check_mk/server]
# CA
ca=${certificate-path}/ca.pem
```

#### Cache list of allowed hosts <a id="/settings/check_mk/server/cache allowed hosts"></a>

If host names (DNS entries) should be cached, improves speed and security somewhat but won't allow you to have dynamic IPs for your Nagios server.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | cache allowed hosts                                     |
| Default value: | `true`                                                  |


**Sample:**

```
[/settings/check_mk/server]
# Cache list of allowed hosts
cache allowed hosts=true
```

#### SSL CERTIFICATE <a id="/settings/check_mk/server/certificate"></a>




| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | certificate                                             |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | `${certificate-path}/certificate.pem`                   |


**Sample:**

```
[/settings/check_mk/server]
# SSL CERTIFICATE
certificate=${certificate-path}/certificate.pem
```

#### CERTIFICATE FORMAT <a id="/settings/check_mk/server/certificate format"></a>




| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | certificate format                                      |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | `PEM`                                                   |


**Sample:**

```
[/settings/check_mk/server]
# CERTIFICATE FORMAT
certificate format=PEM
```

#### SSL CERTIFICATE <a id="/settings/check_mk/server/certificate key"></a>




| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | certificate key                                         |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | _N/A_                                                   |


**Sample:**

```
[/settings/check_mk/server]
# SSL CERTIFICATE
certificate key=
```

#### Debug peer certificate verification <a id="/settings/check_mk/server/debug verify"></a>

Set this to tru to output certificate verification errors, these are outputed to stdout (not the log).


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | debug verify                                            |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | `false`                                                 |


**Sample:**

```
[/settings/check_mk/server]
# Debug peer certificate verification
debug verify=false
```

#### DH KEY <a id="/settings/check_mk/server/dh"></a>




| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | dh                                                      |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | _N/A_                                                   |


**Sample:**

```
[/settings/check_mk/server]
# DH KEY
dh=
```

#### LOCAL SUBMISSION CHANNEL <a id="/settings/check_mk/server/local channel"></a>

Channel name passive check results land on to be relayed as cached <<<local>>> entries.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | local channel                                           |
| Default value: | `check_mk-local`                                        |


**Sample:**

```
[/settings/check_mk/server]
# LOCAL SUBMISSION CHANNEL
local channel=check_mk-local
```

#### MRPE SUBMISSION CHANNEL <a id="/settings/check_mk/server/mrpe channel"></a>

Channel name passive check results land on to be relayed as cached <<<mrpe>>> entries.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | mrpe channel                                            |
| Default value: | `check_mk-mrpe`                                         |


**Sample:**

```
[/settings/check_mk/server]
# MRPE SUBMISSION CHANNEL
mrpe channel=check_mk-mrpe
```

#### PORT NUMBER <a id="/settings/check_mk/server/port"></a>

Port to use for check_mk.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | port                                                    |
| Default value: | `6556`                                                  |


**Sample:**

```
[/settings/check_mk/server]
# PORT NUMBER
port=6556
```

#### LUA SCRIPT <a id="/settings/check_mk/server/script"></a>

Lua script that renders the check_mk agent output, resolved under the script root (e.g. \`scripts/lua/\`). It must register the agent callback with \`check_mk.server(<function>)\`.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | script                                                  |
| Default value: | `default_check_mk.lua`                                  |


**Sample:**

```
[/settings/check_mk/server]
# LUA SCRIPT
script=default_check_mk.lua
```

#### Script root <a id="/settings/check_mk/server/script root"></a>

The folder this module's scripts live in: ${scripts} by default (empty, or \`default\`). \`fleet\` is ${fleet-folder}/scripts, where the fleet sync stages a bundle's \`scripts/\` entries - a bundle that ships scripts sets this to \`fleet\` and refers to them as \`scripts\\<name>\`. \`shared\` is ${shared-path}/scripts; any other value is a folder (${...} tokens expanded). Python and Lua scripts live in its \`python\` and \`lua\` sub-folders. An external script is started in the folder *above* it, with a relative command such as \`scripts\\check.bat\` resolved against that folder - the rule the default layout has always followed, so a scripts folder moved elsewhere runs unchanged, scripts that call each other by relative path included. Set it under [/settings/default] to apply to every script module at once. SECURITY: whoever can write to this folder can change what the service runs.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | script root                                             |
| Default value: | _N/A_                                                   |


**Sample:**

```
[/settings/check_mk/server]
# Script root
script root=
```

#### LISTEN QUEUE <a id="/settings/check_mk/server/socket queue size"></a>

Number of sockets to queue before starting to refuse new incoming connections. This can be used to tweak the amount of simultaneous sockets that the server accepts.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | socket queue size                                       |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | `0`                                                     |


**Sample:**

```
[/settings/check_mk/server]
# LISTEN QUEUE
socket queue size=0
```

#### VERIFY MODE <a id="/settings/check_mk/server/ssl options"></a>

Comma separated list of verification flags to set on the SSL socket.

default-workarounds	Various workarounds for what I understand to be broken ssl implementations
no-sslv2	Do not use the SSLv2 protocol (prefer tls version instead).
no-sslv3	Do not use the SSLv3 protocol (prefer tls version instead).
no-tlsv1	Do not use the TLSv1 protocol (prefer tls version instead).
no-tlsv1_1	Do not use the TLSv1.1 protocol (prefer tls version instead).
no-tlsv1_2	Do not use the TLSv1.2 protocol (prefer tls version instead).
no-tlsv1_3	Do not use the TLSv1.3 protocol (prefer tls version instead).
single-dh-use	Always create a new key when using temporary/ephemeral DH parameters. This option must be used to prevent small subgroup attacks, when the DH parameters were not generated using "strong" primes (e.g. when using DSA-parameters).





| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | ssl options                                             |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | _N/A_                                                   |


**Sample:**

```
[/settings/check_mk/server]
# VERIFY MODE
ssl options=
```

#### SUBMITTED RESULT TTL <a id="/settings/check_mk/server/submission ttl"></a>

How long (seconds) a submitted check result is advertised as fresh in the cached(...) header. Should be at least the scheduler interval that submits it.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | submission ttl                                          |
| Default value: | `60`                                                    |


**Sample:**

```
[/settings/check_mk/server]
# SUBMITTED RESULT TTL
submission ttl=60
```

#### THREAD POOL <a id="/settings/check_mk/server/thread pool"></a>




| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | thread pool                                             |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | `10`                                                    |


**Sample:**

```
[/settings/check_mk/server]
# THREAD POOL
thread pool=10
```

#### TIMEOUT <a id="/settings/check_mk/server/timeout"></a>

Timeout (in seconds) when reading packets on incoming sockets. If the data has not arrived within this time we will bail out.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | timeout                                                 |
| Default value: | `30`                                                    |


**Sample:**

```
[/settings/check_mk/server]
# TIMEOUT
timeout=30
```

#### TLS version to use <a id="/settings/check_mk/server/tls version"></a>

Valid options are tlsv1.3, tlsv1.2, tlsv1.1, tlsv1.0, sslv3 as well as tlsv1.3+, tlsv1.2+, tlsv1.1+, tlsv1.0+, sslv3+ (Which uses the version mentioned and above)


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | tls version                                             |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | `tlsv1.2+`                                              |


**Sample:**

```
[/settings/check_mk/server]
# TLS version to use
tls version=tlsv1.2+
```

#### ENABLE SSL ENCRYPTION <a id="/settings/check_mk/server/use ssl"></a>

This option controls if SSL should be enabled.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | use ssl                                                 |
| Default value: | `false`                                                 |


**Sample:**

```
[/settings/check_mk/server]
# ENABLE SSL ENCRYPTION
use ssl=false
```

#### VERIFY MODE <a id="/settings/check_mk/server/verify mode"></a>

Comma separated list of verification flags to set on the SSL socket. An unknown flag is rejected and the listener refuses to start, so a typo cannot quietly leave the peer unverified.

none	The server will not send a client certificate request to the client, so the client will not send a certificate.
peer (or certificate)	The server sends a client certificate request to the client and the certificate returned (if any) is checked.
fail-if-no-cert (or fail-if-no-peer-cert, client-certificate)	if the client did not return a certificate, the TLS/SSL handshake is immediately terminated. This flag must be used together with peer.
peer-cert	Alias for peer and fail-if-no-cert.
workarounds	Various bug workarounds.
single	Always create a new key when using tmp_dh parameters.
client-once	Only request a client certificate on the initial TLS/SSL handshake. This flag must be used together with verify-peer





| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/server](#/settings/check_mk/server) |
| Key:           | verify mode                                             |
| Advanced:      | Yes (means it is not commonly used)                     |
| Default value: | `none`                                                  |


**Sample:**

```
[/settings/check_mk/server]
# VERIFY MODE
verify mode=none
```

### LOCAL CHECK ENTRIES <a id="/settings/check_mk/server/local"></a>

Each key under this path becomes a Checkmk service in <<<local>>> with the value `command=<nscp-command> [args...]`.
Example:
  CPU Load = command=check_cpu warn=load>80


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.






### MRPE ENTRIES <a id="/settings/check_mk/server/mrpe"></a>

Each key under this path becomes a Checkmk service in <<<mrpe>>> with the value `command=<nscp-command> [args...]`.
Example:
  Uptime = command=check_uptime warn=uptime<2d


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.






### LUA SCRIPTS (DEPRECATED) <a id="/settings/check_mk/server/scripts"></a>

Deprecated: use the `script` key in /settings/check_mk/server instead. Lua scripts to load, as `<alias> = <file>`. Still read for existing configurations: while this section has entries they are loaded instead of `script`, and a warning is logged.


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.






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
