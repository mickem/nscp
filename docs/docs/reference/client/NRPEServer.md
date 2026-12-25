# NRPEServer

A server that listens for incoming NRPE connection and processes incoming requests.

#### Getting started

See the [Getting Started](https://nsclient.org/docs/getting-started/) guide for information on using the NRPE Server.

## Enable module

To enable this module and allow using the commands you need to add `NRPEServer = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
NRPEServer = enabled
```


## Configuration

| Path / Section                        | Description    |
|---------------------------------------|----------------|
| [/settings/NRPE/server](#nrpe-server) | NRPE Server    |
| [/settings/default](#default-values)  | Default values |


### NRPE Server <a id="/settings/NRPE/server"></a>

Section for NRPE (NRPEServer.dll) (check_nrpe) protocol options.

| Key                                                       | Default Value                            | Description                            |
|-----------------------------------------------------------|------------------------------------------|----------------------------------------|
| [allow arguments](#command-argument-processing)           | false                                    | COMMAND ARGUMENT PROCESSING            |
| [allow nasty characters](#command-allow-nasty-meta-chars) | false                                    | COMMAND ALLOW NASTY META CHARS         |
| [allowed ciphers](#allowed-ciphers)                       | ALL:!aNULL:!ADH:!LOW:!EXP:!MD5:@STRENGTH | ALLOWED CIPHERS                        |
| [allowed hosts](#allowed-hosts)                           | 127.0.0.1                                | Allowed hosts                          |
| [bind to](#bind-to-address)                               |                                          | BIND TO ADDRESS                        |
| [ca](#ca)                                                 | ${certificate-path}/ca.pem               | CA                                     |
| [cache allowed hosts](#cache-list-of-allowed-hosts)       | true                                     | Cache list of allowed hosts            |
| [certificate](#ssl-certificate)                           | ${certificate-path}/certificate.pem      | SSL CERTIFICATE                        |
| [certificate format](#certificate-format)                 | PEM                                      | CERTIFICATE FORMAT                     |
| [certificate key](#ssl-certificate)                       |                                          | SSL CERTIFICATE                        |
| [client identity source](#client-identity-source)         | none                                     | CLIENT IDENTITY SOURCE                 |
| [debug verify](#debug-peer-certificate-verification)      | false                                    | Debug peer certificate verification    |
| [dh](#dh-key)                                             | ${nrpe-dh}/nrpe_dh_2048.pem              | DH KEY                                 |
| [encoding](#nrpe-payload-encoding)                        |                                          | NRPE PAYLOAD ENCODING                  |
| [expose version](#expose-version-in-ping-reply)           | true                                     | EXPOSE VERSION IN PING REPLY           |
| [extended response](#extended-response)                   | true                                     | EXTENDED RESPONSE                      |
| [insecure](#allow-insecure-chiphers-and-encryption)       | false                                    | ALLOW INSECURE CHIPHERS and ENCRYPTION |
| [payload length](#payload-length)                         | 1024                                     | PAYLOAD LENGTH                         |
| [performance data](#performance-data)                     | true                                     | PERFORMANCE DATA                       |
| [port](#port-number)                                      | 5666                                     | PORT NUMBER                            |
| [socket queue size](#listen-queue)                        | 0                                        | LISTEN QUEUE                           |
| [ssl options](#verify-mode)                               |                                          | VERIFY MODE                            |
| [thread pool](#thread-pool)                               | 10                                       | THREAD POOL                            |
| [timeout](#timeout)                                       | 30                                       | TIMEOUT                                |
| [tls version](#tls-version-to-use)                        | tlsv1.2+                                 | TLS version to use                     |
| [use ssl](#enable-ssl-encryption)                         | true                                     | ENABLE SSL ENCRYPTION                  |
| [verify mode](#verify-mode)                               | none                                     | VERIFY MODE                            |


```ini
# Section for NRPE (NRPEServer.dll) (check_nrpe) protocol options.
[/settings/NRPE/server]
allow arguments=false
allow nasty characters=false
allowed ciphers=ALL:!aNULL:!ADH:!LOW:!EXP:!MD5:@STRENGTH
allowed hosts=127.0.0.1
ca=${certificate-path}/ca.pem
cache allowed hosts=true
certificate=${certificate-path}/certificate.pem
certificate format=PEM
client identity source=none
debug verify=false
dh=${nrpe-dh}/nrpe_dh_2048.pem
expose version=true
extended response=true
insecure=false
payload length=1024
performance data=true
port=5666
socket queue size=0
thread pool=10
timeout=30
tls version=tlsv1.2+
use ssl=true
verify mode=none
```

#### COMMAND ARGUMENT PROCESSING <a id="/settings/NRPE/server/allow arguments"></a>

This option determines whether or not the we will allow clients to specify arguments to commands that are executed.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | allow arguments                                 |
| Default value: | `false`                                         |


**Sample:**

```
[/settings/NRPE/server]
# COMMAND ARGUMENT PROCESSING
allow arguments=false
```

#### COMMAND ALLOW NASTY META CHARS <a id="/settings/NRPE/server/allow nasty characters"></a>

This option determines whether or not the we will allow clients to specify nasty (as in \|\`&><'"\\[]{}) characters in arguments.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | allow nasty characters                          |
| Default value: | `false`                                         |


**Sample:**

```
[/settings/NRPE/server]
# COMMAND ALLOW NASTY META CHARS
allow nasty characters=false
```

#### ALLOWED CIPHERS <a id="/settings/NRPE/server/allowed ciphers"></a>

The chipers which are allowed to be used.
The default here will differ is used in "insecure" mode or not. check_nrpe uses a very old chipers and should preferably not be used. For details of chipers please see the OPEN ssl documentation: https://www.openssl.org/docs/apps/ciphers.html


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | allowed ciphers                                 |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `ALL:!aNULL:!ADH:!LOW:!EXP:!MD5:@STRENGTH`      |


**Sample:**

```
[/settings/NRPE/server]
# ALLOWED CIPHERS
allowed ciphers=ALL:!aNULL:!ADH:!LOW:!EXP:!MD5:@STRENGTH
```

#### Allowed hosts <a id="/settings/NRPE/server/allowed hosts"></a>

A comma separated list of allowed hosts. You can use a /N prefix length (10.0.0.0/24) or * (10.0.0.*) to create ranges.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | allowed hosts                                   |
| Default value: | `127.0.0.1`                                     |


**Sample:**

```
[/settings/NRPE/server]
# Allowed hosts
allowed hosts=127.0.0.1
```

#### BIND TO ADDRESS <a id="/settings/NRPE/server/bind to"></a>

Allows you to bind server to a specific local address. This has to be a dotted ip address not a host name. Leaving this blank will bind to all available IP addresses.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | bind to                                         |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NRPE/server]
# BIND TO ADDRESS
bind to=
```

#### CA <a id="/settings/NRPE/server/ca"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | ca                                              |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `${certificate-path}/ca.pem`                    |


**Sample:**

```
[/settings/NRPE/server]
# CA
ca=${certificate-path}/ca.pem
```

#### Cache list of allowed hosts <a id="/settings/NRPE/server/cache allowed hosts"></a>

If host names (DNS entries) should be cached, improves speed and security somewhat but won't allow you to have dynamic IPs for your Nagios server.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | cache allowed hosts                             |
| Default value: | `true`                                          |


**Sample:**

```
[/settings/NRPE/server]
# Cache list of allowed hosts
cache allowed hosts=true
```

#### SSL CERTIFICATE <a id="/settings/NRPE/server/certificate"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | certificate                                     |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `${certificate-path}/certificate.pem`           |


**Sample:**

```
[/settings/NRPE/server]
# SSL CERTIFICATE
certificate=${certificate-path}/certificate.pem
```

#### CERTIFICATE FORMAT <a id="/settings/NRPE/server/certificate format"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | certificate format                              |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `PEM`                                           |


**Sample:**

```
[/settings/NRPE/server]
# CERTIFICATE FORMAT
certificate format=PEM
```

#### SSL CERTIFICATE <a id="/settings/NRPE/server/certificate key"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | certificate key                                 |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NRPE/server]
# SSL CERTIFICATE
certificate key=
```

#### CLIENT IDENTITY SOURCE <a id="/settings/NRPE/server/client identity source"></a>

How to resolve the principal stamped on the request for the core permission system. 'none' (default) leaves the principal empty (subject becomes bare 'NRPEServer'). 'cn' uses the Common Name value of the verified client certificate (e.g. 'icinga-master'); this requires SSL with verify_mode containing 'peer' and 'fail-if-no-peer-cert' plus a 'ca path' pointing at the trusted issuer, otherwise the module refuses to start. CN-only (not full DN) because INI key syntax conflicts with the '=' in RFC 2253 DNs.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | client identity source                          |
| Default value: | `none`                                          |


**Sample:**

```
[/settings/NRPE/server]
# CLIENT IDENTITY SOURCE
client identity source=none
```

#### Debug peer certificate verification <a id="/settings/NRPE/server/debug verify"></a>

Set this to tru to output certificate verification errors, these are outputed to stdout (not the log).


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | debug verify                                    |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `false`                                         |


**Sample:**

```
[/settings/NRPE/server]
# Debug peer certificate verification
debug verify=false
```

#### DH KEY <a id="/settings/NRPE/server/dh"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | dh                                              |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `${nrpe-dh}/nrpe_dh_2048.pem`                   |


**Sample:**

```
[/settings/NRPE/server]
# DH KEY
dh=${nrpe-dh}/nrpe_dh_2048.pem
```

#### NRPE PAYLOAD ENCODING <a id="/settings/NRPE/server/encoding"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | encoding                                        |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NRPE/server]
# NRPE PAYLOAD ENCODING
encoding=
```

#### EXPOSE VERSION IN PING REPLY <a id="/settings/NRPE/server/expose version"></a>

Include the full NSClient++ version string in the unauthenticated _NRPE_CHECK ping reply. Defaults to true for compatibility with check_nrpe and monitoring tooling; set to false to avoid disclosing the exact build to any host permitted to open the NRPE port.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | expose version                                  |
| Default value: | `true`                                          |


**Sample:**

```
[/settings/NRPE/server]
# EXPOSE VERSION IN PING REPLY
expose version=true
```

#### EXTENDED RESPONSE <a id="/settings/NRPE/server/extended response"></a>

Send more then 1 return packet to allow response to go beyond payload size (requires modified client if legacy is true this defaults to false).


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | extended response                               |
| Default value: | `true`                                          |


**Sample:**

```
[/settings/NRPE/server]
# EXTENDED RESPONSE
extended response=true
```

#### ALLOW INSECURE CHIPHERS and ENCRYPTION <a id="/settings/NRPE/server/insecure"></a>

Only enable this if you are using legacy check_nrpe client.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | insecure                                        |
| Default value: | `false`                                         |


**Sample:**

```
[/settings/NRPE/server]
# ALLOW INSECURE CHIPHERS and ENCRYPTION
insecure=false
```

#### PAYLOAD LENGTH <a id="/settings/NRPE/server/payload length"></a>

Length of payload to/from the NRPE agent. This is a hard specific value so you have to "configure" (read recompile) your NRPE agent to use the same value for it to work.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | payload length                                  |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `1024`                                          |


**Sample:**

```
[/settings/NRPE/server]
# PAYLOAD LENGTH
payload length=1024
```

#### PERFORMANCE DATA <a id="/settings/NRPE/server/performance data"></a>

Send performance data back to nagios (set this to 0 to remove all performance data).


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | performance data                                |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `true`                                          |


**Sample:**

```
[/settings/NRPE/server]
# PERFORMANCE DATA
performance data=true
```

#### PORT NUMBER <a id="/settings/NRPE/server/port"></a>

Port to use for NRPE.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | port                                            |
| Default value: | `5666`                                          |


**Sample:**

```
[/settings/NRPE/server]
# PORT NUMBER
port=5666
```

#### LISTEN QUEUE <a id="/settings/NRPE/server/socket queue size"></a>

Number of sockets to queue before starting to refuse new incoming connections. This can be used to tweak the amount of simultaneous sockets that the server accepts.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | socket queue size                               |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `0`                                             |


**Sample:**

```
[/settings/NRPE/server]
# LISTEN QUEUE
socket queue size=0
```

#### VERIFY MODE <a id="/settings/NRPE/server/ssl options"></a>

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
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | ssl options                                     |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | _N/A_                                           |


**Sample:**

```
[/settings/NRPE/server]
# VERIFY MODE
ssl options=
```

#### THREAD POOL <a id="/settings/NRPE/server/thread pool"></a>




| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | thread pool                                     |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `10`                                            |


**Sample:**

```
[/settings/NRPE/server]
# THREAD POOL
thread pool=10
```

#### TIMEOUT <a id="/settings/NRPE/server/timeout"></a>

Timeout (in seconds) when reading packets on incoming sockets. If the data has not arrived within this time we will bail out.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | timeout                                         |
| Default value: | `30`                                            |


**Sample:**

```
[/settings/NRPE/server]
# TIMEOUT
timeout=30
```

#### TLS version to use <a id="/settings/NRPE/server/tls version"></a>

Valid options are tlsv1.3, tlsv1.2, tlsv1.1, tlsv1.0, sslv3 as well as tlsv1.3+, tlsv1.2+, tlsv1.1+, tlsv1.0+, sslv3+ (Which uses the version mentioned and above)


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | tls version                                     |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `tlsv1.2+`                                      |


**Sample:**

```
[/settings/NRPE/server]
# TLS version to use
tls version=tlsv1.2+
```

#### ENABLE SSL ENCRYPTION <a id="/settings/NRPE/server/use ssl"></a>

This option controls if SSL should be enabled.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | use ssl                                         |
| Default value: | `true`                                          |


**Sample:**

```
[/settings/NRPE/server]
# ENABLE SSL ENCRYPTION
use ssl=true
```

#### VERIFY MODE <a id="/settings/NRPE/server/verify mode"></a>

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
| Path:          | [/settings/NRPE/server](#/settings/NRPE/server) |
| Key:           | verify mode                                     |
| Advanced:      | Yes (means it is not commonly used)             |
| Default value: | `none`                                          |


**Sample:**

```
[/settings/NRPE/server]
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
