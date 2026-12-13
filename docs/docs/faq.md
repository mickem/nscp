# FAQ:  Frequently Asked Questions

## 1. Problems

### 1.1 I am having problems where do I start?

NSCP has a built-in "test and debug" mode that you can activate with the following command `nscp test`

What this does is two things.

1.  it starts the daemon as "usual" with the same configuration and such.
2.  it enables debug logging and logs to the console.
    This makes it quite easy to see what is going on and why things go wrong.


### 1.2 MSI or ZIP installation?

In general never use the ZIP installation unless you have a strong reason for doing so.
The MSI is the preferred way to install NSClient++ and will work much better then trying to manually install it.

### 1.3 Failed to open performance counters

- The first thing to check is the version. If you are using an old version (pre 0.4.2) upgrade!
  In 0.4.2 PDH was greatly improved and all core checks stopped using PDH which means that for "normal" checks you no longer need PDH.
- Second thing to check is whether the servers' performance counters working?
  Sometimes the performance counters end up broken and need to be rebuilt there is a command to validate performance counters: `nscp sys --validate`

For details: Microsoft KB: [http://support.microsoft.com/kb/300956](http://support.microsoft.com/kb/300956) essentially you need to use the `lodctr /R` command.

For a complete walkthrough of finding, validating, averaging, and alerting on performance
counters — including the localisation, capping, and rate-counter gotchas — see
[Performance Counter (PDH) Monitoring](scenarios/counters.md).

### 1.4 Bind failed

Usually this is due to running more then once instance of NSClient++ or possibly running another program that uses the same port.

-   Make sure you don't have any other instance NSClient++ started.
-   Check if the port is in use (`netstat -a` look for LISTENING)

### 1.5 EventlogBuffer is too small

<!-- @formatter:off -->
!!! note
    This has been changed in 0.4.3 and is no longer required
<!-- @formatter:on -->

This is because you have one or more entries in your event-log which are larger then the "default buffer size of 64k". The best way to fix this is to increase the buffer used.

```
[/settings/eventlog]
buffer_size=128000
```

### 1.6 System Tray does not work

<!-- @formatter:off -->
!!! note
    System tray was removed in 0.4.0.
<!-- @formatter:on -->

### 1.7 I get <insert random error from Nagios here>

This information is usually useless to me since the error in Nagios is not related to the problem.
This is due to most protocols supported by Nagios does not support reporting errors only status.
To see the error do the following:

```
net stop nscp
nscp test --log trace
... wait for errors to be reported ...
exit
net start nscp
```

Please check and include this information before you submit questions and/or bug reports.

### 1.8 High CPU load and `check_eventlog`

Some people experience high CPU load when checking the event log this can usually be resolved using the new command line option scan-range setting it to the time region you want to check

`check_eventlog ... scan-range=12h ...`

### 1.9 Return code of 139 is out of bounds

This means something is wrong. To find out what is wrong you need to check the NSClient++ log file.
The message means that an plugin returned an invalid exit code and there can be many reasons for this but most likely something is miss configured in NSClient++ or a script your using is not working.
So the only way to diagnose this is to check the NSClient++ log.

One simple way to show the log is to run in test mode like so:

```
net stop nscp
nscp test
... wait for errors to be reported ...
exit
net start nscp
```

### 1.10 Enable debug log

By default the log level is info which means to see debug messages you need to enable debug log:

```
[/settings/log]
file name = nsclient.log
level = debug
```

### 1.11 CPU Values are incorrect or 0

The API used to get CPU values are deprecated and Microsoft seems to think Performance Data Helpers is the way to go.
We are currently transitioning towards that solution (in version 0.7.0 we added support for this).
To enable CPU load via PDH you need to enable the following:

```ini
[/settings/system/windows]
use pdh for cpu=true
```

If this works out we will eventually make this default.

### 1.12 My antivirus reports NSClient++ as a virus

A few antivirus engines have reported an NSClient++ binary as malware. The
verdicts seen so far are generic machine-learning ones, not named signatures:
`Win64:Evo-gen [Trj]` (Avast, AVG), `TR/W64.Evo` (Avira, WithSecure),
`Mal/Generic-S` (Sophos) and `Artemis!<hash>` (Trellix). These score what a
file looks like rather than matching known malware. A small DLL that mostly
speaks TLS over raw sockets, like the NSCA-NG client, matches that shape, and
every release rebuilds it with a new hash, so it never builds up reputation.
In the reports we have seen, the other engines on VirusTotal, Microsoft
Defender among them, reported the same file as clean.

That pattern is typical of a false positive, but it is not proof of one. Treat
a detection as unconfirmed until the vendor has analysed the file.

Because of these reports the Windows installer no longer ships
`NSCANgClient.dll`, the module the verdicts were aimed at. It is still in the
Windows zip; see [NSCANgClient](reference/client/NSCANgClient.md) for how to
add it by hand.

#### Check that the file is the one this project published

1. **The signature.** Every executable and DLL of a release is
   Authenticode-signed. `Get-AuthenticodeSignature <file>` in PowerShell must
   report `Valid`, and *Properties > Digital Signatures* shows the signer.
2. **The attestation.** Every release asset carries a signed statement of
   the commit and the workflow run that built it:
   `gh attestation verify <file> --repo mickem/nscp`. See
   [Verifying the download](setup/installing.md#verifying-the-download).
3. **The checksums.** The zip holds `SHA256SUMS` over every file in it. See
   [Checking the files you installed](setup/installing.md#checking-the-files-you-installed).

If any of these fails, the file is not what this project released. Do not run
it, and report it privately through a
[GitHub security advisory](https://github.com/mickem/nscp/security/advisories/new).

#### What a passing check does and does not tell you

Passing all three shows that the file was built by this project's release
workflow from a named commit and has not been changed since. That rules out a
tampered download, mirror or installed copy.

It does not show that the file is safe. A compromise before the signature
would produce a file that passes every check: malicious code merged into the
repository, a compromised third-party dependency, or a compromised build
runner. The signature vouches for where the file came from, not for what is
in it. See
[What this proves, and what it does not](setup/installing.md#what-this-proves-and-what-it-does-not).

#### What to do with a detection

* **Send the file to the vendor for analysis.** Their analysts look at what
  the file does, which is the independent check a signature cannot give you.
  They either clear the verdict for everyone or confirm it. VirusTotal lists
  [each vendor's submission contact](https://docs.virustotal.com/docs/false-positive-contacts).
* **Tell us.** A [GitHub issue](https://github.com/mickem/nscp/issues) with
  the VirusTotal link helps us follow up with the vendors. Report privately
  through a
  [security advisory](https://github.com/mickem/nscp/security/advisories/new)
  instead if anything suggests the detection is real: a named malware family
  rather than a generic verdict, a detection based on behaviour, many engines
  agreeing, or a vendor confirming it.
* **Decide what to run meanwhile.** Whether to use the file before the vendor
  answers is your call, based on your own risk assessment. If you do, exclude
  that single file in your antivirus, not the whole NSClient++ folder, and
  remove the exclusion once the vendor has cleared it.

## 2. Escaping and Strings

### 2.1 How do I properly escape spaces in strings

When you need to put spaces in a string you need to make sure you escape them properly in the Nagios config.
As usual you can do it anyway you like but I prefer: `check_nrpe ... 'this is a string'`

### 2.2 How do I properly escape $ in strings

Dollar signs are "strange" in Nagios and has to be escaped using double $$s. Thus in Nagios config you need to put `$$`.

### 2.3 How do I properly escape \ in strings

Backslashes and some other control characters are handled by the shell in Nagios and thus escaped as such.

| Location   | Escape character |
| ---------- | ---------------- |
| Nagios     | ...\\...         |
| NSClient++ | ...\\...         |

### 2.4 Arguments via NRPE

For details see [External Scripts](scenarios/external-scripts.md#using-arguments)

### 2.5 Nasty metacharacters

If you get illegal metachars or similar errors you are sending characters which are considered harmful through NRPE.
This is a security measure inherited from the regular NRPE client.

The following characters are considered harmful: \|\`&><'\"\\[]{}
To work around this you have two options.

1.  You can enable it
2.  You can switch most commands to not use nasty characters

To enable this in the NRPE server you can add the following:

```
[/settings/NRPE/server]
allow nasty characters=true

[/settings/external scripts]
allow nasty characters=true
```

To not use nasty characters you can replace man y of them in built-in commands:

| Expression | Replacement |
| ---------- | ----------- |
| >          | gt          |
| <          | lt          |
| '          | str(...)    |
| ${..}      | %(..)       |


## 3. Versions

### 3.1 What's the difference between `CheckFoo` and `check_foo`?

In older versions of NSClient++ (pre 0.4.2) there were only `CheckFoo`-style commands such as `CheckCPU`, `CheckMem`, `CheckProcess`, etc.
In 0.4.2, a new set of commands was introduced with a more consistent naming style: `check_cpu`, `check_memory`, `check_process`, etc.

The old `CheckFoo` commands have been removed. **Use the `check_foo` style commands** in all new configurations.

If you are migrating from a very old (0.3.x) setup, refer to the legacy upgrade notes shipped with that release - the dedicated migration guide is no longer maintained.

## 4. Network

### 4.1 Rejected connection from: your IP address here

Every network server (NRPE, NSCA, check_nt, check_mk and the web server) only accepts connections from the
addresses in its `allowed hosts` setting. The socket servers drop anything else before a single byte is read;
the web server answers it with `403 Forbidden`. Either way the agent logs one line saying who was turned away,
what the list holds and where to change it:

```
Rejected connection from: 192.168.5.7, not in allowed hosts (127.0.0.1); set `allowed hosts` in /settings/NRPE/server, or in /settings/default if that section does not set it
```

The default is `127.0.0.1`, so a fresh install rejects your monitoring server until you add it. Add the
address the agent actually sees (behind NAT or a proxy that is not the server's own address):

```ini
[/settings/default]
allowed hosts = 127.0.0.1, 192.168.5.7, 10.0.0.0/24
```

`allowed hosts` in `[/settings/default]` applies to every server that does not set its own; a value in the
server's section (`[/settings/NRPE/server]`, `[/settings/WEB/server]`, ...) replaces it for that server
only. If the log names the server section and you edited `[/settings/default]`, the section's own value is
the one in force. Entries can be addresses, host names, networks (`10.0.0.0/24`, `2001:db8::/32`) or a
trailing wildcard (`10.0.0.*`). Restart the agent after changing it.

Two variants of the same line point at the list itself rather than at your address:

| The log says                                                     | Meaning                                                                                                                           |
|------------------------------------------------------------------|-----------------------------------------------------------------------------------------------------------------------------------|
| `allowed hosts is empty, which rejects every connection`         | The setting is present but blank. An empty list rejects everything; write `allowed hosts = 0.0.0.0/0,::/0` if you really mean any address. |
| `no entry in allowed hosts could be used (...)`                   | Every entry failed to parse or resolve. Which one and why was logged as an error when the module loaded, so look in the log from the agent's start. With `cache allowed hosts = false` the list is re-read on every connection, and the errors ride the rejection line instead, after `problems with the list:`. |

On the monitoring server a rejected NRPE check shows up as a reset connection, a failed SSL handshake or
*"No output returned from plugin"*. Those have another common cause that the agent does not log as a
rejection: a `check_nrpe` whose TLS settings do not match the agent's. If no `Rejected connection` line appears
when the check runs, follow [Troubleshooting in the NRPE guide](scenarios/nrpe.md#troubleshooting) instead.

### 4.2 Timeout issues

Configuring timeouts can some times be a problem and cause strange errors.
It is important to understand that timeouts are cascading this means if you have all timeouts set to 60 seconds they will all miss fire.

The Nagios server timeout will fire after exactly 60 seconds but the script timeouts will be started maybe 1 second after the Nagios service check timeout this means once we reach 60 seconds the Nagios service timeout will fire first and 1 second after the script will timeout. This you always have to set each timeout slightly less to accommodate this drift.

The script itself is the innermost step, so it has to finish inside the first timeout. If your command takes up to 50 seconds you need to set the timeouts like this:

#### 1. Script timeout: 60s

```
[/settings/external scripts/wrappings]
vbs = cscript.exe //T:60 //NoLogo scripts\\lib\\wrapper.vbs %SCRIPT% %ARGS%
```

#### 2. External script timeout: 65 seconds

```
[/settings/external scripts]
timeout = 65
```

#### 3. NRPE/server timeout: 70s

```
[/settings/NRPE/server]
timeout = 70
```

#### 4. check_nrpe timeout: 75s

```
check_nrpe -t 75
```

#### 5. Nagios service check timeout: 80s

```
service_check_timeout=80
```
## 5. General

### 5.1 Rotate log files

This configures the log file. A Linux service started by the packaged systemd
unit logs to the journal instead, which journald rotates; see
[Logging](concepts/file-layout.md#logging).

```
[/settings/log]
date setting = %Y.%m.%d %H:%M:%S
file name = nsclient.log
level = info

[/settings/log/file]
max size = 2048000
```

### 5.2 What's the difference between `CheckFoo` and `check_foo`?

See [section 3.1 above](#31-whats-the-difference-between-checkfoo-and-check_foo).

### 5.3 I use check_nt and...

Check_nt is NOT a good protocol and is considered abandon-ware as noone updates the check_nt command any longer. NSClient++ supports it only for legacy reasons.
There is generally no reason to use `check_nt` as `check_nrpe` and `check_nscp` can achieve the same thing.

### 5.4 MEMUSE reports the wrong value

No it does not :)
MEMUSE reports physical+page (normally called committed bytes). This is the amount of memory the system has promised to various applications.
Thus it will be "more" than your RAM if you want to check physical memory please use `check_nrpe` and `check_memory` instead.

## 6. Event-log

### 6.1 Can I check "modern" event-logs from Windows 2008 and above?

Yes, but it requires NSClient++ 0.4.2 and later.

### 6.2 I use severity but still don't get errors (or get non error messages).

This is a "feature" of the Windows Event-log API. They have something called severity which most programs do not use as severity.
instead please try using level which is more accurate. This is less relevant in "modern Windows"  where severity has been removed.

## 7. NRPE

### 7.1 What is insecure mode

The NRPE protocol is broken it is using some strange encryption protocols which are (to our knowledge) rather insecure.
To work around this in 0.4.x we introduced real SSL support as well as certificate based authentication. This became the default in 0.4.3.

To allow old "legacy" `check_nrpe` connect to NSClient++ you need to enable *insecure mode* which can be done in multiple ways.

1.  In the MSI installer there is an option to select insecure mode
2.  From command line you can run the `nscp nrpe install --insecure`
3.  You can manually set the option in your config file

All these options will result in the following configuration:

```
[/settings/NRPE/server]
certificate key =
certificate = ${certificate-path}/certificate.pem
ssl options =
allowed ciphers = ALL:!MD5:@STRENGTH:@SECLEVEL=0
use ssl = true
insecure = true
```

`use ssl`, not `ssl`: the server registers the former, and a stray `ssl = true`
is read by nothing at all.

If you instead opt to use the more secure standard SSL approach used in NSClient++ you can easily install NSClient++ on a Linux system as well.


## 8. My question is not here?

Please ask in the forums and I will try to answer your question.
