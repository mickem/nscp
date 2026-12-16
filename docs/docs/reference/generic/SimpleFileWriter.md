# SimpleFileWriter

Write status updates to a text file (A bit like the NSCA server does)

## Enable module

To enable this module and allow using the commands you need to add `SimpleFileWriter = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
SimpleFileWriter = enabled
```


## Configuration

| Path / Section                         | Description |
|----------------------------------------|-------------|
| [/settings/writers/file](#file-writer) | FILE WRITER |


### FILE WRITER <a id="/settings/writers/file"></a>

Section for simple file writer module (SimpleFileWriter.dll).

| Key                                       | Default Value                            | Description            |
|-------------------------------------------|------------------------------------------|------------------------|
| [channel](#channel)                       | FILE                                     | CHANNEL                |
| [file](#file-to-write-to)                 | output.txt                               | FILE TO WRITE TO       |
| [host-syntax](#host-message-syntax)       |                                          | HOST MESSAGE SYNTAX    |
| [hostname](#hostname)                     | auto                                     | HOSTNAME               |
| [service-syntax](#service-message-syntax) |                                          | SERVICE MESSAGE SYNTAX |
| [syntax](#message-syntax)                 | ${alias-or-command} ${result} ${message} | MESSAGE SYNTAX         |
| [time-syntax](#time-syntax)               | %Y-%m-%d %H:%M:%S                        | TIME SYNTAX            |


```ini
# Section for simple file writer module (SimpleFileWriter.dll).
[/settings/writers/file]
channel=FILE
file=output.txt
hostname=auto
syntax=${alias-or-command} ${result} ${message}
time-syntax=%Y-%m-%d %H:%M:%S
```

#### CHANNEL <a id="/settings/writers/file/channel"></a>

The channel to listen to.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/writers/file](#/settings/writers/file) |
| Key:           | channel                                           |
| Default value: | `FILE`                                            |


**Sample:**

```
[/settings/writers/file]
# CHANNEL
channel=FILE
```

#### FILE TO WRITE TO <a id="/settings/writers/file/file"></a>

The filename to write output to. A bare file name is taken relative to the log folder; an absolute path is used as given.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/writers/file](#/settings/writers/file) |
| Key:           | file                                              |
| Default value: | `output.txt`                                      |


**Sample:**

```
[/settings/writers/file]
# FILE TO WRITE TO
file=output.txt
```

#### HOST MESSAGE SYNTAX <a id="/settings/writers/file/host-syntax"></a>

The syntax of the message to write to the line.
Can be any arbitrary string as well as include any of the following special keywords:${command} = The command name, ${host} the host, ${channel} the receiving channel, ${alias} the alias for the command, ${alias-or-command} = alias if set otherwise command, ${message} = the message data (no escape), ${result} or ${result_number} = The result status (number), ${epoch} = seconds since unix epoch, ${time} = time using time-format.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/writers/file](#/settings/writers/file) |
| Key:           | host-syntax                                       |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/writers/file]
# HOST MESSAGE SYNTAX
host-syntax=
```

#### HOSTNAME <a id="/settings/writers/file/hostname"></a>

The host name of the monitored computer: the ${host} of a result that does not name a host of its own (a schedule without source, a script's simple_submit).
Set this to auto (default) to use the windows name of the computer.

auto	Hostname
${host}	Hostname
${host_lc}	Hostname in lowercase
${host_uc}	Hostname in uppercase
${domain}	Domainname
${domain_lc}	Domainname in lowercase
${domain_uc}	Domainname in uppercase
${address_ipv4}	IPv4 address of the computer
${address_ipv6}	IPv6 address of the computer (lowercase, compressed)
${address_ipv6_lc}	IPv6 address in lowercase (compressed)
${address_ipv6_uc}	IPv6 address in uppercase (compressed)
${address_ipv6_lc_comp}	IPv6 address in lowercase, compressed (2001:db8::7)
${address_ipv6_lc_uncomp}	IPv6 address in lowercase, uncompressed (2001:0db8:0000:0000:0000:0000:0000:0007)
${address_ipv6_uc_comp}	IPv6 address in uppercase, compressed
${address_ipv6_uc_uncomp}	IPv6 address in uppercase, uncompressed



| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/writers/file](#/settings/writers/file) |
| Key:           | hostname                                          |
| Default value: | `auto`                                            |


**Sample:**

```
[/settings/writers/file]
# HOSTNAME
hostname=auto
```

#### SERVICE MESSAGE SYNTAX <a id="/settings/writers/file/service-syntax"></a>

The syntax of the message to write to the line.
Can be any arbitrary string as well as include any of the following special keywords:${command} = The command name, ${host} the host, ${channel} the receiving channel, ${alias} the alias for the command, ${alias-or-command} = alias if set otherwise command, ${message} = the message data (no escape), ${result} or ${result_number} = The result status (number), ${epoch} = seconds since unix epoch, ${time} = time using time-format.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/writers/file](#/settings/writers/file) |
| Key:           | service-syntax                                    |
| Default value: | _N/A_                                             |


**Sample:**

```
[/settings/writers/file]
# SERVICE MESSAGE SYNTAX
service-syntax=
```

#### MESSAGE SYNTAX <a id="/settings/writers/file/syntax"></a>

The syntax of the message to write to the line.
Can be any arbitrary string as well as include any of the following special keywords:${command} = The command name, ${host} the host, ${channel} the receiving channel, ${alias} the alias for the command, ${alias-or-command} = alias if set otherwise command, ${message} = the message data (no escape), ${result} or ${result_number} = The result status (number), ${epoch} = seconds since unix epoch, ${time} = time using time-format.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/writers/file](#/settings/writers/file) |
| Key:           | syntax                                            |
| Default value: | `${alias-or-command} ${result} ${message}`        |


**Sample:**

```
[/settings/writers/file]
# MESSAGE SYNTAX
syntax=${alias-or-command} ${result} ${message}
```

#### TIME SYNTAX <a id="/settings/writers/file/time-syntax"></a>

The date format using strftime format flags. This is the time of writing the message as messages currently does not have a source time.


| Key            | Description                                       |
|----------------|---------------------------------------------------|
| Path:          | [/settings/writers/file](#/settings/writers/file) |
| Key:           | time-syntax                                       |
| Default value: | `%Y-%m-%d %H:%M:%S`                               |


**Sample:**

```
[/settings/writers/file]
# TIME SYNTAX
time-syntax=%Y-%m-%d %H:%M:%S
```
