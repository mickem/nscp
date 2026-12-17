---
icon: "✉️ 🔒"
modules: [SMTPClient]
action: none
---
**SMTPClient: mail on changes only, with reminders and recoveries.** Nothing to do: a target keeps sending one mail per result unless it sets `notify = changes`. With it, the target remembers what each check last reported and what the recipient was told, and mails a problem once it is confirmed, a reminder while it lasts, a change of severity, and the recovery. The mails of one incident are one thread in a mail client.

| Setting (on the target) | Default | What it does |
|-------------------------|---------|--------------|
| `notify` | `all` | `all` mails every result, as before. `changes` mails only problems, reminders, changes and recoveries. |
| `confirm` | `1` | How many results in a row a new status needs before it counts. `3` stops a check that fails once from sending a mail. Any problem at or above `minimum status` counts towards opening an incident, so `WARNING` and `CRITICAL` in turn are a problem. |
| `remind every` | `0` | How often to mail again while a problem lasts (`4h`, `30m`). `0` sends no reminders. |
| `minimum status` | `warning` | The least severe status that is a problem: `warning`, `unknown` or `critical`. A recovery is mailed only for a problem that was. |

A schedule that feeds such a target must report every status (`report = all`, the scheduler's default): with a `report` that leaves `ok` out the recovery never arrives, so none is mailed, and the open incident is forgotten after three silent intervals with a warning in the log. Use `minimum status` to mail only the serious problems instead.

With `notify = changes` mails are sent from a queue per target rather than by the scheduler: a mail the server does not take is retried with a growing delay, and at most 100 wait per target (the oldest goes first, with a warning). The state is kept in `${cache-folder}/notifications/smtp-<target>.json`, for at most 5000 checks per target (see the [security notice](../security/notices.md#smtp-client-bounded-state-for-targets-that-mail-changes-only)). `submit_smtp`, the REST API and `nscp smtp test` still send at once and report the server's answer. The module now publishes `queued`, `sent`, `failed` and `dropped` per target as metrics.

The default subject is now `[${kind_title}] ${alias} on ${host} is ${status}`. `kind_title` is `NSClient++` for every mail of a `notify = all` target, so that subject reads exactly as before; with `notify = changes` it is `PROBLEM`, `REMINDER`, `RECOVERY` or `CHANGE`. See [`submit_smtp`](../reference/client/SMTPClient.md#submit_smtp).
