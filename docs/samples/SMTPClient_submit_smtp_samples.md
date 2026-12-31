**Send a check result as email:**

```
submit_smtp target=mail command=nightly_backup result=CRITICAL "message=backup failed"
OK: Message submitted
```

**A typical target:**

The defaults (`nscp@localhost` for both sender and recipient) exist to make the
module start, not to be used — public providers reject mail from an address they
do not consider yours.

```ini
[/settings/smtp/client/targets/mail]
address = smtp://smtp.example.com:587
security = starttls
username = alerts@example.com
password = <app password>
sender = alerts@example.com
recipient = ops@example.com, oncall@example.com
```

That is all a target needs. The subject (`[${kind_title}] ${alias} on ${host}
is ${status}`, which reads `[NSClient++] ...` for every result unless the target
sets `notify = changes`) and the mail itself — the check, its status, its output and its
performance data, as HTML with a plain-text alternative — are built in; set
`subject`, `template` or `template file` only to change them.

**See that it works, and what an alert looks like:**

```
nscp smtp test --target mail
Test mail sent to ops@example.com, oncall@example.com through smtp.example.com:587
```

**Compose the mail from the command line:**

```
submit_smtp target=mail command=check_drivesize result=CRITICAL "message=/var is full" "subject=[ALERT] ${alias} is ${status}" "template=${alias}: ${output}"
OK: Message submitted
```

`${alias}` is the originating check name, `${status}` its state and `${output}`
what it said; the older `%source%` and `%message%` still work. Put the status in
the subject if the mail is going to a phone.

**Several recipients:**

`recipient` takes one address or a comma-separated list. Every address gets the
same mail and is named in its `To:` header. One address the server refuses fails
the whole mail, so nobody gets half an alert list's worth of repeats:

```
submit_smtp target=mail command=nightly_backup result=CRITICAL "message=backup failed"
UNKNOWN: SMTP send failed: RCPT TO <gone@example.com> rejected: 550 5.1.1 No such user here
```

**Plain text only:**

```ini
[/settings/smtp/client/targets/pager]
recipient = pager@example.com
format = text
```

**Route results rather than calling this by hand:**

```ini
[/settings/scheduler/schedules/disk]
command = check_drivesize
interval = 15m
channel = SMTP
```

By default one submitted result is one email, so a check that runs every
minute sends a mail every minute. Set `notify = changes` on the target to mail
only what changed:

**Mail when a check breaks, is still broken, and is fixed:**

```ini
[/settings/smtp/client/targets/mail]
address = smtp://smtp.example.com:587
sender = alerts@example.com
recipient = ops@example.com
notify = changes
confirm = 3
remind every = 4h
minimum status = critical

[/settings/scheduler/schedules/disk]
command = check_drivesize
interval = 5m
channel = SMTP
target = mail
```

The disk check runs every five minutes, but the mail goes out once it has been
CRITICAL three runs in a row (`[PROBLEM] disk on web01 is CRITICAL`), again
every four hours while it stays there (`[REMINDER] ...`), and once more when it
is back to OK (`[RECOVERY] ...`). The reminders and the recovery are replies to
the problem mail, so a mail client shows the incident as one thread. A WARNING
alone sends nothing here, since `minimum status` is `critical`.

The scheduler is not held up by a slow or unreachable mail server: these
mails are queued per target and retried with a growing delay, and the state is
saved in the agent's storage when the agent stops, so a restart neither
repeats a problem nor forgets one.

**Say so when a check stops reporting, for a weekly check too:**

```ini
[/settings/smtp/client/targets/mail]
notify = changes
forget after = 200h
notify removed = true

[/settings/scheduler/schedules/certs]
command = check_certificate
interval = 7d
channel = SMTP
target = mail
```

A check is forgotten once it has not reported for `forget after`, so for a
weekly check it is set above a week. If the `certs` schedule is deleted while
its problem is open, 200 hours after its last result the target mails
`[REMOVED] certs on web01 is UNKNOWN` in the incident's thread, saying it is
no longer tracked, instead of leaving the incident open for ever. Had it been
OK when it was deleted, the same mail goes out as a mail of its own: every
tracked check that stops reporting is mailed about, so deleting many schedules
at once sends one mail each. The hours the agent itself was stopped do not
count towards the 200.

**Mail a summary every day, so that a dead agent is noticed:**

```ini
[/settings/smtp/client/targets/mail]
notify = changes
heartbeat = 24h
```

With `notify = changes` nothing is mailed while all is well - and nothing is
mailed by an agent that is not running either. A heartbeat mails a summary of
the target every 24 hours, whatever happened, so the day it does not arrive
says something is wrong. Captured against a test listener, with `heartbeat = 25s`
and one check failing on purpose:

```
Subject: [Heartbeat] NSClient++ on web01.example.com: 3 checks, 1 problem

NSClient++ on web01.example.com is running: 3 checks, 1 problem.

Open problems:
  disk is CRITICAL since 2026-12-19 10:56:18 (19s)

A heartbeat is mailed every 25s while the agent runs. If one does not arrive, the agent is not running or cannot reach the mail server.

-- 
NSClient++ on web01.example.com, 2026-12-19 10:56:38
```

and, once the check was fine again:

```
Subject: [Heartbeat] NSClient++ on web01.example.com: 3 checks, no problems

NSClient++ on web01.example.com is running: 3 checks, no problems.

No check has a problem open.

A heartbeat is mailed every 25s while the agent runs. If one does not arrive, the agent is not running or cannot reach the mail server.

-- 
NSClient++ on web01.example.com, 2026-12-19 10:57:27
```

The heartbeat only helps if someone, or a mail rule or a service that expects
it, notices when it does not come: an agent that is down cannot say so.

**What the machine looked like, in the alert** (`include context`):

```ini
[/settings/core/failed checks]
capture diagnostics = true

[/settings/system/unix/diagnostics]
processes = true

[/settings/SMTP/client/targets/default]
address = smtp.example.com:587
sender = alerts@example.com
recipient = ops@example.com
include context = diagnostics

[/settings/scheduler/schedules/cpu]
channel = SMTP
interval = 5s
command = check_critical "message=CPU is critical"
```

The text of a mail it sent, captured on a Linux test machine (a few of the ten
rows of each process table are left out here):

```
Subject: [NSClient++] cpu on web01 is CRITICAL

cpu on web01 is CRITICAL

CPU is critical

Diagnostics of the agent's machine, taken 2026-12-21 08:16:18:

The last failed checks, newest first
  time                  command         status    subject    message
  2026-12-21T08:16:13Z  check_critical  CRITICAL  Scheduler  CPU is critical
  2026-12-21T08:16:13Z  check_critical  CRITICAL  Scheduler  CPU is critical

The processes using the most CPU over the last second
  name             pid   cpu (percent)  working_set (bytes)  private_bytes (bytes)
  node             2238  0              344702976            298041344
  npm exec jest -  2225  0              68689920             25550848
  nscp             2271  0              31244288             5459968
  bash             2222  0              3567616              495616
  sh               366   0              2076672              397312

The processes with the largest working set
  name             pid   cpu (percent)  working_set (bytes)  private_bytes (bytes)
  node             2238  0              344702976            298041344
  npm exec jest -  2225  0              68689920             25550848
  nscp             2271  0              31244288             5459968
  bash             2222  0              3567616              495616
  sh               366   0              2076672              397312

-- 
NSClient++ on web01, check "check_critical", 2026-12-21 08:16:18
```

The HTML body has the same tables. The check here is `check_critical`, which
only says what it is told to, so nothing was in fact using the CPU; with
`check_cpu` the first process table is where to look. The first table is the
core's own and is there without any module's help. A mail sent before the
first diagnostics round has run - the first seconds after the agent starts -
has no tables at all, and neither has the mail about an `OK` result:

```
Subject: [NSClient++] fine on web01 is OK

fine on web01 is OK

All is well

-- 
NSClient++ on web01, check "check_ok", 2026-12-21 08:16:18
```

**A password with `security = none` is refused, not sent in the clear:**

```
submit_smtp target=mail security=none
UNKNOWN: SMTP send failed: refusing to send AUTH credentials in clear; set security=starttls or security=tls
```

Fix the security setting rather than removing the password.

**Other failures the server reports:**

```
submit_smtp target=mail security=starttls
UNKNOWN: SMTP send failed: server did not advertise STARTTLS but security=starttls was requested

submit_smtp target=mail
UNKNOWN: SMTP send failed: a username is configured but the server does not advertise AUTH: 250-smtp.example.com
```

**Nothing listening:**

```
submit_smtp host=127.0.0.1 port=15670 command=nightly_backup result=CRITICAL "message=backup failed" sender=alerts@example.com recipient=ops@example.com
UNKNOWN: SMTP send failed: connect failed: Connection refused
```

**Transport security:**

`starttls` (the default, port 587) connects in clear and upgrades before
authenticating; `tls` (alias `ssl`, port 465) is TLS from the first byte;
`none` is unencrypted. `ca` selects the verification bundle, and
`ehlo-hostname` overrides the name announced in EHLO, which some servers check
against forward/reverse DNS before accepting mail.
