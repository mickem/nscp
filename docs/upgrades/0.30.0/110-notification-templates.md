---
icon: "✉️"
modules: [SMTPClient, SyslogClient]
action: conditional
---
**SMTPClient, SyslogClient: templates see the whole result, and a mail body can be a Mustache file.** The subject and body of a mail, and the tag and message of a syslog record, were templates with one or two placeholders (`%source%` and `%message%`; syslog had `%message%` alone). They are now rendered against a description of the whole result, with the same fields in both modules: `alias` (the schedule's name, or the command), `command`, `host`, `time`, `status`, `output` (the check's text without performance data), `perfdata` and `message`. A placeholder is written `${name}` or `%(name)`, as in `top-syntax`, or the older `%name%`, so `subject = ${alias} on ${host} is ${status}` works and existing templates keep working.

SMTPClient gains `template file`: a [Mustache](https://mustache.github.io/mustache.5.html) template for the body, for a mail of more than one line. It can repeat over the lines of a result and their performance data and leave parts out; see [`submit_smtp`](../reference/client/SMTPClient.md#submit_smtp). It is a setting of the target only: a request cannot name a file for the agent to read.

Check three things in existing templates:

| What changed | Who is affected |
|--------------|-----------------|
| SyslogClient expands every placeholder, not only `%message%`. | A `message_syntax` or `tag_syntax` that contains `%source%`, `%status%`, `%host%`, `%alias%`, `%command%`, `%output%`, `%time%` or `%perfdata%` (or the same names as `${…}` / `%(…)`) and relied on it being sent literally. |
| In SMTPClient's `template`, `\n` is a line break. | A body template that contains a literal backslash followed by `n`. |
| What a check printed is never expanded. | Nobody on purpose: before, check output containing `%source%` had it replaced when it passed through SMTPClient's `%message%`. |

A placeholder that names no field is left exactly as written, so text such as `100% of %quota%` is unaffected.
