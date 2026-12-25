# NSCAServer

A server that listens for incoming NSCA connection and processes incoming requests.

## Enable module

To enable this module and allow using the commands you need to add `NSCAServer = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
NSCAServer = enabled
```


## Configuration

| Path / Section                                | Description         |
|-----------------------------------------------|---------------------|
| [/settings/NSCA/server](#nsca-server-section) | NSCA SERVER SECTION |
| [/settings/default](#default-values)          | Default values      |


### NSCA SERVER SECTION <a id="/settings/NSCA/server"></a>

Section for NSCA (NSCAServer) (check_nsca) protocol options.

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
| [encryption](#encryption)                            | aes256                              | ENCRYPTION                          |
| [inbox](#inbox)                                      | inbox                               | INBOX                               |
| [password](#password)                                |                                     | Password                            |
| [payload length](#payload-length)                    | 512                                 | PAYLOAD LENGTH                      |
| [performance data](#performance-data)                | true                                | PERFORMANCE DATA                    |
| [port](#port-number)                                 | 5667                                | PORT NUMBER                         |
| [socket queue size](#listen-queue)                   | 0                                   | LISTEN QUEUE                        |
| [ssl options](#verify-mode)                          |                                     | VERIFY MODE                         |
| [thread pool](#thread-pool)                          | 10                                  | THREAD POOL                         |
| [timeout](#timeout)                                  | 30                                  | TIMEOUT                             |
| [timezone](#timezone)                                | utc                                 | TIMEZONE                            |
| [tls version](#tls-version-to-use)                   | tlsv1.2+                            | TLS version to use                  |
| [use ssl](#enable-ssl-encryption)                    | false                               | ENABLE SSL ENCRYPTION               |
| [verify mode](#verify-mode)                          | none                                | VERIFY MODE                         |


```ini
# Section for NSCA (NSCAServer) (check_nsca) protocol options.
[/settings/NSCA/server]
allowed ciphers=ALL:!ADH:!LOW:!EXP:!MD5:@STRENGTH
allowed hosts=127.0.0.1
ca=${certificate-path}/ca.pem
cache allowed hosts=true
certificate=${certificate-path}/certificate.pem
certificate format=PEM
debug verify=false
encryption=aes256
inbox=inbox
payload length=512
performance data=true
port=5667
socket queue size=0
thread pool=10
timeout=30
timezone=utc
tls version=tlsv1.2+
use ssl=false
verify mode=none
```

#### ALLOWED CIPHERS <a id="/settings/NSCA/server/allowed ciphers"></a>

The chipers which are allowed to be used.
The default here will differ is used in "insecure" mode or not. check_nrpe uses a very old chipers and should preferably not be used. For details of chipers please see the OPEN ssl documentation: https://www.openssl.org/docs/apps/ciphers.html


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | allowed ciphers                                 |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `ALL:!ADH:!LOW:!EXP:!MD5:@STRENGTH`             |


**Sample:**

```
[/settings/NSCA/server]
# ALLOWED CIPHERS
allowed ciphers=ALL:!ADH:!LOW:!EXP:!MD5:@STRENGTH
```

#### Allowed hosts <a id="/settings/NSCA/server/allowed hosts"></a>

A comma separated list of allowed hosts. You can use a /N prefix length (10.0.0.0/24) or * (10.0.0.*) to create ranges.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | allowed hosts                                   |
| Default value: | `127.0.0.1`                                     |


**Sample:**

```
[/settings/NSCA/server]
# Allowed hosts
allowed hosts=127.0.0.1
```

#### BIND TO ADDRESS <a id="/settings/NSCA/server/bind to"></a>

Allows you to bind server to a specific local address. This has to be a dotted ip address not a host name. Leaving this blank will bind to all available IP addresses.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | bind to                                         |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NSCA/server]
# BIND TO ADDRESS
bind to=
```

#### CA <a id="/settings/NSCA/server/ca"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | ca                                              |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `${certificate-path}/ca.pem`                    |


**Sample:**

```
[/settings/NSCA/server]
# CA
ca=${certificate-path}/ca.pem
```

#### Cache list of allowed hosts <a id="/settings/NSCA/server/cache allowed hosts"></a>

If host names (DNS entries) should be cached, improves speed and security somewhat but won't allow you to have dynamic IPs for your Nagios server.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | cache allowed hosts                             |
| Default value: | `true`                                          |


**Sample:**

```
[/settings/NSCA/server]
# Cache list of allowed hosts
cache allowed hosts=true
```

#### SSL CERTIFICATE <a id="/settings/NSCA/server/certificate"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | certificate                                     |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `${certificate-path}/certificate.pem`           |


**Sample:**

```
[/settings/NSCA/server]
# SSL CERTIFICATE
certificate=${certificate-path}/certificate.pem
```

#### CERTIFICATE FORMAT <a id="/settings/NSCA/server/certificate format"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | certificate format                              |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `PEM`                                           |


**Sample:**

```
[/settings/NSCA/server]
# CERTIFICATE FORMAT
certificate format=PEM
```

#### SSL CERTIFICATE <a id="/settings/NSCA/server/certificate key"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | certificate key                                 |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NSCA/server]
# SSL CERTIFICATE
certificate key=
```

#### Debug peer certificate verification <a id="/settings/NSCA/server/debug verify"></a>

Set this to tru to output certificate verification errors, these are outputed to stdout (not the log).


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | debug verify                                    |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `false`                                         |


**Sample:**

```
[/settings/NSCA/server]
# Debug peer certificate verification
debug verify=false
```

#### DH KEY <a id="/settings/NSCA/server/dh"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | dh                                              |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NSCA/server]
# DH KEY
dh=
```

#### ENCRYPTION <a id="/settings/NSCA/server/encryption"></a>

Name of encryption algorithm to use.
Has to be the same as your agent i using or it wont work at all.This is also independent of SSL and generally used instead of SSL.
Available encryption algorithms are:
none = No Encryption (not safe)
xor = XOR
des = DES
3des = DES-EDE3
cast128 = CAST-128
xtea = XTEA
blowfish = Blowfish
twofish = Twofish
rc2 = RC2
aes128 = AES
aes192 = AES
aes = AES
serpent = Serpent
gost = GOST


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | encryption                                      |
| Default value: | `aes256`                                        |


**Sample:**

```
[/settings/NSCA/server]
# ENCRYPTION
encryption=aes256
```

#### INBOX <a id="/settings/NSCA/server/inbox"></a>

The default channel to post incoming messages on


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | inbox                                           |
| Default value: | `inbox`                                         |


**Sample:**

```
[/settings/NSCA/server]
# INBOX
inbox=inbox
```

#### Password <a id="/settings/NSCA/server/password"></a>

The NSCA encryption key: the same value every host submitting to this agent uses. Required whenever encryption is enabled - without it the module still loads but opens no port (no listener) until a key is set, since an empty password is a well-known key. Inherited from nowhere: not /settings/default (the hashed password inbound protocols verify against) and not the NSCAClient target (the key this agent submits to a remote daemon with, which is a different secret).


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | password                                        |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NSCA/server]
# Password
password=
```

#### PAYLOAD LENGTH <a id="/settings/NSCA/server/payload length"></a>

Length of payload to/from the NSCA agent. This is a hard specific value so you have to "configure" (read recompile) your NSCA agent to use the same value for it to work.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | payload length                                  |
| Default value: | `512`                                           |


**Sample:**

```
[/settings/NSCA/server]
# PAYLOAD LENGTH
payload length=512
```

#### PERFORMANCE DATA <a id="/settings/NSCA/server/performance data"></a>

Send performance data back to nagios (set this to false to remove all performance data).


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | performance data                                |
| Default value: | `true`                                          |


**Sample:**

```
[/settings/NSCA/server]
# PERFORMANCE DATA
performance data=true
```

#### PORT NUMBER <a id="/settings/NSCA/server/port"></a>

Port to use for NSCA.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | port                                            |
| Default value: | `5667`                                          |


**Sample:**

```
[/settings/NSCA/server]
# PORT NUMBER
port=5667
```

#### LISTEN QUEUE <a id="/settings/NSCA/server/socket queue size"></a>

Number of sockets to queue before starting to refuse new incoming connections. This can be used to tweak the amount of simultaneous sockets that the server accepts.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | socket queue size                               |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `0`                                             |


**Sample:**

```
[/settings/NSCA/server]
# LISTEN QUEUE
socket queue size=0
```

#### VERIFY MODE <a id="/settings/NSCA/server/ssl options"></a>

Comma separated list of verification flags to set on the SSL socket.

default-workarounds	Various workarounds for what I understand to be broken ssl implementations
no-sslv2	Do not use the SSLv2 protocol (prefer tls version instead).
no-sslv3	Do not use the SSLv3 protocol (prefer tls version instead).
no-tlsv1	Do not use the TLSv1 protocol (prefer tls version instead).
no-tlsv1_1	Do not use the TLSv1.1 protocol (prefer tls version instead).
no-tlsv1_2	Do not use the TLSv1.2 protocol (prefer tls version instead).
no-tlsv1_3	Do not use the TLSv1.3 protocol (prefer tls version instead).
single-dh-use	Always create a new key when using temporary/ephemeral DH parameters. This option must be used to prevent small subgroup attacks, when the DH parameters were not generated using "strong" primes (e.g. when using DSA-parameters).





| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | ssl options                                     |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NSCA/server]
# VERIFY MODE
ssl options=
```

#### THREAD POOL <a id="/settings/NSCA/server/thread pool"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | thread pool                                     |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `10`                                            |


**Sample:**

```
[/settings/NSCA/server]
# THREAD POOL
thread pool=10
```

#### TIMEOUT <a id="/settings/NSCA/server/timeout"></a>

Timeout (in seconds) when reading packets on incoming sockets. If the data has not arrived within this time we will bail out.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | timeout                                         |
| Default value: | `30`                                            |


**Sample:**

```
[/settings/NSCA/server]
# TIMEOUT
timeout=30
```

#### TIMEZONE <a id="/settings/NSCA/server/timezone"></a>

Reference timezone for the wire timestamp emitted in the IV packet and used by the replay-window check. The protocol specification calls for UTC (default). Set to 'local' (or any POSIX TZ string) only when interoperating with a legacy agent that wrote local-clock-as-Unix-time into the wire field. Both ends must agree on the value.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | timezone                                        |
| Default value: | `utc`                                           |


**Sample:**

```
[/settings/NSCA/server]
# TIMEZONE
timezone=utc
```

#### TLS version to use <a id="/settings/NSCA/server/tls version"></a>

Valid options are tlsv1.3, tlsv1.2, tlsv1.1, tlsv1.0, sslv3 as well as tlsv1.3+, tlsv1.2+, tlsv1.1+, tlsv1.0+, sslv3+ (Which uses the version mentioned and above)


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | tls version                                     |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `tlsv1.2+`                                      |


**Sample:**

```
[/settings/NSCA/server]
# TLS version to use
tls version=tlsv1.2+
```

#### ENABLE SSL ENCRYPTION <a id="/settings/NSCA/server/use ssl"></a>

This option controls if SSL should be enabled.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | use ssl                                         |
| Default value: | `false`                                         |


**Sample:**

```
[/settings/NSCA/server]
# ENABLE SSL ENCRYPTION
use ssl=false
```

#### VERIFY MODE <a id="/settings/NSCA/server/verify mode"></a>

Comma separated list of verification flags to set on the SSL socket. An unknown flag is rejected and the listener refuses to start, so a typo cannot quietly leave the peer unverified.

none	The server will not send a client certificate request to the client, so the client will not send a certificate.
peer (or certificate)	The server sends a client certificate request to the client and the certificate returned (if any) is checked.
fail-if-no-cert (or fail-if-no-peer-cert, client-certificate)	if the client did not return a certificate, the TLS/SSL handshake is immediately terminated. This flag must be used together with peer.
peer-cert	Alias for peer and fail-if-no-cert.
workarounds	Various bug workarounds.
single	Always create a new key when using tmp_dh parameters.
client-once	Only request a client certificate on the initial TLS/SSL handshake. This flag must be used together with verify-peer





| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NSCA/server](#/settings/NSCA/server) |
| Key:           | verify mode                                     |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `none`                                          |


**Sample:**

```
[/settings/NSCA/server]
# VERIFY MODE
verify mode=none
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
