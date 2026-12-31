# CheckMKClient

check_mk client can be used both from command line and from queries to check remote systems via check_mk

## Enable module

To enable this module and allow using the commands you need to add `CheckMKClient = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
CheckMKClient = enabled
```

## Queries

A quick reference for all available queries (check commands) in the CheckMKClient module.

**List of commands:**

A list of all available queries (check commands)

| Command                           | Description                              |
|-----------------------------------|------------------------------------------|
| [check_mk_query](#check_mk_query) | Request remote information via check_mk. |

### check_mk_query

Request remote information via check_mk.

#### About `check_mk_query`

`check_mk_query` connects to a remote **check_mk agent**, retrieves its output
and hands it to a Lua script that turns it into a check result. It is the active
half of the check_mk support: the agent on the far end is a check_mk agent, not
NSClient++.

##### The Lua script does the work

Unlike the other client modules, `check_mk_query` does not itself interpret what
it fetched. The check_mk agent returns a sectioned plain-text dump — `<<<mem>>>`,
`<<<df>>>`, `<<<ps>>>` and so on — and a Lua script registered under the
module's `scripts` section is called back with the parsed packet to decide what
the status and message should be. `default_check_mk.lua` is loaded when no
script is configured.

That means the useful configuration for this command is mostly *not* on the
command line: what the check reports is whatever your script returns. Point
`scripts` at your own file when you want anything other than the default
behaviour.

##### Connection

The usual client options apply — `host=` (with `port=`, defaulting to the
module's configured value), or `target=` to use a target defined in the module's
settings, plus `timeout=`, `retries=` and the TLS options (`certificate=`,
`ca=`, `verify=`, `allowed-ciphers=`).

Note that a stock check_mk agent listens on **TCP 6556 in plain text**, with
access control done by source-IP allowlist rather than by authentication, so set
`port=6556` explicitly unless you have configured otherwise, and treat the
transport as unauthenticated unless you have put TLS in front of it.

See also the CheckMKServer module for the passive direction — serving check_mk
agent output *from* this host to a check_mk server.

**Jump to section:**

* [Sample Commands](#check_mk_query_samples)
* [Data sources and privileges](#check_mk_query_sources)
* [Command-line Arguments](#check_mk_query_options)


<a id="check_mk_query_samples"></a>
#### Sample Commands

**Query a remote check_mk agent:**

A stock check_mk agent listens on TCP 6556, so the port normally has to be given
explicitly — the module's own default is 5667.

```
check_mk_query host=192.168.56.20 port=6556
OK: check_mk agent responded
```

**Use a configured target:**

```ini
[/settings/check_mk/client/targets/linux01]
address = 192.168.56.20:6556
timeout = 30
```

```
check_mk_query target=linux01
OK: check_mk agent responded
```

**What the check actually reports is decided by the Lua script:**

The agent returns a sectioned plain-text dump (`<<<mem>>>`, `<<<df>>>`,
`<<<ps>>>`, ...), and a Lua script registered on the module is called back with
the parsed packet to produce the status and message. With no script configured,
`default_check_mk.lua` is loaded.

```ini
[/settings/check_mk/client/scripts]
mine = check_mk_custom.lua
```

```
check_mk_query target=linux01
CRITICAL: /var 94% used
```

Change the script, not the command line, when you want different behaviour.

**Nothing listening:**

```
check_mk_query host=127.0.0.1 port=15670
UNKNOWN: Error: Failed to connect to: 127.0.0.1:15670 :Connection refused
```

**A note on the transport:**

A stock check_mk agent speaks plain text on 6556 with access control by
source-IP allowlist rather than authentication. Treat it as unauthenticated
unless you have put TLS in front of it, and configure `ca` / `verify` /
`certificate` accordingly where you have.

See also the CheckMKServer module for the passive direction — serving check_mk
agent output *from* this host.



<a id="check_mk_query_sources"></a>
#### Data sources and privileges

| Source                                                                                                          | Provides                                                                                                                              | Privilege | Requires                                                                                                                                                                                                                                                                                                                                 | Notes  |
|-----------------------------------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------------------------------------------------|-----------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------|
| Remote Checkmk agent: TCP connect, read the sectioned agent output until the agent closes (optionally over TLS) | the parsed agent sections, handed to the Lua callback registered for `check_mk` (`default_check_mk.lua` when no script is configured) | none      | A Checkmk agent reachable on `host`/`port` (the connection falls back to 6556 when the address has no port; configured targets default to 5667)<br>Lua (the module is only built when Lua is found)<br>With `ssl`: OpenSSL support and, by default, a CA (`ca`) that verifies the agent's certificate (`verify mode` defaults to `peer`) | note 1 |

1. The result is not taken from the Lua callback: after a successful exchange the response is OK `Data presumably sent successfully`. *Without it:* A connection or TLS failure is UNKNOWN `Socket error: ...`.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_mk_query_options"></a>
#### Command-line Arguments

<a id="check_mk_query_host"></a>
<a id="check_mk_query_port"></a>
<a id="check_mk_query_address"></a>
<a id="check_mk_query_timeout"></a>
<a id="check_mk_query_target"></a>
<a id="check_mk_query_retry"></a>
<a id="check_mk_query_retries"></a>
<a id="check_mk_query_source-host"></a>
<a id="check_mk_query_sender-host"></a>
<a id="check_mk_query_command"></a>
<a id="check_mk_query_argument"></a>
<a id="check_mk_query_separator"></a>
<a id="check_mk_query_batch"></a>
<a id="check_mk_query_certificate"></a>
<a id="check_mk_query_dh"></a>
<a id="check_mk_query_certificate-key"></a>
<a id="check_mk_query_certificate-format"></a>
<a id="check_mk_query_ca"></a>
<a id="check_mk_query_verify"></a>
<a id="check_mk_query_allowed-ciphers"></a>

        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
| Option                     | Default Value | Description                                                                                                                                                                                                                                                                                                                                                                              |
|----------------------------|---------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| host                       |               | The host of the host running the server                                                                                                                                                                                                                                                                                                                                                  |
| port                       |               | The port of the host running the server                                                                                                                                                                                                                                                                                                                                                  |
| address                    |               | The address (host:port) of the host running the server                                                                                                                                                                                                                                                                                                                                   |
| timeout                    |               | Number of seconds before connection times out (default=10)                                                                                                                                                                                                                                                                                                                               |
| target                     |               | Target to use (lookup connection info from config)                                                                                                                                                                                                                                                                                                                                       |
| retry                      |               | Number of times ti retry a failed connection attempt (default=2)                                                                                                                                                                                                                                                                                                                         |
| retries                    |               | legacy version of retry                                                                                                                                                                                                                                                                                                                                                                  |
| source-host                |               | Source/sender host name (default is auto which means use the name of the actual host)                                                                                                                                                                                                                                                                                                    |
| sender-host                |               | Source/sender host name (default is auto which means use the name of the actual host)                                                                                                                                                                                                                                                                                                    |
| command                    |               | The name of the command that the remote daemon should run                                                                                                                                                                                                                                                                                                                                |
| argument                   |               | Set command line arguments                                                                                                                                                                                                                                                                                                                                                               |
| separator                  |               | Separator to use for the batch command (default is |)                                                                                                                                                                                                                                                                                                                                    |
| batch                      |               | Add multiple records using the separator format is: command|argument|argument                                                                                                                                                                                                                                                                                                            |
| certificate                |               | The client certificate to use                                                                                                                                                                                                                                                                                                                                                            |
| dh                         |               | The DH key to use                                                                                                                                                                                                                                                                                                                                                                        |
| certificate-key            |               | The private key belonging to the client certificate (when it is not in the certificate file itself)                                                                                                                                                                                                                                                                                      |
| certificate-format         |               | Client certificate format                                                                                                                                                                                                                                                                                                                                                                |
| ca                         |               | The certificate authority the server certificate is verified against                                                                                                                                                                                                                                                                                                                     |
| verify                     |               | How to verify the server certificate. Comma separated list of options: none, peer (or certificate), peer-cert, fail-if-no-cert (or fail-if-no-peer-cert, client-certificate). For a self signed certificate use peer-cert and point --ca at that certificate; none leaves the connection encrypted but the server unauthenticated, so an on-path attacker can impersonate it undetected. |
| allowed-ciphers            |               | The OpenSSL cipher list the connection is restricted to                                                                                                                                                                                                                                                                                                                                  |
| [ssl](#check_mk_query_ssl) | true          | Initial an ssl handshake with the server.                                                                                                                                                                                                                                                                                                                                                |



<h5 id="check_mk_query_ssl">ssl:</h5>

Initial an ssl handshake with the server.

*Default Value:* `true`


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


## Configuration

| Path / Section                                                  | Description               |
|-----------------------------------------------------------------|---------------------------|
| [/settings/check_mk/client](#check-mk-client-section)           | CHECK MK CLIENT SECTION   |
| [/settings/check_mk/client/handlers](#client-handler-section)   | CLIENT HANDLER SECTION    |
| [/settings/check_mk/client/scripts](#lua-scripts)               | LUA SCRIPTS               |
| [/settings/check_mk/client/targets](#remote-target-definitions) | REMOTE TARGET DEFINITIONS |
| [/settings/default](#default-values)                            | Default values            |


### CHECK MK CLIENT SECTION <a id="/settings/check_mk/client"></a>

Section for check_mk active/passive check module.

| Key                         | Default Value | Description |
|-----------------------------|---------------|-------------|
| [channel](#channel)         | CheckMK       | CHANNEL     |
| [script root](#script-root) |               | Script root |


```ini
# Section for check_mk active/passive check module.
[/settings/check_mk/client]
channel=CheckMK
```

#### CHANNEL <a id="/settings/check_mk/client/channel"></a>

The channel to listen to.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/client](#/settings/check_mk/client) |
| Key:           | channel                                                 |
| Default value: | `CheckMK`                                               |


**Sample:**

```
[/settings/check_mk/client]
# CHANNEL
channel=CheckMK
```

#### Script root <a id="/settings/check_mk/client/script root"></a>

The folder this module's scripts live in: ${scripts} by default (empty, or \`default\`). \`fleet\` is ${fleet-folder}/scripts, where the fleet sync stages a bundle's \`scripts/\` entries - a bundle that ships scripts sets this to \`fleet\` and refers to them as \`scripts\\<name>\`. \`shared\` is ${shared-path}/scripts; any other value is a folder (${...} tokens expanded). Python and Lua scripts live in its \`python\` and \`lua\` sub-folders. An external script is started in the folder *above* it, with a relative command such as \`scripts\\check.bat\` resolved against that folder - the rule the default layout has always followed, so a scripts folder moved elsewhere runs unchanged, scripts that call each other by relative path included. Set it under [/settings/default] to apply to every script module at once. SECURITY: whoever can write to this folder can change what the service runs.


| Key            | Description                                             |
|----------------|---------------------------------------------------------|
| Path:          | [/settings/check_mk/client](#/settings/check_mk/client) |
| Key:           | script root                                             |
| Default value: | _N/A_                                                   |


**Sample:**

```
[/settings/check_mk/client]
# Script root
script root=
```

### CLIENT HANDLER SECTION <a id="/settings/check_mk/client/handlers"></a>




This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.






### LUA SCRIPTS <a id="/settings/check_mk/client/scripts"></a>

Lua scripts to load, as `<alias> = <file>` (resolved under the script root, e.g. `scripts/lua/`). A script registers a client callback with `check_mk.client(<function>)` to process the agent output fetched from a remote check_mk agent.


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.






### REMOTE TARGET DEFINITIONS <a id="/settings/check_mk/client/targets"></a>




This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.


**Keys:**


| Key                 | Default Value | Description           |
|---------------------|---------------|-----------------------|
| address             |               | TARGET ADDRESS        |
| allow host override | false         | ALLOW HOST OVERRIDE   |
| allowed ciphers     |               | ALLOWED CIPHERS       |
| ca                  | ${ca-path}    | CA                    |
| certificate         |               | SSL CERTIFICATE       |
| certificate format  |               | CERTIFICATE FORMAT    |
| certificate key     |               | SSL CERTIFICATE       |
| dh                  |               | DH KEY                |
| host                |               | TARGET HOST           |
| port                |               | TARGET PORT           |
| retries             | 3             | RETRIES               |
| timeout             | 30            | TIMEOUT               |
| use ssl             |               | ENABLE SSL ENCRYPTION |
| verify mode         | peer          | VERIFY MODE           |


**Sample:**

```ini
# An example of a REMOTE TARGET DEFINITIONS section
[/settings/check_mk/client/targets/sample]
#address=...
allow host override=false
#allowed ciphers=...
ca=${ca-path}
#certificate=...
#certificate format=...
#certificate key=...
#dh=...
#host=...
#port=...
retries=3
timeout=30
#use ssl=...
verify mode=peer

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
