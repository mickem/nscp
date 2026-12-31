# SMTPClient

SMTP client can be used both from command line and from queries to check remote systems via SMTP

## Enable module

To enable this module and allow using the commands you need to add `SMTPClient = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
SMTPClient = enabled
```

## Queries

A quick reference for all available queries (check commands) in the SMTPClient module.

**List of commands:**

A list of all available queries (check commands)

| Command                     | Description                                   |
|-----------------------------|-----------------------------------------------|
| [submit_smtp](#submit_smtp) | Submit information to the remote SMTP server. |

### submit_smtp

Submit information to the remote SMTP server.

#### About `submit_smtp`

`submit_smtp` sends a check result as an **email**. It is the "just tell someone"
destination for a host that has no monitoring server to report to, or as a
last-resort notification path alongside a real one.

The usual way to use it is to route results rather than call it by hand: give a
scheduled check `target=smtp`, or add the module's channel to the channels a
check reports on. A direct call is mainly useful for verifying that the server
accepts the message.

##### Trying a target: `nscp smtp test`

```
nscp smtp test [--target name]
```

sends one sample alert through a configured target (`default` when none is
named) and says whether the server took it:

```
Test mail sent to ops@example.com, oncall@example.com through smtp.example.com:587
```

It uses the target exactly as a scheduled check's result would — its address,
login, recipients and templates — so a mail that arrives shows both that
delivery works and what an alert will look like. The sample is a `WARNING` with
made-up performance data, and says in its text that nothing is wrong. A target
that is not configured is refused rather than answered with the default one.
The web interface has the same thing as **Send test mail** on each target.

##### Composing the mail

`sender` is both the envelope sender and the `From:` header. `recipient` is who
the mail goes to: one address, or several separated by commas
(`recipient = ops@example.com, oncall@example.com`). Each gets the same mail and
all of them are named in its `To:` header. If the server refuses one address the
mail is sent to none of them, and the submission fails naming the address: a
mail that reached half the list would be reported as a failure and repeated to
the half that already has it.

A target that sets neither `template` nor `template file` sends the **built-in
mail**: the check, the host and the status in a coloured title, the check's
output, and a table of its performance data with the thresholds. It is sent as
HTML with a plain-text alternative, so it reads properly in a mail client and
on a pager alike; `format = text` sends the plain text alone. Both forms are
reproduced under [The built-in templates](#the-built-in-templates) as a starting
point for a template of your own.

`${host}` is the `hostname` setting of the module (`/settings/SMTP/client`),
which defaults to the computer's name.

`subject` (default `[${kind_title}] ${alias} on ${host} is ${status}`, which
reads `[NSClient++] disk on web01 is CRITICAL` for a target that sends every
result) and
`template` (a one-line body, sent as plain text in place of the built-in mail)
are one-line templates. A placeholder is replaced by a field of the result, and can
be written `${name}`, `%(name)` — the spellings `top-syntax` and
`detail-syntax` use — or the older `%name%`:

| Field | What it holds |
|-------|---------------|
| `alias` | The name the result was submitted under: the schedule's name for a scheduled check, the command when there is none. `source` is the same field, so `%source%` keeps working. |
| `command` | The check that ran. |
| `host` | The host the result is about: the schedule's `source`, or `source-host=` on `submit_smtp`; when the result names none (a schedule without `source`, a script's `simple_submit`), the module's `hostname` setting (default `auto`, this machine's name). |
| `time` | When the mail was rendered, local time. |
| `status` | `OK`, `WARNING`, `CRITICAL` or `UNKNOWN`. |
| `output` | The check's text without performance data. |
| `perfdata` | The performance data alone, in Nagios syntax. |
| `message` | Both, as the Nagios plugin string — what `%message%` has always been. |
| `kind` | `problem`, `reminder`, `recovery`, `change` or `removed` for a target with `notify = changes` (see [Mail on changes only](#mail-on-changes-only)); `result` for every other mail. |
| `kind_title` | `PROBLEM`, `REMINDER`, `RECOVERY`, `CHANGE` or `REMOVED`, and `NSClient++` for a `result`: what the default subject puts in brackets. |
| `previous` | The status before the current one began; for `removed`, the status the check was last in. Not set for a `result`, nor for a first problem with nothing before it. |
| `since`, `duration` | When the current status began, local time, and how long ago that was (`45s`, `12m 5s`, `2h 5m`, `3d 4h`). Not set for a `result`. For `removed`, `since` is not set and `duration` is how long the check has not reported. |
| `count` | Results in the current status, the first included. Not set for a `result` or `removed`. |
| `incident` | The id of one problem-to-recovery span: the mails of one incident share it. Not set for a `result`. |

In `template`, `\n` is a line
break, since an ini value cannot hold one. A placeholder that names no field is
left as written, so a typo shows up in the mail rather than as a gap, and what a
check printed is never read as a template: output containing `${host}` arrives
as `${host}`. Line breaks in anything that reaches the subject become spaces.

##### A body of more than one line: `template file`

`template file` names a [Mustache](https://mustache.github.io/mustache.5.html)
template for the body, and replaces `template` when set. Mustache adds the two
things a one-line template cannot do — repeat and leave out:

| Tag | Meaning |
|-----|---------|
| `{{name}}` | The field. |
| `{{#name}}…{{/name}}` | A section: rendered once per item when the field is a list, once when it is set otherwise. |
| `{{^name}}…{{/name}}` | Rendered only when the field is not set, or is an empty list. |
| `{{.}}` | The item the enclosing section is on. |
| `{{! note }}` | A comment. |

Besides the fields above, a template file has `is_ok`, `is_warning`,
`is_critical`, `is_unknown` and `is_problem` (the status is not OK) to branch
on, the kind as `is_result`, `is_new_problem`, `is_reminder`, `is_recovery`,
`is_change` and `is_removed`, `has_perf`, and
`lines`: each line of the result with its `message` and its `perf` list
(`alias`, `value`, `unit`, `warn`, `crit`, `min`, `max`).

```mustache
{{alias}} on {{host}} is {{status}}
{{time}}

{{output}}
{{#has_perf}}

{{#lines}}
{{#perf}}
  {{alias}} = {{value}}{{unit}}{{#warn}}  (warn {{warn}}, crit {{crit}}){{/warn}}
{{/perf}}
{{/lines}}
{{/has_perf}}

-- 
NSClient++ on {{host}}, check "{{command}}"
```

A tag that stands alone on its line, as the section tags above do, takes the
line with it and leaves no blank line behind.

The extension of the file decides what it is. A file named `.html` or `.htm` is
an **HTML body**: every `{{name}}` is escaped, so what a check printed — an
event log record, a file name, a command line — is shown as text and cannot
bring markup of its own, and the mail is sent with a plain-text alternative
beside it. That alternative is the rendered HTML with its tags removed, or, when
`text template file` names one, a Mustache template of its own. Any other file
is a plain-text body, where nothing is escaped. `{{{name}}}` prints a field
unescaped in either; do not use it for `output`, `message` or anything else a
check supplies.

The file is read on every submission, so an edit takes
effect with the next mail; a file that cannot be read, is empty, is larger than 1 MiB or is
not a regular file, or a template with a section that is never closed, fails the submission with the reason (and the
line) in the log instead of sending a broken mail. `template file` and
`text template file` are settings of the target only — a request cannot name a
file for the agent to read.

##### The built-in templates

What a target with no template of its own sends. The text:

```mustache
{{alias}} on {{host}} is {{status}}

{{#is_removed}}
This check has not reported for {{duration}} and is no longer tracked{{#incident}}: no recovery will be mailed for this incident{{/incident}}. If it should still be running, check its schedule.

Last output seen{{#previous}}, when it was {{previous}}{{/previous}}:
{{/is_removed}}
{{output}}
{{#since}}

{{#previous}}Was {{previous}}; in{{/previous}}{{^previous}}In{{/previous}} this state since {{since}} ({{duration}}).
{{/since}}
{{#has_perf}}

{{#lines}}
{{#perf}}
  {{alias}} = {{value}}{{unit}}{{#warn}}, warn {{warn}}{{/warn}}{{#crit}}, crit {{crit}}{{/crit}}
{{/perf}}
{{/lines}}
{{/has_perf}}
{{#has_context}}

Diagnostics of the agent's machine{{#context.captured}}, taken {{context.captured}}{{/context.captured}}:
{{#context.tables}}

{{title}}
{{text}}
{{#more}}
  and {{more}} more rows
{{/more}}
{{/context.tables}}
{{#context.truncated}}

(context truncated: not everything that was collected fits in a mail)
{{/context.truncated}}
{{/has_context}}

-- 
NSClient++ on {{host}}, check "{{command}}", {{time}}
```

and the HTML, with its styles inline because mail clients drop `<style>` blocks:

```html
<div style="font-family:Segoe UI,Arial,sans-serif;font-size:14px;color:#222;max-width:720px">
  <div style="padding:12px 16px;color:#fff;font-size:16px;font-weight:600;background:{{#is_ok}}#2e7d32{{/is_ok}}{{#is_warning}}#ed6c02{{/is_warning}}{{#is_critical}}#c62828{{/is_critical}}{{#is_unknown}}#616161{{/is_unknown}}">
    {{alias}} on {{host}} is {{status}}
  </div>
  <table style="border-collapse:collapse;margin:12px 0">
    <tr><td style="padding:2px 12px 2px 0;color:#666">Host</td><td>{{host}}</td></tr>
    <tr><td style="padding:2px 12px 2px 0;color:#666">Check</td><td>{{alias}} <span style="color:#888">({{command}})</span></td></tr>
    <tr><td style="padding:2px 12px 2px 0;color:#666">Status</td><td>{{status}}</td></tr>
{{#since}}
    <tr><td style="padding:2px 12px 2px 0;color:#666">Since</td><td>{{since}} ({{duration}}){{#previous}}, was {{previous}}{{/previous}}</td></tr>
{{/since}}
  </table>
{{#is_removed}}
  <p style="margin:0 0 12px">This check has not reported for {{duration}} and is no longer tracked{{#incident}}: no recovery will be mailed for this incident{{/incident}}. If it should still be running, check its schedule.</p>
  <div style="color:#666;margin:0 0 4px">Last output seen{{#previous}}, when it was {{previous}}{{/previous}}:</div>
{{/is_removed}}
  <pre style="background:#f5f5f5;padding:10px;white-space:pre-wrap;margin:0 0 12px">{{output}}</pre>
{{#has_perf}}
  <table style="border-collapse:collapse;font-size:13px">
    <tr style="text-align:left;color:#666"><th style="padding:2px 12px 2px 0">Metric</th><th style="padding:2px 12px 2px 0">Value</th><th style="padding:2px 12px 2px 0">Warn</th><th>Crit</th></tr>
{{#lines}}
{{#perf}}
    <tr><td style="padding:2px 12px 2px 0">{{alias}}</td><td style="padding:2px 12px 2px 0">{{value}}{{unit}}</td><td style="padding:2px 12px 2px 0">{{warn}}</td><td>{{crit}}</td></tr>
{{/perf}}
{{/lines}}
  </table>
{{/has_perf}}
{{#has_context}}
  <div style="margin:16px 0 0;color:#666">Diagnostics of the agent's machine{{#context.captured}}, taken {{context.captured}}{{/context.captured}}</div>
{{#context.tables}}
  <div style="margin:12px 0 4px;font-weight:600">{{title}}</div>
{{#empty}}
  <div style="color:#666;font-size:13px">(no rows)</div>
{{/empty}}
{{^empty}}
  <table style="border-collapse:collapse;font-size:13px">
    <tr style="text-align:left;color:#666">{{#columns}}<th style="padding:2px 12px 2px 0">{{.}}</th>{{/columns}}</tr>
{{#rows}}
    <tr>{{#.}}<td style="padding:2px 12px 2px 0">{{.}}</td>{{/.}}</tr>
{{/rows}}
  </table>
{{/empty}}
{{#more}}
  <div style="color:#666;font-size:13px">and {{more}} more rows</div>
{{/more}}
{{/context.tables}}
{{#context.truncated}}
  <div style="margin-top:12px;color:#666;font-size:13px">(context truncated: not everything that was collected fits in a mail)</div>
{{/context.truncated}}
{{/has_context}}
  <div style="margin-top:16px;color:#999;font-size:12px">NSClient++ on {{host}}, {{time}}</div>
</div>
```

To change the layout, save these as `alert.html` and `alert.txt`, edit them, and
point `template file` and `text template file` at them.

The `has_context` block prints nothing unless the target sets
[`include context`](#what-the-machine-looked-like-include-context); a mail
without it is the mail these templates sent before they had the block.

##### Mail on changes only

By default a target sends every result that reaches it: a check scheduled every
five minutes is a mail every five minutes. `notify = changes` sends only what
changed. For a whole setup that mails from the agent alone - the checks, the
schedules and the target, with the mails it sends - see the
[Stand-alone E-mail Alerts](../../scenarios/standalone-email-alerts.md)
scenario.

```ini
[/settings/SMTP/client/targets/default]
address = smtp.example.com:587
sender = alerts@example.com
recipient = ops@example.com, oncall@example.com
notify = changes
confirm = 2
remind every = 4h
minimum status = critical
forget after = 48h
notify removed = true
heartbeat = 24h
```

| Key | Default | Meaning |
|-----|---------|---------|
| `notify` | `all` | `all` sends every result, as it arrives. `changes` sends the mails below. A value that is neither is logged when the module loads and read as `all`. |
| `confirm` | `1` | How many results in a row a status takes before it counts. A check that changes status more often than that sends nothing. To open an incident any problem at or above `minimum status` counts, so a check alternating between `WARNING` and `CRITICAL` is a problem after `confirm` results. |
| `remind every` | `0` | How long a problem may last before it is mailed again (`4h`, `30m`, `90s`). `0` never reminds. |
| `minimum status` | `warning` | The least a problem has to be to be mailed: `warning` (any problem), `unknown` (UNKNOWN or CRITICAL) or `critical`. |
| `forget after` | `48h` | How long a check may go without a result before it counts as removed and is forgotten (`48h`, `8d`). Set it longer than the longest interval of the checks the target is sent. `0` never forgets: only the bound of 1000 checks per target does. At most ten years; a longer time is logged when the module loads and read as ten years. A value that is not a time is logged when the module loads and read as `48h`. |
| `notify removed` | `false` | Mail every tracked check that stops reporting once more, as `removed`, before it is forgotten - whatever it last said. Off, only a check with an incident open is mentioned, as a warning in the log. Removing many schedules at once sends one mail per check. |
| `heartbeat` | `0` | How often to mail a summary of the target even when nothing changed (`24h`, `7d`), so that one that does not arrive can be noticed; see [A heartbeat](#a-heartbeat). `0` sends none. At most ten years. A value that is not a time is logged when the module loads and sends none; so is a heartbeat on a target with `notify = all`, which it is ignored on. |

!!! warning "The schedule must report every status"
    A target with `notify = changes` decides what to mail from the results it
    is given, so the schedules that feed it must send them all: `report = all`,
    the scheduler's default. A schedule with `report = critical,warning` (or
    any `report` without `ok`) never delivers the `OK` that ends an incident:
    no recovery is mailed, reminders go on while the check is fine again, and
    the incident only ends when the check is forgotten, `forget after` after
    the last problem it reported - as if its schedule had been removed, which
    is all the target can tell. The log says so as a warning naming the check
    (or, with `notify removed`, a `removed` mail says it). Filter with
    `minimum status` instead, which still lets the recovery through.

With `notify = changes`, per check (per `alias`, and per host for a result
that names the host it is from, such as a relayed passive result or a schedule
with `source`):

| Mail | Subject | When |
|------|---------|------|
| problem | `[PROBLEM] disk on web01 is CRITICAL` | The check has been in a problem status for `confirm` results, and it was not already. This opens an *incident*. |
| change | `[CHANGE] disk on web01 is WARNING` | During an incident the check counts as another problem status: `WARNING` to `CRITICAL`, or back. |
| reminder | `[REMINDER] disk on web01 is CRITICAL` | During an incident nothing changed for `remind every`. Sent from the module's own timer, not on the next result. |
| recovery | `[RECOVERY] disk on web01 is OK` | The check counts as `OK` again. This closes the incident. |
| removed | `[REMOVED] disk on web01 is UNKNOWN` | The check has not reported for `forget after`, and `notify removed` is set: sent for every tracked check, whatever it last said. It is forgotten, and an open incident is closed. |

and, about the target rather than one check, when `heartbeat` is set:

| Mail | Subject | When |
|------|---------|------|
| heartbeat | `[Heartbeat] NSClient++ on web01: 12 checks, 1 problem` | `heartbeat` has passed since the last one. See [A heartbeat](#a-heartbeat). |

A check whose first result is `OK` sends nothing, and one whose first result is
a problem sends a problem mail once it is confirmed. A problem is confirmed by
`confirm` problem results in a row, whichever problems they are: `WARNING`,
`CRITICAL`, `WARNING` with `confirm = 3` is a problem, mailed in the status of
the last of them. Only results at or above `minimum status` count towards it,
so with `minimum status = critical` a `WARNING` in between starts the count
again. Once an incident is open a change of severity needs `confirm` results of
the new status, and a recovery `confirm` results of `OK`, so a check that keeps
alternating sends one problem mail and nothing more until it recovers. A problem below
`minimum status` opens no incident, so its recovery is not mailed either; once
an incident is open, a change to a status below the minimum is a `change`, and
only `OK` ends it. An `UNKNOWN` among the first `confirm` results after the agent
starts (or the module reloads) is not counted, since some checks answer
`UNKNOWN` until they have a second sample.

The mails of one incident are one thread in a mail client: the problem mail's
`Message-ID` is derived from the incident, and the reminders, changes, the
recovery and a removal name it in `In-Reply-To` and `References`. A removal
of a check with no incident open is a mail of its own.

Mails are sent from a queue, one per target, on a thread of its own. A mail the
server does not take is retried — after 5 seconds, then 10, 20, and so on up to
every 5 minutes, counted from when the attempt ended — until it goes out, and the check's state as the recipient
knows it only moves once it has. So a problem that happened while the mail
server was down is still mailed when it comes back, once; and a problem that is
over before its mail could go out is not mailed at all. The queue holds one mail
per check, the one that brings the recipient up to date. Past 100 checks waiting
at once the oldest mail is dropped, with a warning in the log. It is still
owed: a result of that check queues it again once the queue has room.

What each target knows is kept in memory, and saved in the agent's storage
(`nsclient.sqlite3`) when the agent stops, so a restart does not repeat a problem
that was already mailed or forget to send its recovery. Nothing is written
while the agent runs: an agent that crashed, or was killed, starts with what
it knew at its last clean stop, so a problem that began since then is mailed
again. Saved state that cannot be read is logged and ignored.

A target tracks at most 1000 checks. A new check past that makes room by
forgetting the one heard from longest ago that has no incident open and no
mail owed (failing that, the one heard from longest ago), with one warning in
the log per pass that says how many were forgotten. A check whose alias and
host together are longer than 256 bytes is tracked under the start of that
name and a hash of all of it, and the result kept for a check's next mail is
cut to 64 KiB (its output, marked as cut, without performance data), so a
sender that varies its names or sends huge results cannot grow the agent's
memory or the saved state without limit. A name that is not valid UTF-8 is
saved with `?` for the bytes that are not, so it cannot make the saved state
unreadable.

Only results that arrive on the module's channel — from a schedule or a
script — are tracked. `submit_smtp` from the command line or over REST, and
`nscp smtp test`, always send at once and report what the server answered, with
`kind = result`.

The module publishes the queues as metrics: `smtp` bundle, `queued` (a gauge),
`sent`, `failed` and `dropped` (counters since the agent started), one sample
per target with the label `target`. A heartbeat waiting to be retried counts in
`queued`, and its attempts in `sent` and `failed`.

###### A check that stops reporting

Nothing about a check's schedule is assumed: one check runs every few seconds,
another once a week, and how long it was between two results says nothing
about the next. The target only knows when it last heard from a check. A check
that has not reported for `forget after` (default `48h`) counts as **removed**
— its schedule was deleted, or it stopped running — and is forgotten. A check
that runs less often than `forget after` is forgotten between its runs and
starts afresh with every result, so set `forget after` above the longest
interval you use (`200h` for a weekly check).

No recovery is mailed for a check that is forgotten with an incident open,
since none came.

- With `notify removed = false` (the default) a check with an incident open
  is named in the log as a warning, and reminders go on until it is
  forgotten. Any other check is forgotten quietly.
- With `notify removed = true` **every tracked check that stops reporting** is
  mailed once more before it is forgotten, as kind `removed` - one that was
  `OK`, one whose problem was never mailed (not yet confirmed, or below
  `minimum status`), and one with an incident open:
  `[REMOVED] disk on web01 is UNKNOWN`, saying that the check has not
  reported for that long and is no longer tracked, with the last output that
  was seen (labelled as such, and with the status it was in, without
  performance data). With an incident open the mail is in its thread and
  says no recovery will come; otherwise it is a mail of its own. It goes
  through the queue and is retried like any other; the check is only
  forgotten once it is sent. A result of the check that arrives meanwhile
  cancels it: the check is alive, and carries on as it was.

!!! warning "Removing many schedules at once sends one mail per check"
    With `notify removed = true`, deleting 200 schedules is 200 `removed`
    mails, `forget after` later. They do not push other mails out of the
    queue: past the 100 it holds they wait their turn (with one warning in
    the log) and go out as it empties. Checks the target forgets to stay
    within 1000 send nothing.

The last result is kept in memory for the mail. With `notify removed = true`
a short summary of it is also saved with the state, so a check removed by
the restart or settings reload that dropped it can still be mailed about:
names, status, host and the start of the output, at most 512 bytes, or 1 KiB
for a check with an incident open. With the bound of 1000 checks that keeps
a target's saved state under 2 MiB (under 1 MiB with no incident open).

###### A heartbeat

With `notify = changes` a healthy host sends nothing, and so does an agent that
has stopped, crashed or lost its way to the mail server. `heartbeat` tells the
two apart: every `heartbeat` (say `24h`) the target mails a summary of itself,
whatever happened, so a day without one is the news.

```ini
[/settings/SMTP/client/targets/default]
notify = changes
heartbeat = 24h
```

!!! warning "A dead agent cannot report itself"
    The heartbeat only says the agent was alive when it was sent. An agent
    that is down sends nothing - no heartbeat either - and nothing in the
    agent can change that. A heartbeat only helps if someone, or something
    (a mail rule, a ticket system, a dead man's switch service), notices the
    mail that did not come.

The mail is kind `heartbeat`. Its status is `OK` when no incident is open, and
otherwise the worst of the open ones (`UNKNOWN` counts as worse than
`WARNING`); its subject reads
`[Heartbeat] NSClient++ on web01: 12 checks, 1 problem`. The body says how
many checks the target tracks and how many have an incident open, then one line
per open incident - its alias, the status the recipient was told, and since
when - worst first, at most 20 and then "and N more". Only incidents the
recipient was told about count: a problem not yet confirmed, or below
`minimum status`, was never mailed and is not listed. A heartbeat is in no
incident's thread: it has a `Message-ID` of its own and no `In-Reply-To`.

A heartbeat is about the target, not a check, so it has a subject and templates
of its own, set on the target like their alert counterparts. It never uses the
alert `subject`, `template`, `template file` or `text template file`, and the
alert mails never use these:

| Key | Default | Meaning |
|-----|---------|---------|
| `heartbeat subject` | `[${kind_title}] NSClient++ on ${host}: ${summary}` | The subject, a one-line template like `subject`. Empty is the default. |
| `heartbeat template file` | (none) | A Mustache template file for the body, read as `template file` is: an `.html` / `.htm` file is an HTML body (values escaped) with a plain-text alternative, any other file a plain-text body. Empty sends the built-in heartbeat mail below. |
| `heartbeat text template file` | (none) | A Mustache template file for the plain-text alternative of an HTML body. Without it the text is the HTML without its tags, or the built-in heartbeat text beside the built-in HTML. |

Like their alert counterparts the two files are settings of the target only -
a request cannot name a file for the agent to read - and `format = text` sends
the text alone. There is no one-line body template for a heartbeat.

The fields a heartbeat's subject and templates see are `host`, `time`,
`status` with `is_ok` ... `is_unknown` and `is_problem`, `kind` (`heartbeat`),
`kind_title` (`Heartbeat`), `is_heartbeat`, and:

| Field | Meaning |
|-------|---------|
| `checks` | How many checks the target tracks. |
| `problems` | How many of them have an incident open. |
| `summary` | Both in words: `12 checks, 1 problem`, `3 checks, no problems`. |
| `every` | The `heartbeat` setting, as a duration: `1d`. |
| `has_open` | Whether any incident is open. |
| `open` | The open incidents, worst first: `alias`, `status`, and `since` and `duration` - absent while the check has moved on and the mail that says so has not gone out yet. |
| `more` | How many open incidents `open` leaves out; absent when none are. |

The fields that describe a check's result (`alias`, `command`, `output`,
`perfdata`, `lines`) are empty: a heartbeat has no result. The built-in
heartbeat text:

```mustache
NSClient++ on {{host}} is running: {{summary}}.

{{#has_open}}
Open problems:
{{#open}}
  {{alias}} is {{status}}{{#since}} since {{since}} ({{duration}}){{/since}}
{{/open}}
{{#more}}
  and {{more}} more
{{/more}}
{{/has_open}}
{{^has_open}}
No check has a problem open.
{{/has_open}}

A heartbeat is mailed every {{every}} while the agent runs. If one does not arrive, the agent is not running or cannot reach the mail server.

-- 
NSClient++ on {{host}}, {{time}}
```

and HTML:

```html
<div style="font-family:Segoe UI,Arial,sans-serif;font-size:14px;color:#222;max-width:720px">
  <div style="padding:12px 16px;color:#fff;font-size:16px;font-weight:600;background:{{#is_ok}}#2e7d32{{/is_ok}}{{#is_warning}}#ed6c02{{/is_warning}}{{#is_critical}}#c62828{{/is_critical}}{{#is_unknown}}#616161{{/is_unknown}}">
    NSClient++ on {{host}} is running: {{summary}}
  </div>
{{#has_open}}
  <table style="border-collapse:collapse;margin:12px 0">
    <tr style="text-align:left;color:#666"><th style="padding:2px 12px 2px 0">Open problem</th><th style="padding:2px 12px 2px 0">Status</th><th>Since</th></tr>
{{#open}}
    <tr><td style="padding:2px 12px 2px 0">{{alias}}</td><td style="padding:2px 12px 2px 0">{{status}}</td><td>{{#since}}{{since}} ({{duration}}){{/since}}</td></tr>
{{/open}}
{{#more}}
    <tr><td colspan="3" style="padding:2px 12px 2px 0;color:#666">and {{more}} more</td></tr>
{{/more}}
  </table>
{{/has_open}}
{{^has_open}}
  <p style="margin:12px 0">No check has a problem open.</p>
{{/has_open}}
  <p style="margin:0 0 12px;color:#666">A heartbeat is mailed every {{every}} while the agent runs. If one does not arrive, the agent is not running or cannot reach the mail server.</p>
  <div style="margin-top:16px;color:#999;font-size:12px">NSClient++ on {{host}}, {{time}}</div>
</div>
```

To change them, save these as `heartbeat.html` and `heartbeat.txt`, edit them,
and point `heartbeat template file` and `heartbeat text template file` at them.

When a heartbeat is due:

- `heartbeat` after the last one went out, or, when none has, after the target
  first started with no saved state. None is sent when the agent starts or
  the settings are reloaded: the time of the last heartbeat is saved with the
  rest of the state, and moved on by the time the agent was down like every
  other clock there (see below). A heartbeat owed when the agent stopped and
  not sent yet is sent once it is back.
- The target's queue starts when the module loads, not on the first result,
  so a heartbeat goes out even if no schedule reports.
- It is sent from the target's own queue, after the checks' mails. At most one
  is waiting at a time; it takes no room in the queue of 100 and is never
  dropped. A heartbeat the server does not take is retried like any other
  mail (5 seconds, 10, 20, ... up to every 5 minutes), and the next one is
  counted from when it did go out.

A heartbeat goes to the target's recipients and says no more about the host than
the alert mails do: names, statuses and times of checks that were mailed
about already.

###### When the agent is not running

Time the agent did not live through does not count as silence. The saved state
says when it was saved, and when the agent starts again every check's clocks
— when it was last heard from, and when the recipient was last told, which is
what reminders count from — are moved on by the time it was down: a check that
was 1 hour from its next reminder when the agent stopped is 1 hour from it
when the agent is back, however long that took. When the problem began is
not moved, so `since` and `duration` stay true. The same goes for a host that
was suspended or a clock set forward while the agent ran. State saved in the
future or more than a year ago moves nothing.

An agent that is down sends nothing: no problem, no reminder, no recovery, no
removal and no heartbeat, for any check, until it runs again. That is a limit of mailing
from the monitored host itself, not something a setting can change; watch the
agent from somewhere else if that matters.

##### What the machine looked like: `include context`

An alert says that the CPU is critical; it does not say what was using it. The
agent can know: with `capture diagnostics = true` under
`/settings/core/failed checks` the core keeps small tables of what is going on
- the processes using the most CPU and memory, services in trouble, the last
failed checks - and records every failed check with the latest of them (see
[Diagnostics context](../../api/rest/failures.md#diagnostics-context)).
`include context = diagnostics` on a target puts those tables in its mails:

```ini
[/settings/core/failed checks]
capture diagnostics = true

; Which tables there are is the producing module's to say. On Windows the
; section is /settings/system/windows/diagnostics.
[/settings/system/unix/diagnostics]
processes = true

[/settings/SMTP/client/targets/default]
include context = diagnostics
```

| `include context` | What a mail carries |
|-------------------|---------------------|
| `none` (default)  | The check's result and nothing else. |
| `diagnostics`     | The result, and after its performance data the tables of the diagnostics snapshot. |

Only `diagnostics` is supported. The core can also record a failure with a
metrics snapshot, but that is thousands of values with no sensible place in a
mail, so there is no `metrics` and no `all`; a value that is not known is
reported as an error when the module loads and is treated as `none`.

The tables are of **the whole machine, not of the check**. A snapshot is taken
once every `diagnostics interval` and shared by every check that fails in that
interval, so the mail does not look for "its" failure: when the mail is built
it reads the snapshot of the newest failed check in the core's log, and uses it
if that failure is within two minutes of when the result the mail is about
arrived. It is therefore the machine as it was up to one interval before the
check failed, and the machine the **agent** runs on - also for a result the
agent only relays for another host.

Which mails carry it:

| Mail | Context |
|------|---------|
| `problem`, `change`, `reminder` (`notify = changes`) | yes |
| A result that is not `OK` on a target with `notify = all` | yes |
| `recovery`, `removed`, a result that is `OK` | no |
| A heartbeat | no |
| `nscp smtp test`, `submit_smtp` on the command line or over REST | no |

A mail goes out without context, and without an error, whenever there is none
to show: `capture diagnostics` is off, no diagnostics round has run yet, the
snapshot was released to stay within `metrics context budget`, the newest
failure is more than two minutes from the result (a mail that waited in the
queue behind a server that was down, a reminder for a check that last reported
long ago, a result restored after a restart), or the core predates the
failed-check log. The reason is in the debug log. Nothing is read for a target
without the setting, and nothing is held for a mail that waits: the tables are
read when the mail is sent, so a retried mail may carry a later snapshot or
none.

What a mail carries is bounded, whatever the tables hold:

| Limit | Value | What is said when it is reached |
|-------|-------|---------------------------------|
| Tables | 10 | `(context truncated: ...)` at the end |
| Rows per table | 20 | `and N more rows` under the table |
| Columns per table | 12 | `(context truncated: ...)` at the end |
| Bytes per cell | 200, cut between characters | the cell ends in `...` |
| The whole context | 64 KiB, as the built-in HTML prints it | `and N more rows` under the table it ended in, and `(context truncated: ...)` |

A cell is always one line: a table cell that holds several (an event log
message) is shown up to its first line break. In the HTML body every cell is
escaped, like everything else a check or a process supplies.

A template of your own gets the same tables in its document:

| Field | What it holds |
|-------|---------------|
| `has_context` | Whether the mail has a context at all. |
| `context.captured` | When the snapshot was taken, local time. |
| `context.tables` | One item per table, with `name` (`processes.top_cpu`), `title` (its description, or the name when it has none), `columns` (the column names, with the unit in brackets), `rows` (a list of rows, each a list of cells as text), `empty` (no rows), `more` (rows left out; absent when none) and `text` (the whole table as aligned plain text, for a template that is not HTML). |
| `context.truncated` | Whether tables, columns or rows were left out for size. |

`{{#rows}}{{#.}}<td>{{.}}</td>{{/.}}{{/rows}}` walks the rows and their cells;
the built-in templates above show both forms. Never print a cell with
`{{{.}}}` in an HTML template: a process is called whatever its owner chose.

**What this sends off the host.** The tables name the processes running on the
machine, the services in trouble with their executable and the account they
run as, quote event log or journal messages, and list the other checks that
failed with the first line of their output - to every recipient of the target,
and in the clear when the target has `security = none`. That is why it is off
by default, and why it is a setting of the target that a request cannot
change. Send it only to recipients who may read it, over `starttls` or `tls`;
`prune pattern` under `/settings/core/failed checks` leaves a table out of
every snapshot by name.

##### What is sent

Every mail carries `Date`, a unique `Message-ID` and
`Auto-Submitted: auto-generated`, which tells vacation responders and ticket
systems not to answer it. Bodies are sent quoted-printable, so a line of output
longer than a mail line may be, and text that is not US-ASCII, arrive as the
check printed them; a subject that is not US-ASCII is sent as an encoded word.

The defaults (`nscp@localhost` for both sender and recipient) exist to make the
module start, not to be used. Public providers such as Gmail and Microsoft 365
reject mail from an address they do not consider yours, so set a real sender
before expecting delivery.

##### Transport security

`security` decides how the connection is protected:

- **`starttls`** (default, port 587) — connect in clear, then upgrade to TLS
  before authenticating.
- **`tls`** (alias `ssl`, port 465) — TLS from the first byte.
- **`none`** — no encryption at all.

`username` / `password` supply AUTH credentials. With `security = none` **and** a
password configured the submission **fails rather than sending the credentials in
clear** — a deliberate refusal, not a bug; fix the security setting rather than
removing the password.

`ca` selects the bundle used to verify the server. `insecure-skip-verify`
disables that verification and should be reserved for bringing up a server with
a self-signed certificate — with it on, `starttls` gives no protection against an
active attacker. `ehlo-hostname` overrides the name announced in EHLO, which
some servers check against forward/reverse DNS before accepting mail. Without it
the agent announces the result's `host`, as above: the source host when the
result names one, otherwise the module's `hostname` setting.

##### Rate

With `notify = all` there is no throttling: one submitted result is one email.
Route a flapping check to such a target and you will send a lot of mail. Use
`notify = changes`, with a `confirm` of 2 or more for a check that flaps.

**Jump to section:**

* [Sample Commands](#submit_smtp_samples)
* [Data sources and privileges](#submit_smtp_sources)
* [Command-line Arguments](#submit_smtp_options)


<a id="submit_smtp_samples"></a>
#### Sample Commands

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



<a id="submit_smtp_sources"></a>
#### Data sources and privileges

| Source                                                                                                                                                                                 | Provides                                                                                                                                                                              | Privilege | Requires                                                                                                                                                                                                                                                              | Notes  |
|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|-----------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------|
| Remote SMTP submission server, ESMTP over TCP (default port 587) with STARTTLS, or implicit TLS with `security = tls`                                                                  | check results delivered as e-mail to the configured recipients                                                                                                                        | none      | OpenSSL (the module is not built without it)<br>An SMTP relay or submission server reachable on `host`/`port`<br>A mailbox `username`/`password` when the server requires authentication<br>A CA that verifies the server certificate (unless `insecure-skip-verify`) | note 1 |
| The files named by the target's `template file` and `text template file` settings                                                                                                      | the layout of the mail body, as Mustache templates (an HTML body and its plain-text alternative)                                                                                      | none      |                                                                                                                                                                                                                                                                       | note 2 |
| The agent's own storage (`nsclient.sqlite3`, or `nsclient.db` in a build without SQLite), one entry for every target with `notify = changes`                                           | what each check last reported and what the recipient was told, so a restart neither repeats nor forgets a problem                                                                     | none      |                                                                                                                                                                                                                                                                       | note 3 |
| The core's failed-check log and the diagnostics snapshot its newest entry was recorded with, read in-process through the plugin API, for a target with `include context = diagnostics` | the tables a problem mail shows after the check's output (processes using the most CPU and memory, services in trouble, the last failed checks - whatever the loaded modules produce) | none      | `capture diagnostics = true` under `/settings/core/failed checks`<br>A failed check recorded within two minutes of the result the mail is about                                                                                                                       | note 4 |

1. When `username` is set it authenticates with AUTH PLAIN or AUTH LOGIN. Where the target carries configured credentials, the request may not change its address, proxy or transport security unless the target sets `allow host override = true`. Recipient and sender likewise cannot be changed by the request unless `allow recipient override = true`.
2. Read with the agent's own account on every submission, and only when the settings are used. They are settings of the target; a request cannot name a file.
3. Read when the target is first used after the agent starts, and written when the agent stops; nothing is written in between. A check silent for longer than the target's `forget after` is forgotten; state that cannot be parsed is logged and ignored. A target with the default `notify = all` keeps none. *Without it:* An agent that did not stop cleanly (a crash, a kill) starts with the state of its last clean stop. The mails still go out; a problem that began since may be mailed again.
4. Read when a mail about a result that is not OK is built, for a result on the channel only; never for `submit_smtp` on the command line or over REST, or `nscp smtp test`. The module reads what the core already holds and collects nothing itself - what the tables need is listed with the modules that produce them. Cut to 10 tables of 20 rows and 64 KiB before it is mailed, to the target's recipients. *Without it:* The mail is sent without the tables, with the reason in the debug log.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="submit_smtp_options"></a>
#### Command-line Arguments

<a id="submit_smtp_host"></a>
<a id="submit_smtp_port"></a>
<a id="submit_smtp_address"></a>
<a id="submit_smtp_timeout"></a>
<a id="submit_smtp_target"></a>
<a id="submit_smtp_retry"></a>
<a id="submit_smtp_retries"></a>
<a id="submit_smtp_source-host"></a>
<a id="submit_smtp_sender-host"></a>
<a id="submit_smtp_command"></a>
<a id="submit_smtp_alias"></a>
<a id="submit_smtp_message"></a>
<a id="submit_smtp_result"></a>
<a id="submit_smtp_separator"></a>
<a id="submit_smtp_batch"></a>
<a id="submit_smtp_sender"></a>
<a id="submit_smtp_recipient"></a>
<a id="submit_smtp_subject"></a>
<a id="submit_smtp_template"></a>
<a id="submit_smtp_format"></a>
<a id="submit_smtp_username"></a>
<a id="submit_smtp_password"></a>
<a id="submit_smtp_security"></a>
<a id="submit_smtp_ca"></a>
<a id="submit_smtp_ehlo-hostname"></a>

        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
| Option                                                    | Default Value | Description                                                                                        |
|-----------------------------------------------------------|---------------|----------------------------------------------------------------------------------------------------|
| host                                                      |               | The host of the host running the server                                                            |
| port                                                      |               | The port of the host running the server                                                            |
| address                                                   |               | The address (host:port) of the host running the server                                             |
| timeout                                                   |               | Number of seconds before connection times out (default=10)                                         |
| target                                                    |               | Target to use (lookup connection info from config)                                                 |
| retry                                                     |               | Number of times ti retry a failed connection attempt (default=2)                                   |
| retries                                                   |               | legacy version of retry                                                                            |
| source-host                                               |               | Source/sender host name (default is auto which means use the name of the actual host)              |
| sender-host                                               |               | Source/sender host name (default is auto which means use the name of the actual host)              |
| command                                                   |               | The name of the command that the remote daemon should run                                          |
| alias                                                     |               | Same as command                                                                                    |
| message                                                   |               | Message                                                                                            |
| result                                                    |               | Result code either a number or OK, WARN, CRIT, UNKNOWN                                             |
| separator                                                 |               | Separator to use for the batch command (default is |)                                              |
| batch                                                     |               | Add multiple records using the separator format is: command|result|message                         |
| sender                                                    |               | Envelope sender / From: header.                                                                    |
| recipient                                                 |               | Recipient address, or several separated by commas.                                                 |
| subject                                                   |               | Subject template; ${name} placeholders such as ${alias}, ${status} and ${output} are substituted.  |
| template                                                  |               | Body template; the same placeholders as the subject, and \n for a line break.                      |
| format                                                    |               | html (default) or text: whether an HTML body is sent, or its plain-text alternative alone.         |
| username                                                  |               | SMTP AUTH username.                                                                                |
| password                                                  |               | SMTP AUTH password.                                                                                |
| security                                                  |               | Transport security: none | starttls (default) | tls (alias ssl).                                   |
| ca                                                        |               | CA bundle used to verify the server certificate (default: the agent's trusted bundle, ${ca-path}). |
| ehlo-hostname                                             |               | Hostname to send in EHLO.                                                                          |
| [insecure-skip-verify](#submit_smtp_insecure-skip-verify) | true          | Skip TLS certificate validation (test environments only).                                          |



<h5 id="submit_smtp_insecure-skip-verify">insecure-skip-verify:</h5>

Skip TLS certificate validation (test environments only).

*Default Value:* `true`


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


## Configuration

| Path / Section                                              | Description               |
|-------------------------------------------------------------|---------------------------|
| [/settings/SMTP/client](#smtp-client-section)               | SMTP CLIENT SECTION       |
| [/settings/SMTP/client/handlers](#client-handler-section)   | CLIENT HANDLER SECTION    |
| [/settings/SMTP/client/targets](#remote-target-definitions) | REMOTE TARGET DEFINITIONS |


### SMTP CLIENT SECTION <a id="/settings/SMTP/client"></a>

Section for SMTP passive check module.

| Key                   | Default Value | Description |
|-----------------------|---------------|-------------|
| [channel](#channel)   | SMTP          | CHANNEL     |
| [hostname](#hostname) | auto          | HOSTNAME    |


```ini
# Section for SMTP passive check module.
[/settings/SMTP/client]
channel=SMTP
hostname=auto
```

#### CHANNEL <a id="/settings/SMTP/client/channel"></a>

The channel to listen to.


| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/SMTP/client](#/settings/SMTP/client) |
| Key:           | channel                                         |
| Default value: | `SMTP`                                          |


**Sample:**

```
[/settings/SMTP/client]
# CHANNEL
channel=SMTP
```

#### HOSTNAME <a id="/settings/SMTP/client/hostname"></a>

The host name of the monitored computer: the ${host} of a result that does not name a host of its own (a schedule without source, a script's simple_submit), and the EHLO name when the target sets no ehlo-hostname.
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



| Key            | Description                                     |
|----------------|-------------------------------------------------|
| Path:          | [/settings/SMTP/client](#/settings/SMTP/client) |
| Key:           | hostname                                        |
| Default value: | `auto`                                          |


**Sample:**

```
[/settings/SMTP/client]
# HOSTNAME
hostname=auto
```

### CLIENT HANDLER SECTION <a id="/settings/SMTP/client/handlers"></a>




This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.






=== "Windows / Linux"

    ### REMOTE TARGET DEFINITIONS <a id="/settings/SMTP/client/targets"></a>




    This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.


    **Keys:**


    | Key                          | Default Value                                     | Description                  |
    |------------------------------|---------------------------------------------------|------------------------------|
    | address                      |                                                   | TARGET ADDRESS               |
    | allow host override          | false                                             | ALLOW HOST OVERRIDE          |
    | allow recipient override     | false                                             | ALLOW RECIPIENT OVERRIDE     |
    | ca                           | ${ca-path}                                        | CA                           |
    | confirm                      | 1                                                 | CONFIRM                      |
    | ehlo-hostname                |                                                   | EHLO HOSTNAME                |
    | forget after                 | 48h                                               | FORGET AFTER                 |
    | format                       | html                                              | FORMAT                       |
    | heartbeat                    | 0                                                 | HEARTBEAT                    |
    | heartbeat subject            | [${kind_title}] NSClient++ on ${host}: ${summary} | HEARTBEAT SUBJECT            |
    | heartbeat template file      |                                                   | HEARTBEAT TEMPLATE FILE      |
    | heartbeat text template file |                                                   | HEARTBEAT TEXT TEMPLATE FILE |
    | host                         |                                                   | TARGET HOST                  |
    | include context              | none                                              | INCLUDE CONTEXT              |
    | insecure-skip-verify         | false                                             | SKIP TLS CERT VERIFY         |
    | minimum status               | warning                                           | MINIMUM STATUS               |
    | notify                       | all                                               | NOTIFY                       |
    | notify removed               | false                                             | NOTIFY REMOVED               |
    | password                     |                                                   | AUTH PASSWORD                |
    | port                         |                                                   | TARGET PORT                  |
    | recipient                    | nscp@localhost                                    | RECIPIENT                    |
    | remind every                 | 0                                                 | REMIND EVERY                 |
    | retries                      | 3                                                 | RETRIES                      |
    | security                     | starttls                                          | TRANSPORT SECURITY           |
    | sender                       | nscp@localhost                                    | SENDER                       |
    | subject                      | [${kind_title}] ${alias} on ${host} is ${status}  | SUBJECT                      |
    | template                     |                                                   | TEMPLATE                     |
    | template file                |                                                   | TEMPLATE FILE                |
    | text template file           |                                                   | TEXT TEMPLATE FILE           |
    | timeout                      | 30                                                | TIMEOUT                      |
    | username                     |                                                   | AUTH USERNAME                |


    **Sample:**

    ```ini
    # An example of a REMOTE TARGET DEFINITIONS section
    [/settings/SMTP/client/targets/sample]
    #address=...
    allow host override=false
    allow recipient override=false
    ca=${ca-path}
    confirm=1
    #ehlo-hostname=...
    forget after=48h
    format=html
    heartbeat=0
    heartbeat subject=[${kind_title}] NSClient++ on ${host}: ${summary}
    #heartbeat template file=...
    #heartbeat text template file=...
    #host=...
    include context=none
    insecure-skip-verify=false
    minimum status=warning
    notify=all
    notify removed=false
    #password=...
    #port=...
    recipient=nscp@localhost
    remind every=0
    retries=3
    security=starttls
    sender=nscp@localhost
    subject=[${kind_title}] ${alias} on ${host} is ${status}
    #template=...
    #template file=...
    #text template file=...
    timeout=30
    #username=...

    ```

=== "macOS"

    ### REMOTE TARGET DEFINITIONS <a id="/settings/SMTP/client/targets"></a>




    This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.


    **Keys:**


    | Key                          | Default Value                                     | Description                  |
    |------------------------------|---------------------------------------------------|------------------------------|
    | address                      |                                                   | TARGET ADDRESS               |
    | allow host override          | false                                             | ALLOW HOST OVERRIDE          |
    | allow recipient override     | false                                             | ALLOW RECIPIENT OVERRIDE     |
    | ca                           | ${ca-path}                                        | CA                           |
    | confirm                      | 1                                                 | CONFIRM                      |
    | ehlo-hostname                |                                                   | EHLO HOSTNAME                |
    | forget after                 | 48h                                               | FORGET AFTER                 |
    | format                       | html                                              | FORMAT                       |
    | heartbeat                    | 0                                                 | HEARTBEAT                    |
    | heartbeat subject            | [${kind_title}] NSClient++ on ${host}: ${summary} | HEARTBEAT SUBJECT            |
    | heartbeat template file      |                                                   | HEARTBEAT TEMPLATE FILE      |
    | heartbeat text template file |                                                   | HEARTBEAT TEXT TEMPLATE FILE |
    | host                         |                                                   | TARGET HOST                  |
    | insecure-skip-verify         | false                                             | SKIP TLS CERT VERIFY         |
    | minimum status               | warning                                           | MINIMUM STATUS               |
    | notify                       | all                                               | NOTIFY                       |
    | notify removed               | false                                             | NOTIFY REMOVED               |
    | password                     |                                                   | AUTH PASSWORD                |
    | port                         |                                                   | TARGET PORT                  |
    | recipient                    | nscp@localhost                                    | RECIPIENT                    |
    | remind every                 | 0                                                 | REMIND EVERY                 |
    | retries                      | 3                                                 | RETRIES                      |
    | security                     | starttls                                          | TRANSPORT SECURITY           |
    | sender                       | nscp@localhost                                    | SENDER                       |
    | subject                      | [${kind_title}] ${alias} on ${host} is ${status}  | SUBJECT                      |
    | template                     |                                                   | TEMPLATE                     |
    | template file                |                                                   | TEMPLATE FILE                |
    | text template file           |                                                   | TEXT TEMPLATE FILE           |
    | timeout                      | 30                                                | TIMEOUT                      |
    | username                     |                                                   | AUTH USERNAME                |


    **Sample:**

    ```ini
    # An example of a REMOTE TARGET DEFINITIONS section
    [/settings/SMTP/client/targets/sample]
    #address=...
    allow host override=false
    allow recipient override=false
    ca=${ca-path}
    confirm=1
    #ehlo-hostname=...
    forget after=48h
    format=html
    heartbeat=0
    heartbeat subject=[${kind_title}] NSClient++ on ${host}: ${summary}
    #heartbeat template file=...
    #heartbeat text template file=...
    #host=...
    insecure-skip-verify=false
    minimum status=warning
    notify=all
    notify removed=false
    #password=...
    #port=...
    recipient=nscp@localhost
    remind every=0
    retries=3
    security=starttls
    sender=nscp@localhost
    subject=[${kind_title}] ${alias} on ${host} is ${status}
    #template=...
    #template file=...
    #text template file=...
    timeout=30
    #username=...

    ```
