---
title: "SMTP client: bounded state for targets that mail changes only"
fixed_in: 0.30.0
severity: "Low"
modules: [SMTPClient]
action: none
---
`notify = changes`, new in this release, makes an SMTP target remember every
check it is sent results for: its state is held in memory and saved in the
agent's storage (`nsclient.sqlite3`) when the agent stops, keyed by the result's
alias and the host it names. Before the release only the mail queue was
bounded. A peer that can submit results to the module's channel (a relayed
passive result, a script) could vary the alias or the source and make the
agent track a new check with every result, each kept until it had been silent
for `forget after` (two days by default, never with `0`) with a copy of its
result, growing memory and the saved state without limit. This hardens the
feature before it first ships:

- **At most 1000 checks are tracked per target.** A new check past that makes
  room by forgetting the one heard from longest ago that has no incident open
  and no mail owed, or failing that the one heard from longest ago. What was
  forgotten is logged as one warning per pass of the target's thread, with a
  count, not one line per check. Saved state holding more is cut to the
  bound when it is read.
- **A check's name is bounded.** An alias (with its host) longer than 256
  bytes is tracked and saved under its start and a hash of the whole name.
- **The result kept for a mail is bounded.** A result larger than 64 KiB is
  kept with its output cut to that size and marked as cut, without its
  performance data, and with its command, alias, source and arguments cut to
  a kilobyte each. What is saved of it with the state, only when the
  target sets `notify removed` (so a `removed` mail can be sent after a
  restart), is at most 512 bytes, or 1 KiB for a check with an incident
  open: a target's saved state stays under 2 MiB at the bound of 1000
  checks.
- **The bound does not send mail.** A check forgotten to make room sends no
  `removed` mail, so a flood of names cannot be turned into a flood of mail;
  and removal mails never push other mails out of the queue.
- **A name cannot make the saved state unreadable.** Names are saved as valid
  UTF-8, with `?` for bytes that are not, so a peer submitting an alias in
  another encoding cannot make the agent lose the state of every check of the
  target at its next start.

**What to do:** nothing. A target with `notify = all`, the default, keeps no
state and is unaffected.
