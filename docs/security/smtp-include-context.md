---
title: "SMTP client: include context mails the machine's diagnostics to the target's recipients"
fixed_in: 0.30.0
severity: "Low (opt-in; off by default)"
modules: [SMTPClient]
action: none
---
`include context = diagnostics`, new in this release, puts the tables of the
core's diagnostics snapshot in the mails an SMTP target sends about a problem.
Nothing changes until the setting is switched on, and it also needs
`capture diagnostics = true` under `/settings/core/failed checks`; this notice
is about what switching it on means.

With it on, data that until now stayed on the host - unless it was read over
the REST API by a caller with the `failures.list` grant, or reported to a
fleet server - leaves it by mail:

- **What is in the tables.** The names and pids of the processes using the
  most CPU and memory; the services in trouble, with their executable (without
  its arguments) and the account they run as; recent event log or journal
  messages; and the other checks that failed, with who asked for them and the
  first line of their output. Which of these exist depends on the tables the
  loaded modules are set to produce. The process tables carry a process's
  name, not its command line - but a process can call itself anything.
- **Who gets it.** Every address in the target's `recipient`, and whoever
  handles their mail. It is added to a problem, change or reminder mail and to
  a result that is not `OK` on a target that mails every result; never to a
  recovery, an `OK` result, a removal, a heartbeat, `nscp smtp test` or a
  `submit_smtp` from the command line or REST.
- **In the clear, on a target with `security = none`.** The mail is as
  protected as the connection: `starttls` (the default) and `tls` encrypt it
  to the submission server, `none` does not. The web interface warns about a
  target that combines `none` with the setting.

How it is held to that:

- **Off by default, and a setting of the target only.** It is read from the
  configured target before anything a request carries is applied, so a result
  submitted to the channel with `include context` in its header cannot switch
  it on, and neither can a `submit_smtp` option: there is none.
- **Sent only where the target says.** A result on the channel can carry
  values for the target it names - a `recipient`, an `address`, `security`.
  A mail in which the request changed any of the target's values, or the
  server it goes to, is sent without the context: the diagnostics reach the
  configured recipients over the configured connection, or nobody.
- **Bounded.** At most 10 tables of 20 rows and 12 columns, 200 bytes a cell
  and 64 KiB in all; what is cut is said in the mail. Nothing is kept in
  memory or saved with a queued mail: the tables are read when the mail is
  sent.
- **Not trusted.** A process or a service is called whatever its owner chose.
  Every cell is one line - it is cut at its first line break, and any other
  control character becomes a blank - and is HTML-escaped in the built-in HTML body and in any `.html`
  template that prints it with `{{.}}`.
- **The core's own redaction still applies.** The snapshot is the one the core
  already holds, after its caps, its redaction of credential-looking text and
  `prune pattern`, which leaves a table out of every snapshot by name.

**What to do:** nothing unless you turn the setting on. If you do, send those
mails only to recipients who may see what runs on the host, keep the target on
`starttls` or `tls`, and use `prune pattern` under
`/settings/core/failed checks` for a table that should not be mailed. See
[`submit_smtp`](../reference/client/SMTPClient.md#what-the-machine-looked-like-include-context).
