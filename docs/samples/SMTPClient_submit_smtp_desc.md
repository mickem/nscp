#### About `submit_smtp`

`submit_smtp` sends a check result as an **email**. It is the "just tell someone"
destination for a host that has no monitoring server to report to, or as a
last-resort notification path alongside a real one.

The usual way to use it is to route results rather than call it by hand: give a
scheduled check `target=smtp`, or add the module's channel to the channels a
check reports on. A direct call is mainly useful for verifying that the server
accepts the message.

##### Composing the mail

`sender` is both the envelope sender and the `From:` header, and `recipient`
both `RCPT TO` and `To:` — **one recipient per submission**; a distribution list
on the mail server is the way to reach several people.

`subject` (default `[NSClient++] %source%`) and `template` (the body) are
one-line templates. A placeholder is replaced by a field of the result, and can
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

Put the status in the subject if the mail is going to a phone:
`subject = ${alias} on ${host} is ${status}`. In `template`, `\n` is a line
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
line with it and leaves no blank line behind. The body is sent as plain text,
so nothing is escaped. The file is read on every submission, so an edit takes
effect with the next mail; a file that cannot be read, is empty, is larger than 1 MiB or is
not a regular file, or a template with a section that is never closed, fails the submission with the reason (and the
line) in the log instead of sending a broken mail. `template file` is a setting
of the target only — a request cannot name a file for the agent to read.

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
