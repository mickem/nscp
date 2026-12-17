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

`subject` (default `[NSClient++] ${alias} on ${host} is ${status}`) and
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
`is_critical`, `is_unknown` and `is_problem` to branch on, `has_perf`, and
`lines`: each line of the result with its `message` and its `perf` list
(`alias`, `value`, `unit`, `warn`, `crit`, `min`, `max`, `warn_unit`,
`crit_unit`). `warn` and `crit` are the thresholds as the check wrote them, a
number or a Nagios range such as `10:20` or `@0:90`; `warn_unit` and
`crit_unit` are the unit when that threshold is a plain number and empty when
it is a range or absent, so `{{warn}}{{warn_unit}}` reads `85%` but never
`10:20%`.

```mustache
{{alias}} on {{host}} is {{status}}
{{time}}

{{output}}
{{#has_perf}}

{{#lines}}
{{#perf}}
  {{alias}} = {{value}}{{unit}}{{#warn}}  warn {{warn}}{{warn_unit}}{{/warn}}{{#crit}}  crit {{crit}}{{crit_unit}}{{/crit}}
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

{{output}}
{{#has_perf}}

{{#lines}}
{{#perf}}
  {{alias}} = {{value}}{{unit}}{{#warn}}, warn {{warn}}{{warn_unit}}{{/warn}}{{#crit}}, crit {{crit}}{{crit_unit}}{{/crit}}
{{/perf}}
{{/lines}}
{{/has_perf}}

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
  </table>
  <pre style="background:#f5f5f5;padding:10px;white-space:pre-wrap;margin:0 0 12px">{{output}}</pre>
{{#has_perf}}
  <table style="border-collapse:collapse;font-size:13px">
    <tr style="text-align:left;color:#666"><th style="padding:2px 12px 2px 0">Metric</th><th style="padding:2px 12px 2px 0">Value</th><th style="padding:2px 12px 2px 0">Warn</th><th>Crit</th></tr>
{{#lines}}
{{#perf}}
    <tr><td style="padding:2px 12px 2px 0">{{alias}}</td><td style="padding:2px 12px 2px 0">{{value}}{{unit}}</td><td style="padding:2px 12px 2px 0">{{#warn}}{{warn}}{{warn_unit}}{{/warn}}</td><td>{{#crit}}{{crit}}{{crit_unit}}{{/crit}}</td></tr>
{{/perf}}
{{/lines}}
  </table>
{{/has_perf}}
  <div style="margin-top:16px;color:#999;font-size:12px">NSClient++ on {{host}}, {{time}}</div>
</div>
```

To change the layout, save these as `alert.html` and `alert.txt`, edit them, and
point `template file` and `text template file` at them.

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

There is no throttling here: one submitted result is one email. Route a
flapping check to this target and you will send a lot of mail, so prefer
attaching it to a small number of deliberately chosen checks.
