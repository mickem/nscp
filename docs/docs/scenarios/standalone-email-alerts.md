# Stand-alone E-mail Alerts

**Goal:** Have NSClient++ watch a host on its own and send e-mail when
something breaks, while it stays broken, and when it is fixed - with no
monitoring server anywhere.

The agent runs its checks on a schedule (`Scheduler`), hands every result to
`SMTPClient`, and `SMTPClient` decides which of them are worth a mail. A
check that is fine sends nothing; one that breaks sends one mail, a reminder
every few hours while it lasts, and one when it recovers, all in one thread.
A daily *heartbeat* says the agent is still alive.

This works the same on Windows and Linux.

---

## Prerequisites

NSClient++ 0.30.0 or later, installed as described in
[Installing](../setup/installing.md). The agent only makes outbound
connections to the mail server, so nothing has to listen on the network. On
Windows, leave the listeners out:

```
msiexec /qn /i NSCP-<version>-x64.msi MONITORING_TOOL=none CONF_NRPE=0 CONF_NSCLIENT=0 CONF_WEB=0
```

Four modules:

| Module | What it does here |
|--------|-------------------|
| [`CheckSystem`](../reference/check/CheckSystem.md) | `check_cpu` and `check_memory` |
| [`CheckDisk`](../reference/check/CheckDisk.md) | `check_drivesize` |
| [`Scheduler`](../reference/generic/Scheduler.md) | Runs the checks every few minutes and puts the results on a channel |
| [`SMTPClient`](../reference/client/SMTPClient.md) | Listens on that channel and mails what changed |

An SMTP server the agent can reach and log in to: your own relay, or a
submission service (see [The mail server](#the-mail-server)).

---

## Configuration

The whole setup, in `nsclient.ini`:

```ini
[/modules]
CheckSystem = enabled
CheckDisk = enabled
Scheduler = enabled
SMTPClient = enabled

[/settings/SMTP/client]
; The host name the mails name. auto is the computer's name.
hostname = auto

[/settings/SMTP/client/targets/default]
address = smtp.example.com:587
security = starttls
username = alerts@example.com
password = <app password>
sender = alerts@example.com
recipient = ops@example.com
; Mail what changed, not every result.
notify = changes
; Two results in a row before a status counts.
confirm = 2
; Mail an open problem again every four hours.
remind every = 4h
; Mail a summary once a day, whatever happened.
heartbeat = 24h

; Every schedule below inherits these.
[/settings/scheduler/schedules/default]
channel = SMTP
interval = 5m

[/settings/scheduler/schedules/cpu]
command = check_cpu

[/settings/scheduler/schedules/memory]
command = check_memory

[/settings/scheduler/schedules/disk]
command = check_drivesize "warn=free < 20%" "crit=free < 10%"
```

What each part does:

- **`channel = SMTP`** on the schedules is what connects them to
  `SMTPClient`, which listens on the `SMTP` channel. A schedule without it
  sends its result to `NSCA`, the scheduler's default.
- **The target** `default` is the one a result goes to when the schedule
  names none (`target = ...` on a schedule picks another, with its own
  recipients).
- **`notify = changes`** makes the target keep track of each check and mail
  only when something changed. The default, `all`, mails every result: three
  checks every five minutes is 864 mails a day.
- **`confirm = 2`** - a status counts once two results in a row say it, so a
  check that fails once and is fine on the next run sends nothing. With a
  5-minute interval a problem is mailed 5 to 10 minutes after it starts.
- **`remind every = 4h`** mails an open problem again after four hours
  without a change. `0` (the default) never reminds.
- **`heartbeat = 24h`** mails a summary of the target once a day: how many
  checks it tracks, and the problems that are open. See
  [What it cannot do](#what-it-cannot-do) for why.
- **Leave `report` alone** on the schedules. The target needs every result,
  `OK` included, to know when a problem is over; a schedule with
  `report = critical,warning` never delivers the `OK` that ends an incident.
  Use `minimum status = critical` on the target to mail only critical
  problems instead.

- **`recipient`** takes several addresses, separated by commas. All of them
  get the same mail; if the server refuses one, none of them does, and the
  log names the address.

For every key of the target, see
[Mail on changes only](../reference/client/SMTPClient.md#mail-on-changes-only).

### Choose the checks

Run a check by hand before you schedule it, to see what it says on this host.
`nscp test` starts the agent in the foreground with your configuration and
takes commands; stop the service first, so that the two do not both mail:

```
$ nscp test
check_drivesize "warn=free < 20%" "crit=free < 10%"
OK: OK All 7 drive(s) are ok
exit
```

A mail calls the check by the name of its schedule, so name schedules for the
person who reads the mail. Two more that suit most hosts:

```ini
; Automatic services on Windows, enabled systemd units on Linux.
[/settings/scheduler/schedules/services]
command = check_service

; One drive on a schedule of its own. On Windows: drive=C:
[/settings/scheduler/schedules/root disk]
command = check_drivesize drive=/ "warn=used > 85%" "crit=used > 95%"
interval = 15m
```

`check_service` often finds something on its first run that is stopped for a
good reason. See [Service & Process Monitoring](service-monitoring.md) for
how to leave it out.

### The mail server

`security` and the port in `address` go together:

| `security` | Port | Use |
|------------|------|-----|
| `starttls` (default) | 587 | Most servers: connects in clear and switches to TLS before it logs in |
| `tls` | 465 | TLS from the first byte |
| `none` | 25 | A trusted relay on your own network, without `username` and `password`. A password is refused rather than sent in clear |

NSClient++ logs in with a user name and a password; it does not support OAuth.
That decides which services it can use:

- **Your own relay** that accepts mail from this host is the simplest: no
  password to store.
- **Gmail and Google Workspace:** `smtp.gmail.com:587`, the full address as
  `username`, and an app password, which needs 2-Step Verification on the
  account.
- **Microsoft 365:** `smtp.office365.com:587` with the mailbox's address as
  `username`. Microsoft is retiring password logins here: they are
  [off by default from about January 2027](https://techcommunity.microsoft.com/blog/exchange/updated-exchange-online-smtp-auth-basic-authentication-deprecation-timeline/4489835),
  and are to be removed altogether later. Use a relay for a new setup.

Set `sender` to the address you log in as, since these services reject or
rewrite mail from any other.

### Keep the password safe

The password is in clear text in `nsclient.ini`:

- **Linux:** the package makes the file readable by `root` and the `nsclient`
  group only. Keep it that way if you replace the file:
  `chown root:nsclient` and `chmod 640`.
- **Windows:** with the default layout any user who can log in to the host can
  read the file. Move the password to the
  [credential manager](../setup/securing.md#using-credential-manager), or use
  the [modern layout](../concepts/file-layout.md#windows), which restricts the
  file to `SYSTEM` and `Administrators`.

Either way, use an account that can do nothing but send these mails.

---

## Test it

Before waiting for a disk to fill, send a sample alert through the target:

```
nscp smtp test
```

It goes by the path a scheduled result takes - the target's own address,
login, recipients and templates - and says what the server answered. From the
run the mails below were captured from (the address is the test listener's):

```
Test mail sent to ops@example.com through 127.0.0.1:2531
```

and the mail that arrived:

```
Subject: [NSClient++] test alert on web01.example.com is WARNING

test alert on web01.example.com is WARNING

This is a test alert sent with `nscp smtp test`. Nothing is wrong: the figures below are made up to show what an alert looks like.

  C: used = 91%, warn 85, crit 95
  C: free = 22.4GB, warn 37.5, crit 12.5

-- 
NSClient++ on web01.example.com, check "check_drivesize", 2026-12-19 10:57:19
```

A test mail is always sent at once and is not tracked: it does not open an
incident. `nscp smtp test --target name` tests another target. When it fails
it says why - the server refused the login, nothing listens on the port, the
certificate does not verify - and nothing else needs to run for it.

To see the mails without involving a real server, run a test server such as
[Mailpit](https://mailpit.axllent.org/), which accepts every mail and shows it
in a browser, and point the target at it: `address = 127.0.0.1:1025` and
`security = none`, without `username` and `password`.

---

## What the mails look like

These are the mails of one run, as they arrived (the plain-text part; each
also has an HTML part with the status as a coloured title and the performance
data as a table). To get a problem in a few seconds rather than hours the run
used shorter times and a disk threshold the disk was sure to break -
`interval = 5s`, `remind every = 30s`, `heartbeat = 25s`, and
`check_drivesize drive=/ "warn=used > 3%" "crit=used > 4%"` - with the
agent's `hostname` set to `web01.example.com`. Halfway through, the agent was
stopped, the threshold put back to `"warn=free < 20%" "crit=free < 10%"`, and
the agent started again.

### Problem

Two results in a row were `CRITICAL`, so an incident opens:

```
Subject: [PROBLEM] disk on web01.example.com is CRITICAL
Message-ID: <nscp-incident-b6e6d26c865b52936379de477bde1cb6@example.com>

disk on web01.example.com is CRITICAL

CRITICAL /: 11.456GB/251.972GB used

In this state since 2026-12-19 10:56:18 (5s).

  / used = 11.45592GB, warn 7.55916, crit 10.07889
  / used % = 5%, warn 3, crit 4

-- 
NSClient++ on web01.example.com, check "check_drivesize", 2026-12-19 10:56:23
```

The `Message-ID` is derived from the incident: every later mail about it
answers this one, so a mail client shows the incident as one thread.

### Heartbeat

On its own clock, whatever the checks do. It lists the open problem:

```
Subject: [Heartbeat] NSClient++ on web01.example.com: 3 checks, 1 problem

NSClient++ on web01.example.com is running: 3 checks, 1 problem.

Open problems:
  disk is CRITICAL since 2026-12-19 10:56:18 (19s)

A heartbeat is mailed every 25s while the agent runs. If one does not arrive, the agent is not running or cannot reach the mail server.

-- 
NSClient++ on web01.example.com, 2026-12-19 10:56:38
```

A heartbeat is in no thread: it has a `Message-ID` of its own and no
`In-Reply-To`.

### Reminder

Nothing changed for `remind every`; the mail answers the problem mail:

```
Subject: [REMINDER] disk on web01.example.com is CRITICAL
In-Reply-To: <nscp-incident-b6e6d26c865b52936379de477bde1cb6@example.com>
References: <nscp-incident-b6e6d26c865b52936379de477bde1cb6@example.com>

disk on web01.example.com is CRITICAL

CRITICAL /: 11.456GB/251.972GB used

In this state since 2026-12-19 10:56:18 (35s).

  / used = 11.45592GB, warn 7.55916, crit 10.07889
  / used % = 5%, warn 3, crit 4

-- 
NSClient++ on web01.example.com, check "check_drivesize", 2026-12-19 10:56:53
```

Here the agent was stopped and started again with the normal threshold. The
new agent read what the old one knew: the incident was still open, so it did
not mail the problem again, and its first heartbeat still listed it - it went
out just before the check had been `OK` twice in a row:

```
Subject: [Heartbeat] NSClient++ on web01.example.com: 3 checks, 1 problem

NSClient++ on web01.example.com is running: 3 checks, 1 problem.

Open problems:
  disk is CRITICAL since 2026-12-19 10:56:18 (45s)

A heartbeat is mailed every 25s while the agent runs. If one does not arrive, the agent is not running or cannot reach the mail server.

-- 
NSClient++ on web01.example.com, 2026-12-19 10:57:02
```

### Recovery

Two results in a row were `OK`: the incident ends, in its thread, although it
began before the restart:

```
Subject: [RECOVERY] disk on web01.example.com is OK
In-Reply-To: <nscp-incident-b6e6d26c865b52936379de477bde1cb6@example.com>
References: <nscp-incident-b6e6d26c865b52936379de477bde1cb6@example.com>

disk on web01.example.com is OK

OK All 1 drive(s) are ok

Was CRITICAL; in this state since 2026-12-19 10:56:59 (5s).

  / free = 240.51633GB, warn 50.39445, crit 25.19722
  / free % = 95%, warn 20, crit 10

-- 
NSClient++ on web01.example.com, check "check_drivesize", 2026-12-19 10:57:04
```

### Heartbeat, all well

```
Subject: [Heartbeat] NSClient++ on web01.example.com: 3 checks, no problems

NSClient++ on web01.example.com is running: 3 checks, no problems.

No check has a problem open.

A heartbeat is mailed every 25s while the agent runs. If one does not arrive, the agent is not running or cannot reach the mail server.

-- 
NSClient++ on web01.example.com, 2026-12-19 10:57:27
```

`cpu` and `memory` were fine throughout and sent nothing; they only show up as
checks counted in the heartbeat. A change of severity (`WARNING` to
`CRITICAL`) would have been a `[CHANGE]` mail in the same thread. The subject
and the body of the alert mails can be changed with `subject`, `template` and
`template file` on the target (see
[Composing the mail](../reference/client/SMTPClient.md#composing-the-mail)),
and those of the heartbeat, which has its own, with `heartbeat subject` and
`heartbeat template file` (see
[A heartbeat](../reference/client/SMTPClient.md#a-heartbeat)).

---

## What survives a restart

What the target knows - for each check, its status, whether the recipient was
told of a problem (the open incident and its thread), when it was last
mailed, and when the last heartbeat went out - is kept in memory and saved in
the agent's storage (`nsclient.sqlite3`) when the agent stops cleanly: a service
stop, a shutdown, or a settings reload. The next start reads it back:

- An open problem is not mailed again, and its recovery is mailed in its
  thread, as in the run above.
- A problem that was never mailed - not confirmed yet, or its mail not taken
  by the server before the stop - is still owed, and is mailed by the new
  agent.
- Time the agent was down does not count. Reminders and the heartbeat are
  moved on by it: a reminder that was an hour away when the agent stopped is
  an hour away when it is back. When the problem began is not moved, so
  "since" stays true.
- A heartbeat is not sent at start-up, or by a settings reload; it is due
  `heartbeat` after the last one, as before the stop.

What does not survive:

- **A crash.** Nothing is written while the agent runs. An agent that
  crashed, was killed, or lost power starts with what it knew at its last
  clean stop: a problem that began since then is mailed again, one that
  ended since then gets its recovery, and the heartbeat counts from the last
  one before that stop.
- The check results themselves. A reminder that falls due right after a
  restart waits for the check's next result to say it with.
- The first results after a start that are `UNKNOWN` are not counted:
  `check_cpu` and `check_memory` answer `UNKNOWN` until their background
  collector has its first sample, which is not a problem worth a mail.

---

## Optional: what the machine looked like

A problem mail says that the CPU is critical, not what was using it. The agent
can add that: tables of the processes using the most CPU and memory, and of
whatever else it collects, as they were when the check failed.

```ini
[/settings/core/failed checks]
capture diagnostics = true

; /settings/system/windows/diagnostics on Windows.
[/settings/system/unix/diagnostics]
processes = true

[/settings/SMTP/client/targets/default]
include context = diagnostics
```

The tables follow the check's own output in a problem, a change and a
reminder; a recovery and a heartbeat do not carry them. They are a snapshot of
the whole machine, taken on an interval and at most a couple of minutes from
the result, and a mail simply goes without them when there is none to show.

They also leave the host with the mail: process names, services with their
executables and accounts, log messages. Turn it on for recipients who may read
that, and not on a target with `security = none`. See
[What the machine looked like](../reference/client/SMTPClient.md#what-the-machine-looked-like-include-context)
for what is sent, when, and how much.

---

## Optional: run more checks when one fails

The diagnostics are the same tables for every problem. To choose what goes in
the mail yourself, put a small [Lua script](../extending/lua.md) between the
`Scheduler` and `SMTPClient`. For a result that is not `OK` it runs the checks
you list and adds what they say below the check's own output. It passes every
result on, so the target still decides what is mailed.

Save this as `mail_context.lua`:

```lua
-- mail_context.lua: run a few more checks when a check is not OK, and put what
-- they say in the mail. Schedules send to this script's channel instead of
-- SMTP; every result, OK included, is passed on to SMTP, which still decides
-- what is mailed.

local SECTION = "/settings/mail context"
local settings = Settings()
local core = Core()

local channel      = settings:get_string(SECTION, "channel", "MAIL")
local smtp_channel = settings:get_string(SECTION, "smtp channel", "SMTP")

-- label = command line, run in the order of the labels.
local commands = {}
for _, label in ipairs(settings:get_section(SECTION .. "/commands")) do
  table.insert(commands, { label = label, line = settings:get_string(SECTION .. "/commands", label, "") })
end
table.sort(commands, function(a, b) return a.label < b.label end)

-- 'check_process "filter=a b" x' -> "check_process", { "filter=a b", "x" }
local function split_args(line)
  local out, word, quoted = {}, "", false
  for ch in line:gmatch(".") do
    if ch == '"' then
      quoted = not quoted
    elseif ch:match("%s") and not quoted then
      if word ~= "" then table.insert(out, word) end
      word = ""
    else
      word = word .. ch
    end
  end
  if word ~= "" then table.insert(out, word) end
  return table.remove(out, 1), out
end

local function on_submit(_, command, code, lines, meta)
  local text, perf_data = {}, {}
  for message, perf in pairs(lines) do
    table.insert(text, message)
    if perf ~= "" then table.insert(perf_data, perf) end
  end
  if code ~= "ok" then
    for _, extra in ipairs(commands) do
      local name, args = split_args(extra.line)
      local ran, result, message = pcall(function() return core:simple_query(name, args) end)
      table.insert(text, "\n" .. extra.label .. ":")
      table.insert(text, ran and message or ("failed: " .. tostring(result)))
    end
  end
  -- Keep the schedule's name, host and target: they decide what the mail is
  -- called, and where it goes.
  return core:simple_submit(smtp_channel, command, code, table.concat(text, "\n"), table.concat(perf_data, " "),
    { alias = meta.alias, source = meta.source, target = meta.target })
end

Registry():simple_subscription(channel, on_submit, "Add context to a mail")
```

Copy it to the agent's scripts and enable it (as root or an administrator):

```
nscp lua add --script mail_context.lua --import ./mail_context.lua
```

Then send the schedules to the script's channel, `MAIL`, and list the checks to
run. They run in the order of their names, hence the numbers:

```ini
[/settings/scheduler/schedules/default]
channel = MAIL
interval = 5m

[/settings/mail context/commands]
1 large processes = check_process "filter=working_set > 400M" "top-syntax=${list}" "detail-syntax=${exe} ${working_set}"
2 services = check_service
```

The mail then reads (from a run with a disk threshold the disk was sure to
break):

```
Subject: [PROBLEM] root disk on web01.example.com is WARNING

root disk on web01.example.com is WARNING

WARNING /: 120.767GB/0.983TB used

1 large processes:
python3.12 459.844MB

2 services:
CRITICAL: wsl-pro=unknown

In this state since 2026-12-26 10:57:51 (5s).

  / used = 120.76735GB, warn 10.06853, crit 956.51123
  / used % = 12%, warn 1, crit 95

-- 
NSClient++ on web01.example.com, check "check_drivesize", 2026-12-26 10:57:56
```

The checks run for every result that is not `OK`, whether or not it is mailed,
so list quick ones. What they say leaves the host with the mail, as the
diagnostics do.

---

## What it cannot do

- **A dead agent cannot report itself.** When the agent is not running - the
  service stopped or crashed, the host is down or cannot reach the mail
  server - nothing is mailed: no problem, no recovery, no heartbeat. That is
  what mailing from the monitored host itself means, and no setting changes
  it. The heartbeat is there for exactly this, but it only helps if someone,
  or something, notices the mail that did not come: a mail rule that raises
  an alarm when no `[Heartbeat]` arrived in a day, a ticket system, or a dead
  man's switch service that expects a mail. If that matters, also watch the
  host from somewhere else.
- **Mail is the only way out.** A mail server that refuses or does not
  answer delays the mails - they are retried after 5 seconds, then 10, 20
  and so on up to every 5 minutes, until they go out - and a problem that is
  over before its mail could go out is not mailed at all.
- **One host.** The agent mails about itself. To watch many hosts, each one
  runs its own copy of this setup (the
  [fleet](fleet-config-management.md) can hand it out), or use a
  monitoring server.
- **No history.** The mails are the record; the agent keeps no list of past
  incidents to look at.

---

## Troubleshooting

`nscp smtp test` prints why a mail was not sent. For the running agent, look in
the log: `journalctl -u nsclient` on Linux, `nsclient.log` on Windows.

| Symptom | Cause |
|---------|-------|
| A mail for every result | The target does not set `notify = changes`. |
| No mail for a problem | It has not lasted for `confirm` results yet, or it is below `minimum status`. |
| No mail at all from a schedule | It has no `channel = SMTP`, so its results go to `NSCA`. |
| No recovery, and reminders for a check that is fine | The schedule has a `report` without `ok`. Remove it, and use `minimum status` on the target instead. |
| `server did not advertise STARTTLS` | `security = starttls` against a server or port without it. Port 465 needs `security = tls`. |
| `refusing to send AUTH credentials in clear` | A password together with `security = none`. |
| The server rejects the agent's host name | It checks the name the agent introduces itself with. Set `ehlo-hostname` on the target to a name that is in DNS. |

---

## Next steps

- [Mail on changes only](../reference/client/SMTPClient.md#mail-on-changes-only)
  for every key: `minimum status`, `forget after`, `notify removed` for a
  check whose schedule was removed, and the limits of the queue.
- [Linux Server Health](linux-server-health.md) and
  [Windows Server Health](windows-server-health.md) for more checks to
  schedule the same way.
- [Disk Space Alerting](disk-space.md) for drive selection and thresholds.
