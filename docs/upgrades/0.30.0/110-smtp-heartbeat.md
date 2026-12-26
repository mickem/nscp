---
icon: "💓"
modules: [SMTPClient]
action: none
---
**SMTPClient: a heartbeat mail for targets that mail changes only.** With
`notify = changes` a healthy host and a dead agent both send nothing. A target
can now set `heartbeat` (e.g. `24h`) to mail a summary of itself that often,
whatever happened: `[Heartbeat] NSClient++ on web01: 12 checks, 1 problem`,
with one line per open incident. The heartbeat has a subject and templates of
its own, which a target can replace with `heartbeat subject`,
`heartbeat template file` and `heartbeat text template file`; it never uses the
alert `subject`, `template` or `template file`. It is counted from the last heartbeat, or from
when the target first started, so none is sent at start-up or on a settings
reload, and the time of the last one is saved with the rest of the target's
state. The default, `0`, sends none, so nothing changes until it is set. On a
target with `notify = all` it is ignored, with an error in the log. A
heartbeat only helps if someone, or something, notices the one that did not
arrive: an agent that is down cannot say so. See
[`submit_smtp`](../reference/client/SMTPClient.md#a-heartbeat).
