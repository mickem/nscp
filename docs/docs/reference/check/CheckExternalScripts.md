# CheckExternalScripts

Module used to execute external scripts

#### Description

`CheckExternalScripts` is used to run scripts and programs you provide your self as opposed to internal commands provided by modules and internal scripts. You can also find many third part generated scripts at various sites:

*   [Nagios Exchange](https://exchange.nagios.org/)
*   [Icinga Exchange](https://exchange.icinga.com/)

To use this module you need to enable it like so:

```
nscp settings --activate-module CheckExternalScripts
```

Which will add the following to your configuration:

```
[/modules]
CheckExternalScripts = enabled
```

There is an extensive guide on using external scripts with NSClient++ [here](../../scenarios/external-scripts.md) as well as some examples in the [samples section](#samples) of this page.


## Enable module

To enable this module and allow using the commands you need to add `CheckExternalScripts = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
CheckExternalScripts = enabled
```

## Samples

_Feel free to add more samples [on this page](https://github.com/mickem/nscp/blob/master/docs/samples/CheckExternalScripts_samples.md)_

### Adding a simple script

Adding a script we ca use the short hand format:

```
[/settings/external scripts/scripts]
my_ok1 = scripts\check_ok.bat
my_ok2 = scripts\check_ok.bat
```

Or the long format:

```
[/settings/external scripts/scripts/my_ok1]
command = scripts\check_ok.bat

[/settings/external scripts/scripts/my_ok2]
command = scripts\check_ok.bat
```

There is no difference between the two formats.
Both will add two new commands called my_ok1 and my_ok2 which in turn will execute the scripts\check_ok.bat script.
Thus for most cases the short hand is preferred (and most commonly used).
The reason for the long format is when you need to customize your command.
There are a number of options which can be set to customize the command: for instance which user should run the command.
These cannot be set using the short format.

### Using arguments

There are two ways to use arguments.

1.  Hardcoded into the command
2.  Allowing argument-pass through

The first option (hard-coding them) is obviously the more secure option as a third party cannot provide his or her own arguments.
But it adds to the maintenance burden as whenever you want to change an option you need to update the NSClient++ configuration (something which can be costly if you have many servers).

To allow argument pass-through you need to set:

```
[/settings/external scripts]
allow arguments = true
```

Please note when it comes to arguments they can (and often need to) be configured in two place.
Once for the NRPE Server and once for `CheckExternalScripts`.

### Running a command as a user

Running a command as a given user (to use elevated privileges for instance) you need to use the long format.
This is a **Windows-only** feature: on Linux a script with `user`, `domain` or `password` set is refused (UNKNOWN)
instead of silently running as the service account; use `sudo` in the command there (see below).

```
[/settings/external scripts/scripts/check_as_user]
command = scripts\check_ok.bat
user = Administrator
password = 1qflkasdhf7ejd8/kjhskjhk(/)"#
```

On Linux put the identity change in the command itself and grant it in `sudoers` (`NOPASSWD`, and `-n` so the
check can never block on a password prompt):

```
[/settings/external scripts/scripts/check_as_nobody]
command = sudo -n -u nobody /usr/lib/nagios/plugins/check_something
```

You can also specify a session and to show the output if you want to have the program visible:

```
[/settings/external scripts/scripts/annoy_users]
command = notepad.exe
session = 1
display = true
```

### Programs "running forever"

Another use case of external scripts is to have event handlers which starts programs.
This is trickier then it sounds because all commands have a timeout and once that is reach they are killed.
NSClient++ exits it also terminates all running script thus your "fix" will not be very long.

To work around this you need to start the program without the control of NSClient++ (fork). 
To do this you need to set capture output to false like so:

```
[/settings/external scripts/scripts/fix_problem]
command = notepad.exe
capture output = false
```

The draw back to this is that the script cannot return any output neither message nor status code.

<!-- @formatter:off -->
!!! danger
    A word of warning using "start" or other similar measure to try to start a program in a regular script will cause a rather nasty unexpected issue with NSClient++ due to how handles are inherited in Windows.
    Starting a background process in a script will end up blocking the port and forcing a restart of the server. 
    Thus `capture output = false` method is preferred.
<!-- @formatter:on -->


## Configuration

| Path / Section                                                 | Description              |
|----------------------------------------------------------------|--------------------------|
| [/settings/default](#default-values)                           | Default values           |
| [/settings/external scripts](#external-script-settings)        | External script settings |
| [/settings/external scripts/alias](#command-aliases)           | Command aliases          |
| [/settings/external scripts/scripts](#external-scripts)        | External scripts         |
| [/settings/external scripts/wrapped scripts](#wrapped-scripts) | Wrapped scripts          |
| [/settings/external scripts/wrappings](#script-wrappings)      | Script wrappings         |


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

### External script settings <a id="/settings/external scripts"></a>

General settings for the external scripts module (CheckExternalScripts).

| Key                                                                                    | Default Value | Description                                                 |
|----------------------------------------------------------------------------------------|---------------|-------------------------------------------------------------|
| [allow arguments](#allow-arguments-when-executing-external-scripts)                    | false         | Allow arguments when executing external scripts             |
| [allow nasty characters](#allow-certain-potentially-dangerous-characters-in-arguments) | false         | Allow certain potentially dangerous characters in arguments |
| [kill tree](#kill-process-tree)                                                        | false         | Kill process tree                                           |
| [script path](#load-all-scripts-in-a-given-folder)                                     |               | Load all scripts in a given folder                          |
| [script root](#script-root)                                                            |               | Script root                                                 |
| [timeout](#command-timeout)                                                            | 60            | Command timeout                                             |


```ini
# General settings for the external scripts module (CheckExternalScripts).
[/settings/external scripts]
allow arguments=false
allow nasty characters=false
kill tree=false
timeout=60
```

#### Allow arguments when executing external scripts <a id="/settings/external scripts/allow arguments"></a>

This option determines whether or not we will allow clients to specify arguments to commands that are executed. NOTICE this governs external script commands only. Command aliases (the alias section) always substitute their client arguments into the internal command they wrap regardless of this setting, because they dispatch to another internal check rather than spawning a process - the wrapped check's own argument handling applies. Restrict which commands an alias may reach through the query permissions, not this flag.


| Key            | Description                                               |
|----------------|-----------------------------------------------------------|
| Path:          | [/settings/external scripts](#/settings/external scripts) |
| Key:           | allow arguments                                           |
| Default value: | `false`                                                   |


**Sample:**

```
[/settings/external scripts]
# Allow arguments when executing external scripts
allow arguments=false
```

#### Allow certain potentially dangerous characters in arguments <a id="/settings/external scripts/allow nasty characters"></a>

This option determines whether or not the we will allow clients to specify nasty (as in \|\`&><'"\\[]{}) characters in arguments.


| Key            | Description                                               |
|----------------|-----------------------------------------------------------|
| Path:          | [/settings/external scripts](#/settings/external scripts) |
| Key:           | allow nasty characters                                    |
| Default value: | `false`                                                   |


**Sample:**

```
[/settings/external scripts]
# Allow certain potentially dangerous characters in arguments
allow nasty characters=false
```

#### Kill process tree <a id="/settings/external scripts/kill tree"></a>

Kill all child processes (notice this might accidentally kill other processes if PIDs are reused when killing the process). On Linux the script then runs in a session of its own, and the whole process group is signalled when it times out or the module unloads, so helpers it backgrounds die with it; a script that calls setsid() itself gets EPERM, as it already leads its session. On Windows the script then runs in a job object, so a timeout or a module unload ends it and every process it started; a process the script starts with CREATE_BREAKAWAY_FROM_JOB is refused. Before Windows 8 (Server 2012) there is no job, so a timeout then ends the children it can still find and a module unload ends the script only.


| Key            | Description                                               |
|----------------|-----------------------------------------------------------|
| Path:          | [/settings/external scripts](#/settings/external scripts) |
| Key:           | kill tree                                                 |
| Default value: | `false`                                                   |


**Sample:**

```
[/settings/external scripts]
# Kill process tree
kill tree=false
```

#### Load all scripts in a given folder <a id="/settings/external scripts/script path"></a>

Load all scripts in a given directory and use them as commands. SECURITY: every file in this directory becomes a runnable command (with %ARGS% appended when arguments are allowed), so write/create access to the directory is equivalent to command execution as the service account - restrict it with filesystem ACLs. Prefer listing individual scripts explicitly under the scripts section over pointing this at a shared or writable folder.


| Key            | Description                                               |
|----------------|-----------------------------------------------------------|
| Path:          | [/settings/external scripts](#/settings/external scripts) |
| Key:           | script path                                               |
| Default value: | _N/A_                                                     |


**Sample:**

```
[/settings/external scripts]
# Load all scripts in a given folder
script path=
```

#### Script root <a id="/settings/external scripts/script root"></a>

The folder this module's scripts live in: ${scripts} by default (empty, or \`default\`). \`fleet\` is ${fleet-folder}/scripts, where the fleet sync stages a bundle's \`scripts/\` entries - a bundle that ships scripts sets this to \`fleet\` and refers to them as \`scripts\\<name>\`. \`shared\` is ${shared-path}/scripts; any other value is a folder (${...} tokens expanded). Python and Lua scripts live in its \`python\` and \`lua\` sub-folders. An external script is started in the folder *above* it, with a relative command such as \`scripts\\check.bat\` resolved against that folder - the rule the default layout has always followed, so a scripts folder moved elsewhere runs unchanged, scripts that call each other by relative path included. Set it under [/settings/default] to apply to every script module at once. SECURITY: whoever can write to this folder can change what the service runs. It is also what ext-scr show/delete are confined to and where ext-scr add --import copies to; ext-scr add --script <path> is not bounded by it (an administrator-only action, equivalent to editing the configuration directly).


| Key            | Description                                               |
|----------------|-----------------------------------------------------------|
| Path:          | [/settings/external scripts](#/settings/external scripts) |
| Key:           | script root                                               |
| Default value: | _N/A_                                                     |


**Sample:**

```
[/settings/external scripts]
# Script root
script root=
```

#### Command timeout <a id="/settings/external scripts/timeout"></a>

The maximum time in seconds that a command can execute. (if more then this execution will be aborted). NOTICE this only affects external commands not internal ones.


| Key            | Description                                               |
|----------------|-----------------------------------------------------------|
| Path:          | [/settings/external scripts](#/settings/external scripts) |
| Key:           | timeout                                                   |
| Default value: | `60`                                                      |


**Sample:**

```
[/settings/external scripts]
# Command timeout
timeout=60
```

### Command aliases <a id="/settings/external scripts/alias"></a>

A list of aliases for already defined commands (with arguments).
An alias is an internal command that has been predefined to provide a single command without arguments. Be careful so you don't create loops (ie check_loop=check_a, check_a=check_loop)


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.


**Keys:**


| Key         | Default Value | Description |
|-------------|---------------|-------------|
| alias       |               | ALIAS       |
| command     |               | COMMAND     |
| is template | false         | IS TEMPLATE |
| parent      | default       | PARENT      |


**Sample:**

```ini
# An example of a Command aliases section
[/settings/external scripts/alias/sample]
#alias=...
#command=...
is template=false
parent=default

```



**Known instances:**

*  alias_cpu
*  alias_cpu_ex
*  alias_disk
*  alias_disk_loose
*  alias_event_log
*  alias_file_age
*  alias_file_size
*  alias_mem
*  alias_process
*  alias_process_count
*  alias_process_hung
*  alias_process_stopped
*  alias_sched_all
*  alias_sched_long
*  alias_sched_task
*  alias_service
*  alias_service_ex
*  alias_top_memory_users
*  alias_top_memory_users_ex
*  alias_up
*  alias_volumes
*  alias_volumes_loose







### External scripts <a id="/settings/external scripts/scripts"></a>

A list of scripts available to run from the CheckExternalScripts module. Syntax is: `command=script arguments`.
The value is a command line handed to the operating system, not a path the agent resolves, so it is NOT searched for and `${...}` path tokens are NOT expanded here: `${scripts}/check_foo.sh` reaches the shell literally and fails. A name with no directory separator (`check_foo.sh`) is looked up on PATH rather than in the script folder. A relative name that does contain one (`scripts/check_foo.sh`) is resolved against the service's working directory, which is the installation directory on Windows and whatever the unit or init script set on Linux - so prefer an absolute path unless you are keeping the conventional `scripts\check_foo.bat` form.


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.


**Keys:**


| Key             | Default Value | Description      |
|-----------------|---------------|------------------|
| alias           |               | ALIAS            |
| capture output  |               | CAPTURE OUTPUT   |
| command         |               | COMMAND          |
| display         |               | DISPLAY          |
| domain          |               | DOMAIN           |
| encoding        |               | ENCODING         |
| ignore perfdata |               | IGNORE PERF DATA |
| is template     | false         | IS TEMPLATE      |
| parent          | default       | PARENT           |
| password        |               | PASSWORD         |
| session         |               | SESSION          |
| user            |               | USER             |


**Sample:**

```ini
# An example of a External scripts section
[/settings/external scripts/scripts/sample]
#alias=...
#capture output=...
#command=...
#display=...
#domain=...
#encoding=...
#ignore perfdata=...
is template=false
parent=default
#password=...
#session=...
#user=...

```






### Wrapped scripts <a id="/settings/external scripts/wrapped scripts"></a>

A list of wrapped scripts (ie. script using a template mechanism).
The template used will be defined by the extension of the script. Thus a foo.ps1 will use the ps1 wrapping from the wrappings section.


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.






### Script wrappings <a id="/settings/external scripts/wrappings"></a>

A list of templates for defining script commands.
Enter any command line here and they will be expanded by scripts placed under the wrapped scripts section. %SCRIPT% will be replaced by the actual script an %ARGS% will be replaced by any given arguments.


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.



**Known instances:**

*  bat
*  ps1
*  vbs






