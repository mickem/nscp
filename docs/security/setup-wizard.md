---
title: "Setup wizard: nothing is written unseen, and secrets are not echoed"
fixed_in: next
severity: "Informational"
modules: [core, CheckSystem, CheckDisk, CheckTaskSched, WEBServer]
action: none
---
`nscp setup` reads more about a host than any single check and writes
configuration, so both halves were kept to what an administrator could
already do:

- **The host is read through the discovery probes**, as
  `nscp discovery --suggest-checks` reads it: see
  [the notice on those probes](#discovery-two-more-admin-only-probes-list-the-volumes-and-the-scheduled-tasks).
  A service, drive or task name with a quote, a backslash or a control
  character in it is left out rather than written into an alias.
- **The wizard is a local command.** `nscp setup` runs as whoever starts it
  and writes the configuration file with that account's rights: it can change
  nothing `nscp settings` could not. There is no REST endpoint that applies a
  plan.
- **Nothing is written unseen.** The complete settings change is printed
  first. It is written with `--yes` or a "y" at the prompt and not otherwise;
  `--dry-run` wins over both.
- **Secrets are not echoed.** A password, key or token is shown as `***` in
  the plan, as text and as JSON, both the new value and the one it replaces,
  and is not echoed while it is typed at the prompt. A value given with
  `--set password=...` is still visible to other users of the host in the
  process list while the command runs: at a terminal, leave it out and type
  it at the prompt.
- **Secure unless told otherwise.** A setting left out never picks the less
  secure way. NRPE is set up with two-way TLS (`tls=certificate`), and
  without `--set ca=<file>` there is no plan: `tls=encrypted` (callers not
  verified) and `tls=legacy` (old `check_nrpe`) have to be asked for by
  name. NSCA needs a password, since without one its key is one everybody
  knows; `encryption=none` has to be asked for. An `http://` NRDP or Op5
  url is flagged in the plan. A host that already runs a lower mode keeps
  it when the wizard is run again, and the plan says what the mode means -
  and one set up with certificates is not reset to anything less.
- **NRPE stays without arguments.** Checks are delivered to NRPE as aliases,
  which the server calls by name, so `allow arguments` is written as `false`
  on a host that had not allowed them. A host that already allows arguments
  (`true`, `1` or `yes`, as the server reads the key) keeps doing so, and
  the plan says that it does.
- **The Prometheus user can only scrape.** The web user the `prometheus`
  target adds holds the built-in `metrics` role, and its password is stored
  hashed like every other web password.

**What to do:** nothing. Read the plan before answering "y": it lists every
key the command is about to write, including the modules it enables.
