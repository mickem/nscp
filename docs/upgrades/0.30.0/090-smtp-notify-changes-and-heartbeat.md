---
icon: "✉️ 🔒"
modules: [SMTPClient]
action: none
---
**SMTPClient: mail on changes only, with reminders, recoveries and a heartbeat.** Nothing to do: a target keeps sending one mail per result unless it sets `notify = changes`. With it, the target remembers what each check last reported and what the recipient was told, and mails a problem once it is confirmed, a reminder while it lasts, a change of severity, and the recovery. The mails of one incident are one thread in a mail client.

| Setting (on the target) | Default | What it does |
|-------------------------|---------|--------------|
| `notify` | `all` | `all` mails every result, as before. `changes` mails only problems, reminders, changes and recoveries. |
| `confirm` | `1` | How many results in a row a new status needs before it counts. `3` stops a check that fails once from sending a mail. Any problem at or above `minimum status` counts towards opening an incident, so `WARNING` and `CRITICAL` in turn are a problem. |
| `remind every` | `0` | How often to mail again while a problem lasts (`4h`, `30m`). `0` sends no reminders. |
| `minimum status` | `warning` | The least severe status that is a problem: `warning`, `unknown` or `critical`. A recovery is mailed only for a problem that was. |
| `forget after` | `48h` | How long a check may go without a result before it counts as removed and is forgotten. Set it above the longest interval of the checks the target is sent (`200h` for a weekly check). `0` never forgets. |
| `notify removed` | `false` | Mail every tracked check that stops reporting once more, as `[REMOVED] ... is UNKNOWN` (in its incident's thread when one is open), before it is forgotten. Removing many schedules at once sends one mail per check. Off, only a check with an incident open is mentioned, as a warning in the log. |
| `heartbeat` | `0` | How often to mail a summary of the target, whatever happened (`24h`). `0` sends none. See below. |

Nothing assumes how often a check runs: a check is forgotten only after `forget after` without a result, and time the agent was not running does not count. An agent that is down sends nothing, for any check, until it is running again.

A schedule that feeds such a target must report every status (`report = all`, the scheduler's default): with a `report` that leaves `ok` out the recovery never arrives, so none is mailed, and the open incident only ends when the check is forgotten after `forget after`, with a warning in the log (or a `removed` mail). Use `minimum status` to mail only the serious problems instead.

With `notify = changes` mails are sent from a queue per target rather than by the scheduler: a mail the server does not take is retried with a growing delay, and at most 100 wait per target (the oldest goes first, with a warning). The state is kept in memory and saved in the agent's storage (`nsclient.sqlite3`) when the agent stops, so a restart neither repeats nor forgets a problem; an agent that crashed starts with the state of its last clean stop. It holds at most 1000 checks per target (see the [security notice](../security/notices.md#smtp-client-bounded-state-for-targets-that-mail-changes-only)). `submit_smtp`, the REST API and `nscp smtp test` still send at once and report the server's answer. The module now publishes `queued`, `sent`, `failed` and `dropped` per target as metrics.

The default subject is now `[${kind_title}] ${alias} on ${host} is ${status}`. `kind_title` is `NSClient++` for every mail of a `notify = all` target, so that subject reads exactly as before; with `notify = changes` it is `PROBLEM`, `REMINDER`, `RECOVERY`, `CHANGE` or `REMOVED`. See [`submit_smtp`](../reference/client/SMTPClient.md#submit_smtp).

**A heartbeat.** With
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
